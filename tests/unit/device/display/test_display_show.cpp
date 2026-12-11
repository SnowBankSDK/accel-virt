#include "device/display/display_show.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/mock_host.hpp"

#include <atomic>
#include <cstdint>
#include <fcntl.h>
#include <sys/stat.h>
#include <thread>
#include <time.h>
#include <unistd.h>

namespace av {

struct DisplayShowProbe {
    static void *thread(DisplayShow &show) { return show.thread_; }
    static void  release(DisplayShow &show, Host &host)
    {
        host.destroy_event(show.wake_);
        host.destroy_event(show.exited_);
        host.destroy_mutex(show.lock_);
    }
};

}

using av::DisplayClock;
using av::DisplayShow;
using av::DisplayShowProbe;
using av::MockHost;
using av::Status;

namespace {

void counted_routine(void *count)
{
    (*static_cast<std::atomic<std::uint32_t> *>(count))++;
}

// Announcements of the tests that count none.
std::atomic<std::uint32_t> announced{0u};

struct Exports {
    std::atomic<std::uint32_t> runs{0u};
    DisplayShow               *show = nullptr;
    int                        fd = -1;
};

void exported(void *context)
{
    Exports &exports = *static_cast<Exports *>(context);
    AvExportedImage image = {};
    image.fd = exports.fd;
    image.slot = exports.runs.load();
    static_cast<void>(exports.show->hold(1u, image, exports.show->generation()));
    exports.runs++;
}

struct StuckExport {
    std::atomic<bool>          entered{false};
    std::atomic<bool>          released{false};
    std::atomic<std::uint32_t> held{0u};
    std::atomic<Status>        answer{Status::ok};
    DisplayShow               *show = nullptr;
    int                        fd = -1;
};

void export_in_the_host_driver(void *context)
{
    StuckExport &stuck = *static_cast<StuckExport *>(context);
    const std::uint32_t generation = stuck.show->generation();
    stuck.entered = true;
    const timespec pause = {0, 100000};
    while (!stuck.released) nanosleep(&pause, nullptr);
    AvExportedImage image = {};
    image.fd = stuck.fd;
    stuck.answer = stuck.show->hold(0u, image, generation);
    stuck.show->announce();
    stuck.held++;
}

void push_clock_to_the_stop_budget(MockHost &host)
{
    const timespec pause = {0, 100000};
    std::uint64_t  deadline = 0u;
    while (!host.next_deadline(deadline)) nanosleep(&pause, nullptr);
    host.set_clock(deadline);
}

std::uint64_t file_of(int fd)
{
    struct stat identity = {};
    return ::fstat(fd, &identity) == 0 ? identity.st_ino : 0u;
}

bool wait_for_runs(Exports &exports, std::uint32_t runs)
{
    for (std::uint32_t spins = 0u; spins < 4000000u; spins++)
        if (exports.runs.load() >= runs) return true;
    return false;
}

}

TEST(display_show, a_wake_runs_the_exporter_on_its_own_thread_until_stopped)
{ MockHost host;
  Exports exports;
  DisplayShow show(host, &exported, &exports, &counted_routine, &announced);
  exports.show = &show;
  CHECK(!show.running());
  CHECK(show.invariants_hold());
  CHECK_STATUS(show.start(), Status::ok);
  CHECK_STATUS(show.start(), Status::ok);
  CHECK(show.running());
  show.wake();
  CHECK(wait_for_runs(exports, 1u));
  show.wake();
  CHECK(wait_for_runs(exports, 2u));
  show.stop();
  CHECK(!show.running());
  show.stop();
  CHECK(show.invariants_hold());
  CHECK(host.unclaimed_violations() == 0u); }

