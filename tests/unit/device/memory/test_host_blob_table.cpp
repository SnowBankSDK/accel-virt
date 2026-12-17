#include "core/support/status.hpp"
#include "core/trace/state_writer.hpp"
#include "device/control/status_answers.hpp"
#include "device/abi/av_executor.h"
#include "device/memory/host_blob_owners.hpp"
#include "device/memory/guest_ram_lendings.hpp"
#include "device/memory/host_blob_errand.hpp"
#include "device/memory/host_blob_table.hpp"
#include "harness/context/recording_context_plane.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/host_violation.hpp"
#include "harness/host/mock_host.hpp"
#include "harness/host/mock_request.hpp"
#include "device/control/control_request.hpp"
#include "device/control/held_requests.hpp"
#include "harness/memory/host_blob_maker.hpp"
#include "harness/memory/host_blob_table_probe.hpp"
#include "proto/resources/host_blob_id.hpp"
#include "proto/resources/host_memory_request.hpp"

#include <cstdint>
#include <cstring>

#include <fcntl.h>

namespace av {

struct KeyedSlotsProbe {
    template <typename Key, typename Entry>
    static void corrupt_count(KeyedSlots<Key, Entry> &table, std::uint32_t count) { table.count_ = count; }
};

struct ObjectPoolProbe {
    template <typename T>
    static void corrupt_live_count(ObjectPool<T> &pool) { pool.live_ += 1u; }
};

}

using av::HostBlobId;
using av::HostBlobMaker;
using av::HostBlobOwners;
using av::HostBlobTable;
using av::HostMemoryRequest;
using av::HostViolation;
using av::MockHost;
using av::RecordingContextPlane;
using av::Status;

namespace {

constexpr std::uint64_t page = 0x1000u;
constexpr std::uint32_t first = HostBlobId::first;
constexpr std::uint32_t context = 3u;

HostMemoryRequest upload() { return HostMemoryRequest(HostMemoryRequest::Kind::upload, 0u); }

av::StatusAnswers status_answer()
{
    av::StatusAnswers answers;
    for (unsigned status = 0u; status <= static_cast<unsigned>(av::Status::malformed); status++)
        answers.when(static_cast<av::Status>(status), status);
    return answers;
}

const std::uint8_t empty_request[24] = {};

class Fixture {
public:
    Fixture() : table_(host_), maker_(host_, table_)
    {
        host_.set_hostmem_size(16u * page);
        CHECK_STATUS(maker_.initialize(plane_), Status::ok);
    }

    MockHost              &host() { return host_; }
    RecordingContextPlane &plane() { return plane_; }
    HostBlobTable         &table() { return table_; }
    HostBlobMaker         &maker() { return maker_; }

private:
    MockHost              host_;
    RecordingContextPlane plane_;
    HostBlobTable         table_;
    HostBlobMaker         maker_;
};

}

TEST(host_blob_table_create, allocates_the_memory_asked_for_the_context_under_the_id)
{ Fixture fixture;
  const HostMemoryRequest vulkan(HostMemoryRequest::Kind::vulkan, 5u);
  CHECK_STATUS(fixture.maker().create(first + 4u, context, vulkan, 2u * page), Status::ok);
  CHECK(fixture.table().contains(first + 4u));
  CHECK_EQ(fixture.table().live(), 1u);
  CHECK_EQ(fixture.plane().memory_allocations(), 1u);
  CHECK_EQ(fixture.plane().last_memory().context, context);
  CHECK_EQ(fixture.plane().last_memory().key, first + 4u);
  CHECK_EQ(fixture.plane().last_memory().size, 2u * page);
  CHECK_EQ(fixture.plane().last_memory().request, vulkan.encoded());
  CHECK(fixture.table().owns(context, first + 4u));
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_create, refuses_an_id_outside_the_range_or_one_already_live)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first - 1u, context, upload(), page), Status::not_found);
  CHECK_STATUS(fixture.maker().create(0u, context, upload(), page), Status::not_found);
  CHECK_STATUS(fixture.maker().create(0xFFFFFFFFu, context, upload(), page), Status::ok);
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::conflict);
  CHECK_EQ(fixture.plane().memory_allocations(), 2u);
  CHECK_EQ(fixture.table().live(), 2u);
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_create, refuses_a_request_or_size_no_blob_can_have_before_allocating)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first, context, HostMemoryRequest(), page), Status::invalid_parameter);
  CHECK_STATUS(fixture.maker().create(first, context, HostMemoryRequest(0x109u), page), Status::invalid_parameter);
  CHECK_STATUS(fixture.maker().create(first, context, upload(), 0u), Status::invalid_parameter);
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page + 1u), Status::invalid_parameter);
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page - 1u), Status::invalid_parameter);
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page, 0x7F3A00001000u), Status::invalid_parameter);
  CHECK_STATUS(fixture.maker().create(first, context, HostMemoryRequest(HostMemoryRequest::Kind::placed, 2u), page),
               Status::invalid_parameter);
  CHECK_STATUS(fixture.maker().create(first, context, HostMemoryRequest(HostMemoryRequest::Kind::placed_heap, 0u), page),
               Status::invalid_parameter);
  CHECK_EQ(fixture.plane().memory_allocations(), 0u);
  CHECK_EQ(fixture.table().live(), 0u);
  CHECK_STATUS(fixture.maker().create(first, context, HostMemoryRequest(HostMemoryRequest::Kind::readback, 0u), page),
               Status::ok); }

TEST(host_blob_table_create, keeps_blobs_well_past_the_old_range)
{ MockHost              host;
  RecordingContextPlane plane;
  HostBlobTable         table(host);
  HostBlobMaker         maker(host, table);
  host.set_hostmem_size(400u * page);
  CHECK_STATUS(maker.initialize(plane), Status::ok);
  constexpr std::uint32_t many = 20000u;
  for (std::uint32_t index = 0u; index < many; index++)
      CHECK_STATUS(maker.create(first + index * 7u, context + index % 5u, upload(), page), Status::ok);
  CHECK_EQ(table.live(), many);
  CHECK(table.invariants_hold());
  CHECK(table.owns(context + (many - 1u) % 5u, first + (many - 1u) * 7u));
  CHECK(!table.contains(first + 1u));
  std::uint32_t caching = 0u;
  for (std::uint32_t placed = 0u; placed < 200u; placed++) {
      const std::uint32_t at = (placed * 37u) % 200u;
      CHECK_STATUS(table.map(first + placed * 7u, std::uint64_t{at} * 2u * page, caching), Status::ok);
  }
  CHECK(table.invariants_hold());
  CHECK_STATUS(table.map(first + 300u * 7u, 2u * page, caching), Status::invalid_parameter);
  CHECK_STATUS(table.map(first + 300u * 7u, 3u * page, caching), Status::ok);
  CHECK_STATUS(table.unmap(first + 300u * 7u), Status::ok);
  CHECK_EQ(host.live_placements(), 200u);
  maker.release_all();
  CHECK_EQ(table.live(), 0u);
  CHECK_EQ(host.live_placements(), 0u);
  CHECK(table.invariants_hold()); }

