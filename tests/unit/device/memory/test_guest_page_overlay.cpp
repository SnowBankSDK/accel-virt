#include "core/support/status.hpp"
#include "device/control/control_request.hpp"
#include "device/memory/guest_page_overlay.hpp"
#include "device/memory/guest_ram_lending.hpp"
#include "device/memory/lent_pages.hpp"
#include "harness/context/recording_context_plane.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/host_violation.hpp"
#include "harness/host/mock_host.hpp"
#include "harness/host/mock_request.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

using av::ControlRequest;
using av::GuestPageOverlay;
using av::GuestRamLending;
using av::LentPages;
using av::MockHost;
using av::MockRequest;
using av::RecordingContextPlane;
using av::Status;

namespace av {

struct GrowableArrayProbe {
    template <typename T>
    static void corrupt_capacity(GrowableArray<T> &array, std::uint32_t capacity) { array.capacity_ = capacity; }
};

struct GuestPageOverlayProbe {
    static void set_runs_capacity(GuestPageOverlay &overlay, std::uint32_t capacity)
    {
        GrowableArrayProbe::corrupt_capacity(overlay.runs_, capacity);
    }
    static void set_extents_capacity(GuestPageOverlay &overlay, std::uint32_t capacity)
    {
        GrowableArrayProbe::corrupt_capacity(overlay.extents_, capacity);
    }
    static void miscount(GuestPageOverlay &overlay) { overlay.planned_ += 1u; }
    static void set_laid(GuestPageOverlay &overlay, std::uint32_t laid) { overlay.laid_ = laid; }
    static void repair(GuestPageOverlay &overlay, std::uint64_t covered) { overlay.planned_ = covered; }
};

}

namespace {

constexpr std::uint64_t ram = 0x100000u;
constexpr std::uint64_t page = 4096u;
constexpr std::size_t   header = 32u;

class EntryList {
public:
    explicit EntryList(std::uint32_t capacity)
        : bytes_(static_cast<std::uint8_t *>(std::calloc(header + capacity * 16u, 1u))), count_(0u) {}
    ~EntryList() { std::free(bytes_); }
    EntryList(const EntryList &) = delete;
    EntryList &operator=(const EntryList &) = delete;
    EntryList &add(std::uint64_t address, std::uint32_t length)
    {
        std::memcpy(bytes_ + header + count_ * 16u, &address, 8);
        std::memcpy(bytes_ + header + count_ * 16u + 8u, &length, 4);
        count_++;
        return *this;
    }
    std::size_t         size() const { return header + count_ * 16u; }
    const std::uint8_t *bytes() const { return bytes_; }

private:
    std::uint8_t *bytes_;
    std::uint32_t count_;
};

class BlobMemory {
public:
    explicit BlobMemory(std::uint64_t size) : fd_(memfd_create("blob", MFD_CLOEXEC)), size_(size), bytes_(nullptr)
    {
        if (fd_ < 0 || ftruncate(fd_, static_cast<off_t>(size)) != 0) std::abort();
        bytes_ = static_cast<std::uint8_t *>(mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0));
    }
    ~BlobMemory()
    {
        munmap(bytes_, size_);
        close(fd_);
    }
    BlobMemory(const BlobMemory &) = delete;
    BlobMemory &operator=(const BlobMemory &) = delete;
    int            fd() const { return fd_; }
    std::uint64_t  size() const { return size_; }
    std::uint8_t  *bytes() const { return bytes_; }

private:
    int           fd_;
    std::uint64_t size_;
    std::uint8_t *bytes_;
};

class Fixture {
public:
    explicit Fixture(std::uint64_t blob_bytes = 4u * page)
        : lent_(host_), memory_(blob_bytes), owner_(host_, lent_, blob_bytes, -1, plane_, 1u),
          overlay_(host_, lent_, owner_)
    { host_.add_guest_ram(ram, 0x10000u); }
    ~Fixture() { overlay_.release(host_); }
    MockHost         &host() { return host_; }
    LentPages        &lent() { return lent_; }
    BlobMemory       &memory() { return memory_; }
    GuestRamLending  &owner() { return owner_; }
    GuestPageOverlay &overlay() { return overlay_; }
    Status add(const EntryList &list, std::uint32_t entries)
    {
        MockRequest    mock(list.bytes(), list.size());
        ControlRequest request(host_, &mock);
        const Status   planned = overlay_.plan(host_, request, header, entries, memory_.size());
        return planned == Status::ok ? overlay_.lay(host_, memory_.fd(), keep_on_) : planned;
    }

private:
    MockHost         host_;
    LentPages             lent_;
    BlobMemory            memory_;
    RecordingContextPlane plane_;
    GuestRamLending       owner_;
    GuestPageOverlay      overlay_;
    std::uint32_t         keep_on_ = 0u;
};

}