TEST(display_show, a_held_image_is_taken_once_per_head_and_only_for_a_head_that_exists)
{ MockHost host;
  Exports exports;
  DisplayShow show(host, &exported, &exports, &counted_routine, &announced);
  exports.show = &show;
  AvExportedImage image = {};
  image.fd = host.open_descriptor();
  image.width = 640u;
  CHECK(!show.take(1u, image));
  CHECK_STATUS(show.hold(1u, image, show.generation()), Status::invalid_parameter);
  CHECK_STATUS(show.start(), Status::ok);
  CHECK_STATUS(show.hold(DisplayClock::heads, image, show.generation()), Status::invalid_parameter);
  CHECK_STATUS(show.hold(1u, image, show.generation()), Status::ok);
  AvExportedImage taken = {};
  CHECK(show.take(1u, taken));
  CHECK(taken.fd != image.fd);
  CHECK_EQ(file_of(taken.fd), file_of(image.fd));
  CHECK_EQ(taken.width, 640u);
  ::close(taken.fd);
  CHECK(!show.take(1u, taken));
  CHECK(!show.take(DisplayClock::heads, taken));
  CHECK_STATUS(show.hold(1u, image, show.generation()), Status::ok);
  show.stop();
  CHECK(!show.take(1u, taken));
  host.close_descriptor(image.fd);
  CHECK(show.invariants_hold()); }

TEST(display_show, a_held_image_still_names_its_file_after_the_exporter_closes_its_descriptor)
{ MockHost host;
  Exports exports;
  DisplayShow show(host, &exported, &exports, &counted_routine, &announced);
  CHECK_STATUS(show.start(), Status::ok);
  AvExportedImage image = {};
  image.fd = host.open_descriptor();
  const std::uint64_t original = file_of(image.fd);
  CHECK_STATUS(show.hold(0u, image, show.generation()), Status::ok);
  host.close_descriptor(image.fd);
  const int reused = host.open_descriptor();
  CHECK_EQ(reused, image.fd);
  AvExportedImage taken = {};
  CHECK(show.take(0u, taken));
  CHECK(taken.fd != reused);
  CHECK_EQ(file_of(taken.fd), original);
  CHECK(file_of(reused) != original);
  ::close(taken.fd);
  host.close_descriptor(reused);
  show.stop();
  CHECK(show.invariants_hold());
  CHECK(host.unclaimed_violations() == 0u); }

TEST(display_show, a_copy_is_closed_when_replaced_forgotten_or_destroyed_and_never_made_for_a_stale_or_closed_image)
{ MockHost host;
  Exports exports;
  AvExportedImage image = {};
  image.fd = host.open_descriptor();
  { DisplayShow show(host, &exported, &exports, &counted_routine, &announced);
    CHECK_STATUS(show.start(), Status::ok);
    const std::uint32_t generation = show.generation();
    CHECK_STATUS(show.hold(0u, image, generation), Status::ok);
    CHECK_STATUS(show.hold(0u, image, generation), Status::ok);
    CHECK_EQ(host.exports_closed(), 1u);
    show.forget();
    CHECK_EQ(host.exports_closed(), 2u);
    AvExportedImage taken = {};
    CHECK(!show.take(0u, taken));
    CHECK_STATUS(show.hold(0u, image, generation), Status::conflict);
    CHECK(!show.take(0u, taken));
    AvExportedImage closed = image;
    closed.fd = -1;
    CHECK_STATUS(show.hold(0u, closed, show.generation()), Status::not_found);
    closed.fd = host.open_descriptor();
    host.close_descriptor(closed.fd);
    CHECK_STATUS(show.hold(0u, closed, show.generation()), Status::not_found);
    CHECK(!show.take(0u, taken));
    CHECK_EQ(host.exports_closed(), 2u);
    CHECK_STATUS(show.hold(1u, image, show.generation()), Status::ok);
    show.stop();
    CHECK_EQ(host.exports_closed(), 3u);
    CHECK_STATUS(show.hold(1u, image, show.generation()), Status::invalid_state);
    CHECK(!show.take(1u, taken));
    CHECK_EQ(host.exports_closed(), 3u);
    CHECK(show.invariants_hold()); }
  host.fail_event_at(1u);
  { DisplayShow show(host, &exported, &exports, &counted_routine, &announced);
    CHECK_STATUS(show.start(), Status::no_memory);
    CHECK_STATUS(show.hold(0u, image, show.generation()), Status::ok); }
  CHECK_EQ(host.exports_closed(), 4u);
  host.close_descriptor(image.fd);
  CHECK(host.unclaimed_violations() == 0u); }

TEST(display_show, an_announcement_reaches_the_main_loop_only_while_the_thread_is_wanted)
{ MockHost host;
  Exports exports;
  std::atomic<std::uint32_t> shown{0u};
  { DisplayShow show(host, &exported, &exports, &counted_routine, &shown);
    show.announce();
    CHECK_EQ(host.run_main_loop(), 0u);
    CHECK_STATUS(show.start(), Status::ok);
    show.announce();
    CHECK_EQ(host.run_main_loop(), 1u);
    CHECK_EQ(shown.load(), 1u);
    show.stop();
    show.announce();
    CHECK_EQ(host.run_main_loop(), 0u);
    CHECK(!show.abandoned()); }
  CHECK_EQ(shown.load(), 1u);
  CHECK(host.unclaimed_violations() == 0u); }