TEST(host_blob_table_create, a_table_that_cannot_grow_is_out_of_memory_before_the_library_is_asked)
{ Fixture fixture;
  fixture.host().fail_allocation_at(1u);
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::no_memory);
  CHECK_EQ(fixture.plane().memory_allocations(), 0u);
  CHECK(!fixture.table().contains(first));
  CHECK(fixture.table().invariants_hold());
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  CHECK(fixture.table().contains(first)); }

TEST(host_blob_table_create, a_blob_with_nowhere_to_live_is_refused_before_the_library_is_asked)
{ Fixture fixture;
  for (std::uint32_t index = 0u; index <= 64u; index++)
      CHECK_STATUS(fixture.maker().create(first + index, context, upload(), page), Status::ok);
  CHECK_STATUS(fixture.maker().release(first + 64u), Status::ok);
  CHECK_EQ(fixture.table().live(), 64u);
  fixture.host().fail_allocation_at(1u);
  CHECK_STATUS(fixture.maker().create(first + 64u, context, upload(), page), Status::no_memory);
  CHECK_EQ(fixture.plane().memory_allocations(), 65u);
  CHECK_EQ(fixture.plane().freed_count(), 1u);
  CHECK_EQ(fixture.plane().freed(0u), first + 64u);
  CHECK(!fixture.table().contains(first + 64u));
  CHECK_EQ(fixture.table().live(), 64u);
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_create, memory_the_library_refuses_is_out_of_memory_and_leaves_nothing)
{ Fixture fixture;
  fixture.plane().refuse_memory_at(1u);
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::no_memory);
  CHECK(!fixture.table().contains(first));
  CHECK_EQ(fixture.plane().freed_count(), 0u);
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok); }

TEST(host_blob_table_create, an_answer_breaking_the_abi_is_refused_and_given_back)
{ Fixture without;
  without.plane().answer_without_descriptor();
  CHECK_STATUS(without.maker().create(first, context, upload(), page), Status::no_memory);
  CHECK_EQ(without.plane().freed_count(), 1u);
  CHECK_EQ(without.plane().freed(0u), first);
  CHECK_EQ(without.table().live(), 0u);
  Fixture short_answer;
  short_answer.plane().answer_short();
  CHECK_STATUS(short_answer.maker().create(first + 1u, context, upload(), 2u * page), Status::no_memory);
  CHECK_EQ(short_answer.plane().freed(0u), first + 1u);
  CHECK_EQ(short_answer.table().live(), 0u);
  const std::uint32_t refused[] = {0u, 3u, 0xFFFFFFFFu};
  for (const std::uint32_t caching : refused) {
      Fixture uncached;
      uncached.plane().answer_caching(caching);
      CHECK_STATUS(uncached.maker().create(first, context, upload(), page), Status::not_supported);
      CHECK_EQ(uncached.plane().freed_count(), 1u);
      CHECK_EQ(uncached.table().live(), 0u);
  }
  CHECK_EQ(short_answer.host().unclaimed_violations(), 0u); }

TEST(host_blob_table_create, more_memory_than_asked_is_kept_to_the_size_asked)
{ Fixture fixture;
  fixture.plane().answer_long();
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  std::uint32_t caching = 0u;
  CHECK_STATUS(fixture.table().map(first, 0u, caching), Status::ok);
  CHECK_EQ(fixture.host().last_placement().size, page);
  CHECK_STATUS(fixture.maker().create(first + 1u, context, upload(), page), Status::ok);
  CHECK_STATUS(fixture.table().map(first + 1u, page, caching), Status::ok);
  CHECK_STATUS(fixture.maker().release(first), Status::ok); }

TEST(host_blob_table_map, places_a_blob_and_answers_how_the_host_caches_it)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first, context, upload(), 2u * page), Status::ok);
  fixture.plane().answer_caching(AV_MEMORY_WRITE_COMBINED);
  CHECK_STATUS(fixture.maker().create(first + 1u, context, upload(), page), Status::ok);
  std::uint32_t caching = 0u;
  CHECK_STATUS(fixture.table().map(first, 4u * page, caching), Status::ok);
  CHECK_EQ(caching, static_cast<std::uint32_t>(AV_MEMORY_WRITE_BACK));
  CHECK(fixture.host().placed_at(4u * page) != nullptr);
  CHECK(fixture.table().invariants_hold());
  CHECK_STATUS(fixture.table().map(first + 1u, 6u * page, caching), Status::ok);
  CHECK_EQ(caching, static_cast<std::uint32_t>(AV_MEMORY_WRITE_COMBINED));
  CHECK_EQ(fixture.host().live_placements(), 2u);
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_map, keeps_placements_inside_the_region_and_apart)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first, context, upload(), 2u * page), Status::ok);
  CHECK_STATUS(fixture.maker().create(first + 1u, context, upload(), 2u * page), Status::ok);
  std::uint32_t caching = 77u;
  CHECK_STATUS(fixture.table().map(first + 2u, 0u, caching), Status::not_found);
  CHECK_STATUS(fixture.table().map(first - 1u, 0u, caching), Status::not_found);
  CHECK_STATUS(fixture.table().map(first, 15u * page, caching), Status::invalid_parameter);
  CHECK_STATUS(fixture.table().map(first, 16u * page, caching), Status::invalid_parameter);
  CHECK_STATUS(fixture.table().map(first, page + 1u, caching), Status::invalid_parameter);
  CHECK_EQ(caching, 77u);
  CHECK_STATUS(fixture.table().map(first, 14u * page, caching), Status::ok);
  CHECK_STATUS(fixture.table().map(first, 0u, caching), Status::invalid_parameter);
  CHECK_STATUS(fixture.table().map(first + 1u, 13u * page, caching), Status::invalid_parameter);
  CHECK_STATUS(fixture.table().map(first + 1u, 12u * page, caching), Status::ok);
  CHECK_EQ(fixture.host().live_placements(), 2u);
  CHECK_EQ(fixture.host().unclaimed_violations(), 0u);
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_map, a_host_that_cannot_map_it_is_out_of_memory_and_it_can_be_placed_later)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  fixture.host().fail_placement_at(1u);
  std::uint32_t caching = 77u;
  CHECK_STATUS(fixture.table().map(first, 0u, caching), Status::no_memory);
  CHECK_EQ(caching, 77u);
  CHECK_EQ(fixture.host().live_placements(), 0u);
  CHECK_STATUS(fixture.table().map(first, 0u, caching), Status::ok); }

TEST(host_blob_table_map, a_placement_that_cannot_be_noted_is_out_of_memory_and_not_made)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  fixture.host().fail_allocation_at(1u);
  std::uint32_t caching = 77u;
  CHECK_STATUS(fixture.table().map(first, 0u, caching), Status::no_memory);
  CHECK_EQ(caching, 77u);
  CHECK_EQ(fixture.host().live_placements(), 0u);
  CHECK(fixture.table().invariants_hold());
  CHECK_STATUS(fixture.table().map(first, 0u, caching), Status::ok);
  CHECK_EQ(fixture.host().live_placements(), 1u); }