TEST(guest_page_overlay_plan, the_guests_pages_and_the_blobs_memory_are_one_until_restored)
{ Fixture fixture;
  std::uint8_t *const second = fixture.host().guest_ram(ram + 5u * page);
  std::uint8_t *const first = fixture.host().guest_ram(ram + 2u * page);
  first[10] = 0x11u;
  second[page + 20u] = 0x22u;
  EntryList one(1u);
  one.add(ram + 2u * page, static_cast<std::uint32_t>(page));
  CHECK_STATUS(fixture.add(one, 1u), Status::ok);
  CHECK_EQ(fixture.overlay().planned(), page);
  EntryList two(1u);
  two.add(ram + 5u * page, static_cast<std::uint32_t>(2u * page));
  CHECK_STATUS(fixture.add(two, 1u), Status::ok);
  CHECK(fixture.overlay().invariants_hold());
  CHECK_EQ(fixture.overlay().planned(), 3u * page);
  CHECK_EQ(fixture.overlay().runs(), 2u);
  CHECK_EQ(fixture.host().overlaid_bytes(), 3u * page);
  CHECK_EQ(fixture.lent().count(), 3u);
  CHECK_EQ(fixture.memory().bytes()[10], 0x11u);
  CHECK_EQ(fixture.memory().bytes()[2u * page + 20u], 0x22u);
  fixture.memory().bytes()[page + 7u] = 0x33u;
  CHECK_EQ(second[7], 0x33u);
  first[40] = 0x44u;
  CHECK_EQ(fixture.memory().bytes()[40], 0x44u);
  fixture.overlay().release(fixture.host());
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
  CHECK_EQ(fixture.lent().count(), 0u);
  CHECK_EQ(fixture.overlay().planned(), 0u);
  CHECK_EQ(fixture.host().live_guest_mappings(), 0u);
  CHECK_EQ(second[7], 0x33u);
  CHECK_EQ(first[40], 0x44u);
  fixture.memory().bytes()[page + 8u] = 0x55u;
  CHECK(second[8] != 0x55u);
  CHECK(fixture.overlay().invariants_hold()); }

TEST(guest_page_overlay_plan, entries_across_boundaries_and_past_the_first_record_are_all_laid)
{ Fixture fixture(80u * page);
  fixture.host().split_guest_memory_at(ram + page);
  EntryList across(1u);
  across.add(ram, static_cast<std::uint32_t>(2u * page));
  CHECK_STATUS(fixture.add(across, 1u), Status::ok);
  CHECK_EQ(fixture.overlay().runs(), 2u);
  EntryList many(14u);
  for (std::uint32_t entry = 0u; entry < 14u; entry++) many.add(ram + (2u + entry) * page, static_cast<std::uint32_t>(page));
  CHECK_STATUS(fixture.add(many, 14u), Status::ok);
  CHECK_EQ(fixture.overlay().planned(), 16u * page);
  CHECK(fixture.overlay().invariants_hold()); }

TEST(guest_page_overlay_plan, a_bad_piece_lays_nothing_of_itself)
{ struct Case {
      const char   *what;
      std::uint64_t address;
      std::uint32_t length;
      std::uint32_t entries;
      Status        status;
  };
  const Case cases[] = {
      {"no entries", ram, 0x1000u, 0u, Status::invalid_parameter},
      {"a short list", ram, 0x1000u, 2u, Status::invalid_parameter},
      {"an empty entry", ram, 0u, 1u, Status::invalid_parameter},
      {"an entry off a page", ram + 8u, 0x1000u, 1u, Status::invalid_parameter},
      {"a length not whole pages", ram, 0x1800u, 1u, Status::invalid_parameter},
      {"a wrapping entry", 0xFFFFFFFFFFFFF000ull, 0x2000u, 1u, Status::invalid_parameter},
      {"past the blob", ram, 0x5000u, 1u, Status::invalid_parameter},
      {"nothing there", 0x900000u, 0x1000u, 1u, Status::not_found},
      {"not guest RAM", 0x800000u, 0x1000u, 1u, Status::not_supported},
  };
  for (const Case &c : cases) {
      Fixture fixture;
      fixture.host().add_bounce_region(0x800000u, 0x10000u);
      EntryList single(1u);
      single.add(c.address, c.length);
      CHECK_STATUS(fixture.add(single, c.entries), c.status);
      CHECK_EQ(fixture.overlay().planned(), 0u);
      CHECK_EQ(fixture.lent().count(), 0u);
      CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
      CHECK_EQ(fixture.host().live_guest_mappings(), 0u);
  } }