TEST(display_show, a_thread_left_in_the_host_driver_holds_and_announces_nothing_when_it_returns)
{ MockHost host;
  host.set_clock(1000u);
  StuckExport stuck;
  stuck.fd = host.open_descriptor();
  { DisplayShow show(host, &export_in_the_host_driver, &stuck, &counted_routine, &stuck.held);
    stuck.show = &show;
    CHECK_STATUS(show.start(), Status::ok);
    void *const thread = DisplayShowProbe::thread(show);
    show.wake();
    const timespec pause = {0, 100000};
    while (!stuck.entered) nanosleep(&pause, nullptr);
    std::thread pusher(push_clock_to_the_stop_budget, std::ref(host));
    show.stop();
    pusher.join();
    CHECK(show.abandoned());
    CHECK(!show.running());
    CHECK_STATUS(show.start(), Status::invalid_state);
    stuck.released = true;
    host.join_thread(thread);
    CHECK_STATUS(stuck.answer.load(), Status::invalid_state);
    CHECK_EQ(stuck.held.load(), 1u);
    CHECK_EQ(host.run_main_loop(), 0u);
    AvExportedImage taken = {};
    CHECK(!show.take(0u, taken));
    CHECK_EQ(host.exports_closed(), 0u);
    DisplayShowProbe::release(show, host); }
  host.close_descriptor(stuck.fd);
  CHECK(host.unclaimed_violations() == 0u); }

TEST(display_show, a_host_with_no_mutex_event_or_thread_leaves_it_stopped)
{ MockHost host;
  Exports exports;
  host.fail_mutex_at(1u);
  { DisplayShow show(host, &exported, &exports, &counted_routine, &announced);
    CHECK_STATUS(show.start(), Status::no_memory);
    CHECK(!show.running());
    CHECK(show.invariants_hold()); }
  host.fail_event_at(1u);
  { DisplayShow show(host, &exported, &exports, &counted_routine, &announced);
    CHECK_STATUS(show.start(), Status::no_memory);
    CHECK(!show.running());
    CHECK(show.invariants_hold()); }
  host.fail_main_loop_call_at(1u);
  { DisplayShow show(host, &exported, &exports, &counted_routine, &announced);
    CHECK_STATUS(show.start(), Status::no_memory);
    CHECK(!show.running());
    CHECK_EQ(host.live_main_loop_calls(), 0u);
    CHECK(show.invariants_hold()); }
  host.fail_thread_start_at(1u);
  { DisplayShow show(host, &exported, &exports, &counted_routine, &announced);
    CHECK_STATUS(show.start(), Status::no_memory);
    CHECK(!show.running());
    CHECK_STATUS(show.start(), Status::ok);
    CHECK(show.running());
    CHECK(show.invariants_hold()); }
  CHECK(host.unclaimed_violations() == 0u); }

TEST(display_show_take_asked, hands_the_latest_key_asked_for_a_head_once_and_nothing_once_forgotten)
{ MockHost host;
  Exports exports;
  DisplayShow show(host, &exported, &exports, &counted_routine, &announced);
  exports.show = &show;
  std::uint64_t key = 0u;
  show.ask(1u, 0x11u);
  CHECK(!show.take_asked(1u, key));
  CHECK_STATUS(show.start(), Status::ok);
  CHECK(!show.take_asked(1u, key));
  show.ask(1u, 0x11u);
  show.ask(1u, 0x22u);
  show.ask(DisplayClock::heads, 0x33u);
  key = 7u;
  CHECK(!show.take_asked(0u, key));
  CHECK_EQ(key, 7u);
  CHECK(show.take_asked(1u, key));
  CHECK_EQ(key, 0x22u);
  CHECK(!show.take_asked(1u, key));
  CHECK(!show.take_asked(DisplayClock::heads, key));
  show.ask(0u, 0x44u);
  show.forget();
  CHECK(!show.take_asked(0u, key));
  show.stop();
  CHECK(host.unclaimed_violations() == 0u); }