TEST(host_blob_table_unmap, takes_a_placement_out_and_frees_its_pages_for_another)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  CHECK_STATUS(fixture.maker().create(first + 1u, context, upload(), page), Status::ok);
  CHECK_STATUS(fixture.table().unmap(first + 2u), Status::not_found);
  CHECK_STATUS(fixture.table().unmap(first), Status::invalid_parameter);
  std::uint32_t caching = 0u;
  CHECK_STATUS(fixture.table().map(first, 0u, caching), Status::ok);
  CHECK_STATUS(fixture.table().unmap(first), Status::ok);
  CHECK_EQ(fixture.host().live_placements(), 0u);
  CHECK_STATUS(fixture.table().unmap(first), Status::invalid_parameter);
  CHECK_STATUS(fixture.table().map(first + 1u, 0u, caching), Status::ok);
  CHECK(fixture.table().contains(first));
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_release, frees_the_memory_under_its_id_and_takes_it_out_of_the_region)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().release(first), Status::not_found);
  CHECK_STATUS(fixture.maker().release(7u), Status::not_found);
  CHECK_STATUS(fixture.maker().create(first + 9u, context, upload(), page), Status::ok);
  const int fd = fixture.host().last_placement().fd;
  std::uint32_t caching = 0u;
  CHECK_STATUS(fixture.table().map(first + 9u, 0u, caching), Status::ok);
  const int placed = fixture.host().last_placement().fd;
  CHECK(fd != placed);
  CHECK(fixture.host().descriptor_open(placed));
  CHECK_STATUS(fixture.maker().release(first + 9u), Status::ok);
  CHECK(!fixture.table().contains(first + 9u));
  CHECK(!fixture.host().descriptor_open(placed));
  CHECK_EQ(fixture.host().live_placements(), 0u);
  CHECK_EQ(fixture.plane().freed_count(), 1u);
  CHECK_EQ(fixture.plane().freed(0u), first + 9u);
  CHECK(!fixture.table().owns(context, first + 9u));
  CHECK_STATUS(fixture.maker().release(first + 9u), Status::not_found);
  CHECK_STATUS(fixture.maker().create(first + 9u, context, upload(), page), Status::ok);
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_release_all, frees_every_blob_as_a_reset_does)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  CHECK_STATUS(fixture.maker().create(first + 2u, context + 1u, upload(), page), Status::ok);
  std::uint32_t caching = 0u;
  CHECK_STATUS(fixture.table().map(first + 2u, 0u, caching), Status::ok);
  fixture.maker().release_all();
  CHECK_EQ(fixture.table().live(), 0u);
  CHECK_EQ(fixture.host().live_placements(), 0u);
  CHECK_EQ(fixture.plane().freed_count(), 2u);
  CHECK_EQ(fixture.plane().freed(0u), first);
  CHECK_EQ(fixture.plane().freed(1u), first + 2u);
  fixture.maker().release_all();
  CHECK_EQ(fixture.plane().freed_count(), 2u);
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table, going_away_closes_its_blobs_and_leaves_the_library_s_memory_to_the_domain)
{ MockHost host;
  host.set_hostmem_size(16u * page);
  RecordingContextPlane plane;
  int placed = -1;
  { HostBlobTable table(host);
    HostBlobMaker maker(host, table);
    CHECK_STATUS(maker.initialize(plane), Status::ok);
    CHECK_STATUS(maker.create(first, context, upload(), page), Status::ok);
    std::uint32_t caching = 0u;
    CHECK_STATUS(table.map(first, 0u, caching), Status::ok);
    placed = host.last_placement().fd; }
  CHECK(!host.descriptor_open(placed));
  CHECK_EQ(host.live_placements(), 0u);
  CHECK_EQ(plane.freed_count(), 0u);
  CHECK_EQ(host.live_mutexes(), 0u); }

TEST(host_blob_table_owns, answers_only_for_a_live_blob_of_that_context)
{ Fixture fixture;
  CHECK(!fixture.table().owns(context, first));
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  CHECK(fixture.table().owns(context, first));
  CHECK(!fixture.table().owns(context + 1u, first));
  CHECK(!fixture.table().owns(context, first + 1u));
  CHECK(!fixture.table().owns(context, first - 1u));
  CHECK(!fixture.table().owns(context, 0u));
  CHECK(!fixture.table().contains(first - 1u));
  CHECK(!fixture.table().contains(0xFFFFFFFFu));
  CHECK(!fixture.table().contains(first + 1u));
  CHECK(fixture.table().contains(first));
  CHECK_STATUS(fixture.maker().release(first), Status::ok);
  CHECK(!fixture.table().owns(context, first)); }

TEST(host_blob_table_owns, answers_the_same_through_the_owners_a_context_asks)
{ Fixture fixture;
  HostBlobOwners &owners = fixture.table();
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  CHECK(owners.owns(context, first));
  CHECK(!owners.owns(context + 1u, first));
  CHECK_STATUS(fixture.maker().release(first), Status::ok);
  CHECK(!owners.owns(context, first)); }

TEST(host_blob_table_initialize, nothing_is_made_before_the_lock_exists_and_it_is_made_once)
{ MockHost host;
  host.set_hostmem_size(16u * page);
  RecordingContextPlane plane;
  { HostBlobTable       table(host);
    av::HeldRequests    held(host);
    av::ServiceThread   service(host);
    av::WireRecorder    recorder(host);
    CHECK_STATUS(table.create(first, context, upload(), page, 0u, 0u), Status::invalid_state);
    CHECK(!table.owns(context, first));
    CHECK_EQ(plane.memory_allocations(), 0u);
    CHECK(table.invariants_hold());
    host.fail_mutex_at(1u);
    CHECK_STATUS(table.initialize(plane, service, held, recorder), Status::no_memory);
    CHECK_EQ(host.live_mutexes(), 0u);
    CHECK_STATUS(table.create(first, context, upload(), page, 0u, 0u), Status::invalid_state);
    CHECK_STATUS(table.initialize(plane, service, held, recorder), Status::ok);
    CHECK_STATUS(table.initialize(plane, service, held, recorder), Status::invalid_state);
    CHECK_EQ(host.live_mutexes(), 1u);
    CHECK(table.invariants_hold()); }
  CHECK_EQ(host.live_mutexes(), 0u); }

TEST(host_blob_table_adopt, lays_a_live_write_back_blob_over_the_pages_named)
{ Fixture fixture;
  fixture.host().add_guest_ram(0x100000u, 0x10000u);
  const HostMemoryRequest readback(HostMemoryRequest::Kind::readback, 0u);
  std::uint8_t entries[32u + 16u] = {};
  const std::uint64_t address = 0x102000u;
  const std::uint32_t length = 0x1000u;
  std::memcpy(entries + 32u, &address, sizeof address);
  std::memcpy(entries + 40u, &length, sizeof length);
  av::MockRequest     mock(entries, sizeof entries);
  CHECK_STATUS(fixture.maker().adopt(first, mock, 32u, 1u), Status::not_found);
  CHECK_STATUS(fixture.table().create_over_guest(first, context, readback, page), Status::ok);
  CHECK_STATUS(fixture.maker().adopt(first, mock, 32u, 1u), Status::ok);
  CHECK_EQ(fixture.host().overlaid_bytes(), page);
  char            bytes[512] = {};
  av::StateWriter writer(bytes, sizeof bytes);
  fixture.table().report(writer);
  CHECK(std::strstr(writer.dump(), "lent=true lender=true") != nullptr);
  CHECK_STATUS(fixture.maker().release(first), Status::ok);
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
  fixture.plane().answer_caching(AV_MEMORY_WRITE_COMBINED);
  CHECK_STATUS(fixture.table().create_over_guest(first, context, readback, page), Status::ok);
  CHECK_STATUS(fixture.maker().adopt(first, mock, 32u, 1u), Status::not_supported);
  CHECK_EQ(fixture.plane().freed_count(), 2u);
  CHECK_STATUS(fixture.maker().release(first), Status::ok);
  CHECK_STATUS(fixture.table().create_over_guest(first - 1u, context, readback, page), Status::not_found); }