TEST(guest_page_overlay_plan, a_page_already_lent_is_refused_and_earlier_runs_stay)
{ Fixture fixture;
  EntryList first(1u);
  first.add(ram, static_cast<std::uint32_t>(page));
  CHECK_STATUS(fixture.add(first, 1u), Status::ok);
  EntryList again(2u);
  again.add(ram + page, static_cast<std::uint32_t>(page)).add(ram, static_cast<std::uint32_t>(page));
  CHECK_STATUS(fixture.add(again, 2u), Status::conflict);
  CHECK_EQ(fixture.overlay().planned(), 2u * page);
  CHECK_EQ(fixture.lent().count(), 2u);
  CHECK_EQ(fixture.host().overlaid_bytes(), page);
  CHECK(!fixture.overlay().whole());
  GuestPageOverlay other(fixture.host(), fixture.lent(), fixture.owner());
  MockRequest      mock(first.bytes(), first.size());
  ControlRequest   request(fixture.host(), &mock);
  CHECK_STATUS(other.plan(fixture.host(), request, header, 1u, fixture.memory().size()), Status::conflict);
  CHECK_EQ(other.planned(), 0u);
  fixture.overlay().release(fixture.host());
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
  CHECK_STATUS(other.plan(fixture.host(), request, header, 1u, fixture.memory().size()), Status::ok);
  CHECK(other.invariants_hold());
  other.release(fixture.host()); }

TEST(guest_page_overlay_plan, a_run_the_host_refuses_or_cannot_record_is_left_as_it_was)
{ { Fixture fixture;
    fixture.host().fail_overlay_at(1u);
    EntryList single(1u);
    single.add(ram, static_cast<std::uint32_t>(page));
    CHECK_STATUS(fixture.add(single, 1u), Status::not_supported);
    CHECK(!fixture.overlay().whole());
    CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
    fixture.overlay().release(fixture.host());
    CHECK_EQ(fixture.lent().count(), 0u);
    CHECK_EQ(fixture.host().live_guest_mappings(), 0u); }
  for (std::uint32_t nth = 1u; nth <= 3u; nth++) {
    Fixture fixture;
    fixture.host().fail_allocation_at(nth);
    EntryList single(1u);
    single.add(ram, static_cast<std::uint32_t>(page));
    CHECK_STATUS(fixture.add(single, 1u), Status::no_memory);
    CHECK_EQ(fixture.lent().count(), 0u);
    CHECK_EQ(fixture.overlay().planned(), 0u);
    CHECK_EQ(fixture.host().live_guest_mappings(), 0u); }
  { Fixture fixture;
    fixture.host().fail_allocation_at(4u);
    EntryList single(1u);
    single.add(ram, static_cast<std::uint32_t>(page));
    CHECK_STATUS(fixture.add(single, 1u), Status::no_memory);
    CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
    CHECK_EQ(fixture.lent().count(), 0u); }
  Fixture fixture;
  EntryList single(1u);
  single.add(ram, static_cast<std::uint32_t>(page));
  CHECK_STATUS(fixture.add(single, 1u), Status::ok);
  fixture.host().fail_restore_at(1u);
  const std::uint32_t logged = fixture.host().logged();
  fixture.overlay().release(fixture.host());
  CHECK_EQ(fixture.host().logged(), logged + 1u);
  CHECK_EQ(fixture.lent().count(), 0u);
  CHECK_STATUS(fixture.host().restore_guest_run(fixture.host().guest_ram(ram), page), Status::ok); }

TEST(guest_page_overlay_invariants, a_record_that_is_not_its_runs_breaks_them)
{ Fixture fixture;
  EntryList single(1u);
  single.add(ram, static_cast<std::uint32_t>(page));
  CHECK_STATUS(fixture.add(single, 1u), Status::ok);
  CHECK(fixture.overlay().invariants_hold());
  av::GuestPageOverlayProbe::miscount(fixture.overlay());
  CHECK(!fixture.overlay().invariants_hold());
  av::GuestPageOverlayProbe::repair(fixture.overlay(), page);
  fixture.lent().release(ram, page);
  CHECK(!fixture.overlay().invariants_hold());
  CHECK_STATUS(fixture.lent().claim(ram, page, fixture.owner()), Status::ok);
  CHECK(fixture.overlay().invariants_hold()); }

