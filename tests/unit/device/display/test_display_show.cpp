#include "device/display/display_show.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/mock_host.hpp"

#include <atomic>
#include <cstdint>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using av::DisplayClock;
using av::DisplayShow;
using av::MockHost;
using av::Status;

namespace {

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
  DisplayShow show(host, &exported, &exports);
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
  DisplayShow show(host, &exported, &exports);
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
  DisplayShow show(host, &exported, &exports);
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
  { DisplayShow show(host, &exported, &exports);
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
    show.stop();
    CHECK_STATUS(show.hold(1u, image, show.generation()), Status::ok);
    CHECK(show.invariants_hold()); }
  CHECK_EQ(host.exports_closed(), 3u);
  host.close_descriptor(image.fd);
  CHECK(host.unclaimed_violations() == 0u); }

TEST(display_show, a_host_with_no_mutex_event_or_thread_leaves_it_stopped)
{ MockHost host;
  Exports exports;
  host.fail_mutex_at(1u);
  { DisplayShow show(host, &exported, &exports);
    CHECK_STATUS(show.start(), Status::no_memory);
    CHECK(!show.running());
    CHECK(show.invariants_hold()); }
  host.fail_event_at(1u);
  { DisplayShow show(host, &exported, &exports);
    CHECK_STATUS(show.start(), Status::no_memory);
    CHECK(!show.running());
    CHECK(show.invariants_hold()); }
  host.fail_thread_start_at(1u);
  { DisplayShow show(host, &exported, &exports);
    CHECK_STATUS(show.start(), Status::no_memory);
    CHECK(!show.running());
    CHECK_STATUS(show.start(), Status::ok);
    CHECK(show.running());
    CHECK(show.invariants_hold()); }
  CHECK(host.unclaimed_violations() == 0u); }