TEST(host_blob_table_adopt, a_second_device_lending_the_same_pages_joins_the_first_ones_lending)
{ MockHost host;
  host.add_guest_ram(0x100000u, 0x10000u);
  host.set_hostmem_size(16u * page);
  av::GuestRamLendings lendings(host);
  RecordingContextPlane first_plane;
  RecordingContextPlane second_plane;
  RecordingContextPlane refusing;
  HostBlobTable         first_table(host);
  HostBlobTable         second_table(host);
  HostBlobTable         third_table(host);
  HostBlobMaker         first_maker(host, first_table);
  HostBlobMaker         second_maker(host, second_table);
  HostBlobMaker         third_maker(host, third_table);
  first_table.share_lendings(lendings);
  second_table.share_lendings(lendings);
  third_table.share_lendings(lendings);
  CHECK_STATUS(first_maker.initialize(first_plane), Status::ok);
  CHECK_STATUS(second_maker.initialize(second_plane), Status::ok);
  CHECK_STATUS(third_maker.initialize(refusing), Status::ok);
  const HostMemoryRequest readback(HostMemoryRequest::Kind::readback, 0u);
  std::uint8_t entries[32u + 16u] = {};
  const std::uint64_t address = 0x102000u;
  const std::uint32_t length = 0x1000u;
  std::memcpy(entries + 32u, &address, sizeof address);
  std::memcpy(entries + 40u, &length, sizeof length);
  av::MockRequest mock(entries, sizeof entries);
  CHECK_STATUS(first_table.create_over_guest(first, context, readback, page), Status::ok);
  CHECK_STATUS(first_maker.adopt(first, mock, 32u, 1u), Status::ok);
  CHECK_EQ(first_plane.memory_allocations(), 1u);
  AvHostMemory lender_memory = {-1, AV_MEMORY_WRITE_BACK, page};
  second_plane.alias_as(lender_memory);
  CHECK_STATUS(second_table.create_over_guest(first, context + 1u, readback, page), Status::ok);
  CHECK_STATUS(second_maker.adopt(first, mock, 32u, 1u), Status::ok);
  CHECK_EQ(second_plane.memory_allocations(), 0u);
  CHECK_EQ(second_plane.aliases(), 1u);
  CHECK(second_plane.last_alias().lender == &first_plane && second_plane.last_alias().lender_key == first);
  CHECK_EQ(host.overlaid_bytes(), page);
  CHECK_EQ(lendings.live(), 1u);
  CHECK_STATUS(first_maker.release(first), Status::ok);
  CHECK_EQ(host.overlaid_bytes(), page);
  CHECK_STATUS(second_maker.release(first), Status::ok);
  CHECK_EQ(host.overlaid_bytes(), 0u);
  CHECK_EQ(lendings.live(), 0u);
  CHECK_STATUS(first_table.create_over_guest(first, context, readback, page), Status::ok);
  CHECK_STATUS(first_maker.adopt(first, mock, 32u, 1u), Status::ok);
  CHECK_STATUS(third_table.create_over_guest(first, context + 2u, readback, page), Status::ok);
  CHECK_STATUS(third_maker.adopt(first, mock, 32u, 1u), Status::no_memory);
  CHECK_EQ(lendings.live(), 1u);
  CHECK_STATUS(first_maker.release(first), Status::ok);
  CHECK_EQ(lendings.live(), 0u); }

TEST(host_blob_table, reports_every_blob_and_where_it_is)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first + 1u, context, upload(), 2u * page), Status::ok);
  fixture.plane().answer_caching(AV_MEMORY_WRITE_COMBINED);
  CHECK_STATUS(fixture.maker().create(first + 2u, context + 1u, upload(), page), Status::ok);
  std::uint32_t caching = 0u;
  CHECK_STATUS(fixture.table().map(first + 1u, 3u * page, caching), Status::ok);
  char bytes[1024];
  av::StateWriter writer(bytes, sizeof bytes);
  fixture.table().report(writer);
  CHECK(std::strstr(writer.dump(), "host_blobs/0 live=2") != nullptr);
  CHECK(std::strstr(writer.dump(), "host_blob/16777217 context=3 size=8192 caching=1 mapped=true offset=12288") !=
        nullptr);
  CHECK(std::strstr(writer.dump(), "host_blob/16777218 context=4 size=4096 caching=2 mapped=false offset=0") != nullptr);
  CHECK(std::strstr(writer.dump(), "host_blob/16777216") == nullptr); }

TEST(host_blob_table, creates_places_and_releases_on_the_main_loop_only)
{ Fixture fixture;
  struct Call {
      HostBlobTable *table;
      Status         created;
      Status         mapped;
      Status         unmapped;
      Status         released;
  } call = {&fixture.table(), Status::ok, Status::ok, Status::ok, Status::ok};
  void *thread = nullptr;
  CHECK_STATUS(fixture.host().start_thread(
                   [](void *context_pointer) {
                       auto *const   c = static_cast<Call *>(context_pointer);
                       std::uint32_t caching = 0u;
                       c->created = c->table->create(first - 1u, context, upload(), page, 0u, 0u);
                       c->mapped = c->table->map(first - 1u, 0u, caching);
                       c->unmapped = c->table->unmap(first - 1u);
                       c->released = c->table->release(first - 1u);
                       c->table->release_all();
                       static_cast<void>(c->table->owns(context, first));
                   },
                   &call, thread),
               Status::ok);
  fixture.host().join_thread(thread);
  for (int count = 0; count < 5; count++) CHECK(fixture.host().claim(HostViolation::main_loop_required));
  CHECK(!fixture.host().claim(HostViolation::main_loop_required));
  CHECK_STATUS(call.created, Status::not_found);
  CHECK_STATUS(call.mapped, Status::not_found);
  CHECK_STATUS(call.unmapped, Status::not_found);
  CHECK_STATUS(call.released, Status::not_found); }

TEST(host_blob_table_owns, a_worker_asks_while_the_main_loop_creates_and_releases)
{ Fixture fixture;
  struct Call {
      HostBlobTable *table;
      std::uint32_t  owned;
      std::uint32_t  strangers;
  } call = {&fixture.table(), 0u, 0u};
  void *thread = nullptr;
  CHECK_STATUS(fixture.host().start_thread(
                   [](void *context_pointer) {
                       auto *const c = static_cast<Call *>(context_pointer);
                       for (int round = 0; round < 4000; round++) {
                           c->owned += c->table->owns(context, first) ? 1u : 0u;
                           c->strangers += c->table->owns(context + 1u, first) ? 1u : 0u;
                       }
                   },
                   &call, thread),
               Status::ok);
  for (int round = 0; round < 500; round++) {
      CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
      CHECK_STATUS(fixture.maker().release(first), Status::ok);
  }
  fixture.host().join_thread(thread);
  CHECK_EQ(call.strangers, 0u);
  CHECK_EQ(fixture.host().unclaimed_violations(), 0u); }