TEST(guest_page_overlay_extents, name_each_stretch_of_guest_address_space_in_the_order_the_blob_is_laid)
{ Fixture fixture;
  CHECK_EQ(fixture.overlay().extents(), 0u);
  EntryList apart(2u);
  apart.add(ram + 5u * page, static_cast<std::uint32_t>(2u * page));
  apart.add(ram + 2u * page, static_cast<std::uint32_t>(page));
  CHECK_STATUS(fixture.add(apart, 2u), Status::ok);
  CHECK_EQ(fixture.overlay().extents(), 2u);
  CHECK_EQ(fixture.overlay().extent_address(0u), ram + 5u * page);
  CHECK_EQ(fixture.overlay().extent_length(0u), 2u * page);
  CHECK_EQ(fixture.overlay().extent_address(1u), ram + 2u * page);
  CHECK_EQ(fixture.overlay().extent_length(1u), page);
  CHECK(fixture.overlay().invariants_hold()); }

TEST(guest_page_overlay_plan, a_mapping_that_covers_nothing_is_not_found_and_leaves_nothing_laid)
{ Fixture fixture;
  fixture.host().empty_mapping_at(1u);
  EntryList single(1u);
  single.add(ram, static_cast<std::uint32_t>(page));
  CHECK_STATUS(fixture.add(single, 1u), Status::not_found);
  CHECK(fixture.host().claim(av::HostViolation::unknown_handle));
  CHECK_EQ(fixture.lent().count(), 0u);
  CHECK_EQ(fixture.overlay().planned(), 0u);
  CHECK(fixture.overlay().invariants_hold()); }

TEST(guest_page_overlay_invariants, a_broken_run_list_or_extent_list_breaks_them)
{ Fixture runs;
  EntryList single(1u);
  single.add(ram, static_cast<std::uint32_t>(page));
  CHECK_STATUS(runs.add(single, 1u), Status::ok);
  av::GuestPageOverlayProbe::set_runs_capacity(runs.overlay(), 12u);
  CHECK(!runs.overlay().invariants_hold());
  av::GuestPageOverlayProbe::set_runs_capacity(runs.overlay(), 8u);
  CHECK(runs.overlay().invariants_hold());
  av::GuestPageOverlayProbe::set_extents_capacity(runs.overlay(), 12u);
  CHECK(!runs.overlay().invariants_hold());
  av::GuestPageOverlayProbe::set_extents_capacity(runs.overlay(), 8u);
  CHECK(runs.overlay().invariants_hold()); }

TEST(guest_page_overlay_lay, laying_is_given_up_between_runs_and_uncovering_leaves_the_pages_claimed)
{ Fixture fixture;
  EntryList apart(2u);
  apart.add(ram, static_cast<std::uint32_t>(page)).add(ram + 3u * page, static_cast<std::uint32_t>(page));
  MockRequest    mock(apart.bytes(), apart.size());
  ControlRequest request(fixture.host(), &mock);
  CHECK_STATUS(fixture.overlay().plan(fixture.host(), request, header, 2u, fixture.memory().size()), Status::ok);
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
  CHECK(!fixture.overlay().whole());
  const std::uint32_t given_up = 1u;
  CHECK_STATUS(fixture.overlay().lay(fixture.host(), fixture.memory().fd(), given_up), Status::invalid_state);
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
  const std::uint32_t keep_on = 0u;
  CHECK_STATUS(fixture.overlay().lay(fixture.host(), fixture.memory().fd(), keep_on), Status::ok);
  CHECK(fixture.overlay().whole());
  CHECK_EQ(fixture.host().overlaid_bytes(), 2u * page);
  fixture.overlay().uncover(fixture.host());
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
  CHECK_EQ(fixture.lent().count(), 2u);
  CHECK_EQ(fixture.host().live_guest_mappings(), 2u);
  CHECK(fixture.overlay().invariants_hold());
  fixture.overlay().release(fixture.host());
  CHECK_EQ(fixture.lent().count(), 0u);
  CHECK_EQ(fixture.host().live_guest_mappings(), 0u); }

TEST(guest_page_overlay_invariants, more_runs_laid_than_planned_breaks_them)
{ Fixture fixture;
  av::GuestPageOverlayProbe::set_laid(fixture.overlay(), 1u);
  CHECK(!fixture.overlay().invariants_hold());
  av::GuestPageOverlayProbe::set_laid(fixture.overlay(), 0u);
  CHECK(fixture.overlay().invariants_hold()); }