TEST(host_blob_table_invariants, overlapping_placements_are_detected)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first, context, upload(), 2u * page), Status::ok);
  std::uint32_t caching = 0u;
  CHECK_STATUS(fixture.table().map(first, 2u * page, caching), Status::ok);
  CHECK(fixture.table().invariants_hold());
  av::HostBlobTableProbe(fixture.table()).place(first + 1u, page, 3u * page);
  CHECK(fixture.host().claim(HostViolation::overlapping_placement));
  CHECK(!fixture.table().invariants_hold()); }

TEST(host_blob_table_invariants, placements_out_of_order_or_apart_from_their_blobs_are_detected)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  CHECK_STATUS(fixture.maker().create(first + 1u, context, upload(), page), Status::ok);
  std::uint32_t caching = 0u;
  CHECK_STATUS(fixture.table().map(first, 2u * page, caching), Status::ok);
  CHECK_STATUS(fixture.table().map(first + 1u, 4u * page, caching), Status::ok);
  CHECK(fixture.table().invariants_hold());
  av::HostBlobTableProbe(fixture.table()).misplace(1u, page);
  CHECK(!fixture.table().invariants_hold());
  av::HostBlobTableProbe(fixture.table()).misplace(1u, 5u * page);
  CHECK(!fixture.table().invariants_hold());
  av::HostBlobTableProbe(fixture.table()).misplace(1u, 4u * page);
  CHECK(fixture.table().invariants_hold());
  CHECK_STATUS(fixture.table().unmap(first + 1u), Status::ok);
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_invariants, a_blob_without_the_lock_is_detected)
{ MockHost host;
  host.set_hostmem_size(16u * page);
  RecordingContextPlane plane;
  HostBlobTable table(host);
  HostBlobMaker maker(host, table);
  CHECK(table.invariants_hold());
  av::HostBlobTableProbe(table).place(first, page, 0u);
  CHECK(!table.invariants_hold());
  CHECK_STATUS(maker.initialize(plane), Status::ok);
  CHECK(table.invariants_hold()); }

namespace {

struct OneEntry {
    explicit OneEntry(std::uint32_t length = 0x1000u)
    {
        const std::uint64_t address = 0x102000u;
        std::memcpy(bytes + 32u, &address, sizeof address);
        std::memcpy(bytes + 40u, &length, sizeof length);
    }
    std::uint8_t bytes[32u + 16u] = {};
};

class GuestFixture {
public:
    GuestFixture() : table_(host_), maker_(host_, table_), mock_(entries_.bytes, sizeof entries_.bytes)
    {
        host_.set_hostmem_size(16u * page);
        host_.add_guest_ram(0x100000u, 0x10000u);
        CHECK_STATUS(maker_.initialize(plane_), Status::ok);
    }

    MockHost              &host() { return host_; }
    RecordingContextPlane &plane() { return plane_; }
    HostBlobTable         &table() { return table_; }
    HostBlobMaker         &maker() { return maker_; }
    av::MockRequest       &request() { return mock_; }
    HostMemoryRequest      readback() const { return HostMemoryRequest(HostMemoryRequest::Kind::readback, 0u); }

private:
    MockHost              host_;
    RecordingContextPlane plane_;
    HostBlobTable         table_;
    HostBlobMaker         maker_;
    OneEntry              entries_;
    av::MockRequest       mock_;
};

}

TEST(host_blob_table_create_over_guest, refuses_what_create_refuses_before_it_makes_anything)
{ MockHost host;
  host.set_hostmem_size(16u * page);
  RecordingContextPlane plane;
  HostBlobTable         table(host);
  HostBlobMaker         maker(host, table);
  const HostMemoryRequest readback(HostMemoryRequest::Kind::readback, 0u);
  CHECK_STATUS(table.create_over_guest(first, context, readback, page), Status::invalid_state);
  CHECK_STATUS(maker.initialize(plane), Status::ok);
  CHECK_STATUS(table.create_over_guest(first - 1u, context, readback, page), Status::not_found);
  CHECK_STATUS(table.create_over_guest(first, context, HostMemoryRequest(), page), Status::invalid_parameter);
  CHECK_STATUS(table.create_over_guest(first, context, readback, 0u), Status::invalid_parameter);
  CHECK_STATUS(table.create_over_guest(first, context, readback, page + 1u), Status::invalid_parameter);
  CHECK_EQ(table.live(), 0u);
  CHECK_STATUS(table.create_over_guest(first, context, readback, page), Status::ok);
  CHECK_STATUS(table.create_over_guest(first, context, readback, page), Status::conflict);
  CHECK_EQ(table.live(), 1u);
  CHECK(table.invariants_hold()); }

TEST(host_blob_table_create_over_guest, a_host_that_cannot_make_the_table_or_the_blob_leaves_nothing)
{ for (std::uint32_t nth = 1u; nth <= 4u; nth++) {
      MockHost host;
      host.set_hostmem_size(16u * page);
      RecordingContextPlane plane;
      HostBlobTable         table(host);
      HostBlobMaker         maker(host, table);
      CHECK_STATUS(maker.initialize(plane), Status::ok);
      host.fail_allocation_at(nth);
      const Status made = table.create_over_guest(first, context, HostMemoryRequest(HostMemoryRequest::Kind::readback, 0u), page);
      if (made == Status::ok) {
          CHECK(table.contains(first));
          continue;
      }
      CHECK_STATUS(made, Status::no_memory);
      CHECK_EQ(table.live(), 0u);
      CHECK(!table.contains(first));
      CHECK(table.invariants_hold());
  } }

TEST(host_blob_table_adopt, a_blob_that_is_not_over_guest_pages_cannot_be_laid)
{ GuestFixture fixture;
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  CHECK_STATUS(fixture.maker().adopt(first, fixture.request(), 32u, 1u), Status::invalid_state);
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_adopt, a_first_entry_that_cannot_be_read_begins_nothing)
{ GuestFixture fixture;
  CHECK_STATUS(fixture.table().create_over_guest(first, context, fixture.readback(), page), Status::ok);
  CHECK_STATUS(fixture.maker().adopt(first, fixture.request(), 40u, 1u), Status::invalid_parameter);
  CHECK_EQ(fixture.plane().memory_allocations(), 0u);
  CHECK_STATUS(fixture.maker().adopt(first, fixture.request(), 32u, 1u), Status::ok);
  CHECK_EQ(fixture.plane().memory_allocations(), 1u);
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_adopt, memory_the_library_cannot_give_whole_and_write_back_is_given_back_and_refused)
{ { GuestFixture refused;
    refused.plane().refuse_memory_at(1u);
    CHECK_STATUS(refused.table().create_over_guest(first, context, refused.readback(), page), Status::ok);
    CHECK_STATUS(refused.maker().adopt(first, refused.request(), 32u, 1u), Status::no_memory);
    CHECK_EQ(refused.plane().freed_count(), 0u); }
  { GuestFixture without;
    without.plane().answer_without_descriptor();
    CHECK_STATUS(without.table().create_over_guest(first, context, without.readback(), page), Status::ok);
    CHECK_STATUS(without.maker().adopt(first, without.request(), 32u, 1u), Status::no_memory);
    CHECK_EQ(without.plane().freed_count(), 1u); }
  { GuestFixture shorter;
    shorter.plane().answer_short();
    CHECK_STATUS(shorter.table().create_over_guest(first, context, shorter.readback(), 2u * page), Status::ok);
    CHECK_STATUS(shorter.maker().adopt(first, shorter.request(), 32u, 1u), Status::no_memory);
    CHECK_EQ(shorter.plane().freed_count(), 1u); }
  { GuestFixture lending;
    CHECK_STATUS(lending.table().create_over_guest(first, context, lending.readback(), page), Status::ok);
    lending.host().fail_allocation_at(2u);
    CHECK_STATUS(lending.maker().adopt(first, lending.request(), 32u, 1u), Status::no_memory);
    CHECK_EQ(lending.plane().freed_count(), 1u);
    CHECK_EQ(lending.host().overlaid_bytes(), 0u);
    CHECK(lending.table().invariants_hold()); } }

namespace {

struct JoinRig {
    JoinRig()
        : first_table(host), second_table(host), first_maker(host, first_table), second_maker(host, second_table),
          lendings(host), mock(entries.bytes, sizeof entries.bytes)
    {
        host.add_guest_ram(0x100000u, 0x10000u);
        host.set_hostmem_size(16u * page);
        first_table.share_lendings(lendings);
        second_table.share_lendings(lendings);
        CHECK_STATUS(first_maker.initialize(first_plane), Status::ok);
        CHECK_STATUS(second_maker.initialize(second_plane), Status::ok);
        const HostMemoryRequest readback(HostMemoryRequest::Kind::readback, 0u);
        CHECK_STATUS(first_table.create_over_guest(first, context, readback, page), Status::ok);
        CHECK_STATUS(first_maker.adopt(first, mock, 32u, 1u), Status::ok);
        CHECK_STATUS(second_table.create_over_guest(first, context + 1u, readback, page), Status::ok);
    }

    MockHost              host;
    RecordingContextPlane first_plane;
    RecordingContextPlane second_plane;
    HostBlobTable         first_table;
    HostBlobTable         second_table;
    HostBlobMaker         first_maker;
    HostBlobMaker         second_maker;
    av::GuestRamLendings  lendings;
    OneEntry              entries;
    av::MockRequest       mock;
};

}

TEST(host_blob_table_adopt, an_alias_of_the_wrong_size_or_caching_is_given_up_and_refused)
{ JoinRig rig;
  AvHostMemory small = {-1, AV_MEMORY_WRITE_BACK, page / 2u};
  rig.second_plane.alias_as(small);
  CHECK_STATUS(rig.second_maker.adopt(first, rig.mock, 32u, 1u), Status::not_supported);
  CHECK_EQ(rig.lendings.live(), 1u);
  AvHostMemory combined = {-1, AV_MEMORY_WRITE_COMBINED, page};
  rig.second_plane.alias_as(combined);
  CHECK_STATUS(rig.second_maker.adopt(first, rig.mock, 32u, 1u), Status::not_supported);
  CHECK_EQ(rig.second_plane.aliases(), 2u);
  CHECK_EQ(rig.lendings.live(), 1u);
  CHECK_STATUS(rig.first_maker.release(first), Status::ok);
  CHECK_STATUS(rig.second_maker.release(first), Status::ok);
  CHECK_EQ(rig.lendings.live(), 0u); }

TEST(host_blob_table_adopt, a_joiner_laying_other_pages_than_the_lender_s_is_refused_and_stays_unlaid)
{ JoinRig rig;
  AvHostMemory lender_memory = {-1, AV_MEMORY_WRITE_BACK, page};
  rig.second_plane.alias_as(lender_memory);
  const OneEntry     other(0x800u);
  av::MockRequest    mock(other.bytes, sizeof other.bytes);
  CHECK_STATUS(rig.second_maker.adopt(first, mock, 32u, 1u), Status::invalid_parameter);
  CHECK_STATUS(rig.first_maker.release(first), Status::ok);
  CHECK_STATUS(rig.second_maker.release(first), Status::ok);
  CHECK_EQ(rig.lendings.live(), 0u); }

TEST(host_blob_table_release, a_blob_with_no_placement_on_record_or_a_foreign_one_leaves_the_records_alone)
{ { Fixture fixture;
    CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
    std::uint32_t caching = 0u;
    CHECK_STATUS(fixture.table().map(first, 2u * page, caching), Status::ok);
    av::HostBlobTableProbe(fixture.table()).forget_placement(0u);
    CHECK_STATUS(fixture.maker().release(first), Status::ok);
    CHECK_EQ(fixture.table().live(), 0u);
    CHECK(fixture.table().invariants_hold()); }
  { Fixture fixture;
    CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
    std::uint32_t caching = 0u;
    CHECK_STATUS(fixture.table().map(first, 2u * page, caching), Status::ok);
    av::HostBlobTableProbe(fixture.table()).misplace(0u, 5u * page);
    CHECK_STATUS(fixture.table().unmap(first), Status::ok);
    CHECK_EQ(fixture.table().live(), 1u);
    CHECK(!fixture.table().invariants_hold());
    av::HostBlobTableProbe(fixture.table()).forget_placement(0u);
    CHECK(fixture.table().invariants_hold()); } }

TEST(host_blob_table_release, a_drop_of_an_id_never_made_changes_nothing)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  av::HostBlobTableProbe(fixture.table()).drop(first + 9u);
  CHECK_EQ(fixture.table().live(), 1u);
  CHECK(fixture.table().contains(first));
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_invariants, a_broken_id_index_blob_pool_or_a_blob_no_id_names_is_detected)
{ Fixture ids;
  CHECK_STATUS(ids.maker().create(first, context, upload(), page), Status::ok);
  av::KeyedSlotsProbe::corrupt_count(av::HostBlobTableProbe(ids.table()).ids(), 4u);
  CHECK(!ids.table().invariants_hold());
  av::KeyedSlotsProbe::corrupt_count(av::HostBlobTableProbe(ids.table()).ids(), 1u);
  CHECK(ids.table().invariants_hold());
  Fixture pool;
  CHECK_STATUS(pool.maker().create(first, context, upload(), page), Status::ok);
  av::ObjectPoolProbe::corrupt_live_count(av::HostBlobTableProbe(pool.table()).blobs());
  CHECK(!pool.table().invariants_hold());
  Fixture orphan;
  CHECK_STATUS(orphan.maker().create(first, context, upload(), page), Status::ok);
  av::HostBlobTableProbe(orphan.table()).orphan_blob();
  CHECK(!orphan.table().invariants_hold()); }

TEST(host_blob_table_invariants, a_mapped_blob_needs_its_own_placement_and_every_placement_a_mapped_blob)
{ Fixture missing;
  CHECK_STATUS(missing.maker().create(first, context, upload(), page), Status::ok);
  std::uint32_t caching = 0u;
  CHECK_STATUS(missing.table().map(first, 2u * page, caching), Status::ok);
  av::HostBlobTableProbe(missing.table()).forget_placement(0u);
  CHECK(!missing.table().invariants_hold());
  Fixture first_lost;
  CHECK_STATUS(first_lost.maker().create(first, context, upload(), page), Status::ok);
  CHECK_STATUS(first_lost.maker().create(first + 1u, context, upload(), page), Status::ok);
  CHECK_STATUS(first_lost.table().map(first, 2u * page, caching), Status::ok);
  CHECK_STATUS(first_lost.table().map(first + 1u, 4u * page, caching), Status::ok);
  av::HostBlobTableProbe(first_lost.table()).forget_placement(0u);
  CHECK(!first_lost.table().invariants_hold());
  Fixture resized;
  CHECK_STATUS(resized.maker().create(first, context, upload(), page), Status::ok);
  CHECK_STATUS(resized.table().map(first, 2u * page, caching), Status::ok);
  av::HostBlobTableProbe(resized.table()).resize_placement(0u, 2u * page);
  CHECK(!resized.table().invariants_hold());
  Fixture extra;
  CHECK_STATUS(extra.maker().create(first, context, upload(), page), Status::ok);
  CHECK_STATUS(extra.table().map(first, 2u * page, caching), Status::ok);
  av::HostBlobTableProbe(extra.table()).add_placement(8u * page, page);
  CHECK(!extra.table().invariants_hold());
  av::HostBlobTableProbe(extra.table()).forget_placement(1u);
  CHECK(extra.table().invariants_hold()); }

TEST(host_blob_table_release, a_blob_released_while_its_memory_is_being_made_goes_once_the_memory_comes)
{ Fixture fixture;
  av::MockRequest     mock(empty_request, sizeof empty_request);
  av::ControlRequest  control(fixture.host(), &mock);
  std::uint32_t       ticket = av::HeldRequests::no_ticket;
  CHECK_STATUS(fixture.maker().held().hold(control, status_answer(), ticket), Status::ok);
  CHECK_STATUS(fixture.table().create(first, context, upload(), page, 0u, ticket), Status::ok);
  CHECK_STATUS(fixture.table().release(first), Status::ok);
  CHECK(fixture.table().contains(first));
  CHECK_EQ(fixture.plane().freed_count(), 0u);
  CHECK(fixture.maker().settle());
  CHECK(!fixture.table().contains(first));
  CHECK_EQ(fixture.table().live(), 0u);
  CHECK_EQ(fixture.plane().freed_count(), 1u);
  CHECK_EQ(fixture.plane().freed(0u), first);
  CHECK(mock.answered());
  CHECK_EQ(mock.response_type(), static_cast<std::uint32_t>(Status::ok));
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_errand_finished, a_stale_errand_answers_its_ticket_out_of_memory_and_leaves_the_live_blob_alone)
{ Fixture fixture;
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  av::MockRequest    mock(empty_request, sizeof empty_request);
  av::ControlRequest control(fixture.host(), &mock);
  std::uint32_t      ticket = av::HeldRequests::no_ticket;
  CHECK_STATUS(fixture.maker().held().hold(control, status_answer(), ticket), Status::ok);
  av::HostBlobErrand stale(fixture.table(), fixture.plane(), av::HostBlobErrand::Kind::create, first, 0xFFFFu);
  stale.ask(context, upload(), page, 0u, ticket);
  fixture.table().errand_finished(stale, false);
  CHECK(mock.answered());
  CHECK_EQ(mock.response_type(), static_cast<std::uint32_t>(Status::no_memory));
  CHECK(fixture.table().contains(first));
  CHECK(fixture.table().owns(context, first));
  CHECK_EQ(fixture.plane().freed_count(), 0u);
  CHECK(fixture.table().invariants_hold());
  CHECK_EQ(fixture.host().unclaimed_violations(), 0u); }

TEST(host_blob_table_waits_for_backing, only_a_blob_over_guest_pages_not_yet_backed_waits)
{ Fixture fixture;
  fixture.host().add_guest_ram(0x100000u, 0x10000u);
  const HostMemoryRequest readback(HostMemoryRequest::Kind::readback, 0u);
  CHECK(!fixture.table().waits_for_backing(first));
  CHECK_STATUS(fixture.maker().create(first, context, upload(), page), Status::ok);
  CHECK(!fixture.table().waits_for_backing(first));
  CHECK_STATUS(fixture.table().create_over_guest(first + 1u, context, readback, page), Status::ok);
  CHECK(fixture.table().waits_for_backing(first + 1u));
  std::uint8_t        entries[32u + 16u] = {};
  const std::uint64_t address = 0x102000u;
  const std::uint32_t length = 0x1000u;
  std::memcpy(entries + 32u, &address, sizeof address);
  std::memcpy(entries + 40u, &length, sizeof length);
  av::MockRequest mock(entries, sizeof entries);
  CHECK_STATUS(fixture.maker().adopt(first + 1u, mock, 32u, 1u), Status::ok);
  CHECK(!fixture.table().waits_for_backing(first + 1u));
  CHECK_STATUS(fixture.maker().release(first + 1u), Status::ok);
  CHECK(!fixture.table().waits_for_backing(first + 1u)); }

TEST(host_blob_table_begin_adopting, the_service_thread_maps_the_pages_and_the_request_is_answered_after_it)
{ GuestFixture fixture;
  CHECK_STATUS(fixture.table().create_over_guest(first, context, fixture.readback(), 2u * page), Status::ok);
  CHECK(!fixture.table().lends_pages(first));
  CHECK_STATUS(fixture.maker().adopt(first, fixture.request(), 32u, 1u), Status::ok);
  CHECK(fixture.table().lends_pages(first));
  CHECK_EQ(fixture.host().overlaid_bytes(), page);
  av::MockRequest     more_bytes(fixture.request().bytes(), fixture.request().size());
  av::ControlRequest  again(fixture.host(), &more_bytes);
  CHECK_STATUS(fixture.table().adopt(first, again, 32u, 1u), Status::invalid_state);
  CHECK_STATUS(fixture.maker().adopt(first, fixture.request(), 32u, 1u), Status::conflict);
  OneEntry            next;
  const std::uint64_t address = 0x105000u;
  std::memcpy(next.bytes + 32u, &address, sizeof address);
  av::MockRequest    mock(next.bytes, sizeof next.bytes);
  av::ControlRequest control(fixture.host(), &mock);
  std::uint32_t      ticket = av::HeldRequests::no_ticket;
  CHECK_STATUS(fixture.maker().held().hold(control, status_answer(), ticket), Status::ok);
  CHECK_STATUS(fixture.table().begin_adopting(first, control, 32u, 1u, ticket), Status::ok);
  CHECK(!mock.answered());
  CHECK(!fixture.table().lends_pages(first));
  CHECK_STATUS(fixture.table().begin_adopting(first, control, 32u, 1u, ticket), Status::invalid_state);
  CHECK_STATUS(fixture.maker().answered(mock), Status::ok);
  CHECK_EQ(fixture.host().overlaid_bytes(), 2u * page);
  CHECK(fixture.table().invariants_hold());
  CHECK_STATUS(fixture.maker().release(first), Status::ok);
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
  CHECK_EQ(fixture.plane().freed_count(), 1u); }

TEST(host_blob_table_begin_adopting, a_mapping_the_host_refuses_is_answered_and_the_blob_can_still_go)
{ GuestFixture fixture;
  CHECK_STATUS(fixture.table().create_over_guest(first, context, fixture.readback(), page), Status::ok);
  fixture.host().fail_overlay_at(1u);
  CHECK_STATUS(fixture.maker().adopt(first, fixture.request(), 32u, 1u), Status::not_supported);
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
  CHECK_STATUS(fixture.maker().release(first), Status::ok);
  CHECK_EQ(fixture.host().live_guest_mappings(), 0u);
  CHECK_EQ(fixture.plane().freed_count(), 1u); }

TEST(host_blob_table_begin_adopting, a_device_without_its_service_thread_maps_the_pages_itself)
{ GuestFixture fixture;
  CHECK_STATUS(fixture.table().create_over_guest(first, context, fixture.readback(), page), Status::ok);
  CHECK_STATUS(fixture.maker().adopt(first, fixture.request(), 32u, 1u), Status::ok);
  fixture.maker().service().stop();
  av::MockRequest mock(empty_request, sizeof empty_request);
  CHECK_STATUS(fixture.maker().begin_release(first, mock), Status::ok);
  CHECK(mock.answered());
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
  CHECK(!fixture.table().contains(first)); }

TEST(host_blob_table_begin_adopting, a_blob_released_or_dropped_while_its_pages_are_mapped_gives_them_back)
{ const bool resets[] = {false, true};
  for (const bool reset : resets) {
      GuestFixture fixture;
      CHECK_STATUS(fixture.table().create_over_guest(first, context, fixture.readback(), 2u * page), Status::ok);
      CHECK_STATUS(fixture.maker().adopt(first, fixture.request(), 32u, 1u), Status::ok);
      OneEntry            next;
      const std::uint64_t address = 0x105000u;
      std::memcpy(next.bytes + 32u, &address, sizeof address);
      av::MockRequest    mock(next.bytes, sizeof next.bytes);
      av::ControlRequest control(fixture.host(), &mock);
      std::uint32_t      ticket = av::HeldRequests::no_ticket;
      CHECK_STATUS(fixture.maker().held().hold(control, status_answer(), ticket), Status::ok);
      CHECK_STATUS(fixture.table().begin_adopting(first, control, 32u, 1u, ticket), Status::ok);
      if (reset) {
          fixture.table().release_all();
          CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
          CHECK(!fixture.table().contains(first));
      } else {
          CHECK_STATUS(fixture.table().release(first), Status::ok);
          CHECK(fixture.table().contains(first));
      }
      CHECK(fixture.maker().settle());
      CHECK(mock.answered());
      CHECK(!fixture.table().contains(first));
      CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
      CHECK_EQ(fixture.host().live_guest_mappings(), 0u);
      CHECK_EQ(fixture.plane().freed_count(), 1u);
      CHECK(fixture.table().invariants_hold());
  } }

TEST(host_blob_table_begin_release, the_request_is_answered_once_the_guest_has_its_pages_back)
{ GuestFixture fixture;
  CHECK(!fixture.table().gives_back_pages(first));
  CHECK_STATUS(fixture.table().create_over_guest(first, context, fixture.readback(), page), Status::ok);
  CHECK(!fixture.table().gives_back_pages(first));
  CHECK_STATUS(fixture.table().begin_release(first, av::HeldRequests::no_ticket), Status::invalid_state);
  CHECK_STATUS(fixture.maker().adopt(first, fixture.request(), 32u, 1u), Status::ok);
  CHECK(fixture.table().gives_back_pages(first));
  av::MockRequest mock(empty_request, sizeof empty_request);
  CHECK_STATUS(fixture.maker().begin_release(first, mock), Status::ok);
  CHECK(!mock.answered());
  CHECK(!fixture.table().gives_back_pages(first));
  CHECK(fixture.table().contains(first));
  CHECK_STATUS(fixture.maker().answered(mock), Status::ok);
  CHECK(!fixture.table().contains(first));
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
  CHECK_EQ(fixture.plane().freed_count(), 1u);
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_begin_release, a_reset_during_it_gives_the_pages_back_before_it_returns)
{ GuestFixture fixture;
  CHECK_STATUS(fixture.table().create_over_guest(first, context, fixture.readback(), page), Status::ok);
  CHECK_STATUS(fixture.maker().adopt(first, fixture.request(), 32u, 1u), Status::ok);
  av::MockRequest mock(empty_request, sizeof empty_request);
  CHECK_STATUS(fixture.maker().begin_release(first, mock), Status::ok);
  fixture.table().release_all();
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
  CHECK_EQ(fixture.host().live_guest_mappings(), 0u);
  CHECK(fixture.maker().settle());
  CHECK_EQ(fixture.plane().freed_count(), 1u);
  CHECK_EQ(fixture.table().live(), 0u);
  CHECK(fixture.table().invariants_hold()); }

TEST(host_blob_table_begin_release, an_errand_that_cannot_be_made_leaves_the_blob_to_the_plain_release)
{ GuestFixture fixture;
  CHECK_STATUS(fixture.table().create_over_guest(first, context, fixture.readback(), page), Status::ok);
  CHECK_STATUS(fixture.maker().adopt(first, fixture.request(), 32u, 1u), Status::ok);
  av::MockRequest    mock(empty_request, sizeof empty_request);
  av::ControlRequest control(fixture.host(), &mock);
  std::uint32_t      ticket = av::HeldRequests::no_ticket;
  CHECK_STATUS(fixture.maker().held().hold(control, status_answer(), ticket), Status::ok);
  fixture.host().fail_allocation_at(1u);
  CHECK_STATUS(fixture.table().begin_release(first, ticket), Status::no_memory);
  CHECK(!mock.answered());
  CHECK(fixture.table().gives_back_pages(first));
  CHECK_STATUS(fixture.maker().release(first), Status::ok);
  fixture.maker().held().conclude(ticket, Status::ok);
  CHECK(mock.answered());
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u); }

TEST(host_blob_table_begin_release, another_device_lends_the_pages_while_they_are_being_given_back)
{ JoinRig         rig;
  av::MockRequest mock(empty_request, sizeof empty_request);
  CHECK_STATUS(rig.first_maker.begin_release(first, mock), Status::ok);
  CHECK_STATUS(rig.second_maker.adopt(first, rig.mock, 32u, 1u), Status::ok);
  CHECK_EQ(rig.second_plane.aliases(), 0u);
  CHECK_EQ(rig.second_plane.memory_allocations(), 1u);
  CHECK_STATUS(rig.first_maker.answered(mock), Status::ok);
  CHECK(!rig.first_table.contains(first));
  CHECK_EQ(rig.host.overlaid_bytes(), page);
  CHECK_EQ(rig.lendings.live(), 1u);
  CHECK_STATUS(rig.second_maker.release(first), Status::ok);
  CHECK_EQ(rig.host.overlaid_bytes(), 0u);
  CHECK_EQ(rig.lendings.live(), 0u); }
