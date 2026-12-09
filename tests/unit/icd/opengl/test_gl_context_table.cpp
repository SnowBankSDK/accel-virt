#include "core/trace/state_writer.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/client/client_transport.hpp"
#include "harness/icd/gl_context_rig.hpp"
#include "icd/opengl/buffer_mapping.hpp"
#include "icd/opengl/gl_context_table.hpp"
#include "icd/opengl/mapped_buffers.hpp"
#include "icd/opengl/pinned_buffers.hpp"
#include "icd/opengl/sliced_buffers.hpp"

#include <cstring>

using av::GlContextOptions;
using av::GlContextRig;
using av::RecordingThreadLock;
using av::Status;
using av::glicd::GlContextTable;
using av::glicd::GuestGlContext;

namespace av {

struct KeyedSlotsProbe {
    template <typename Key, typename Entry>
    static void corrupt_count(KeyedSlots<Key, Entry> &table, std::uint32_t count) { table.count_ = count; }

    template <typename Key, typename Entry>
    static void corrupt_free_count(KeyedSlots<Key, Entry> &table, std::uint32_t count) { table.free_count_ = count; }
};

}

namespace av::glicd {

struct SliceGroupsProbe {
    static void set_next(SliceGroups &groups, std::uint32_t next) { groups.next_ = next; }
};

struct GuestGlContextProbe {
    static void claim_made(GuestGlContext &context) { context.state_ = GuestGlContext::State::made; }
    static void unclaim(GuestGlContext &context) { context.state_ = GuestGlContext::State::created; }
};

struct GlContextTableProbe {
    static void last_handle(GlContextTable &table) { table.next_ = GlContextTable::last_handle; }
    static void zero_next(GlContextTable &table) { table.next_ = 0u; }
    static void restore_next(GlContextTable &table) { table.next_ = 1u; }
    static GuestGlContext *at(GlContextTable &table, std::uint32_t slot) { return *table.contexts_.at(slot); }
    static void plant(GlContextTable &table, std::uint64_t handle, GuestGlContext *context)
    {
        std::uint32_t slot = 0u;
        static_cast<void>(table.contexts_.insert(handle, context, slot));
    }
    static void pull(GlContextTable &table, std::uint64_t handle) { static_cast<void>(table.contexts_.erase(handle)); }
    static void plant_retired(GlContextTable &table, std::uint64_t handle, GuestGlContext *context)
    {
        std::uint32_t slot = 0u;
        static_cast<void>(table.retired_.insert(handle, context, slot));
        __atomic_store_n(&table.retired_count_, table.retired_.count(), __ATOMIC_RELEASE);
    }
    static void pull_retired(GlContextTable &table, std::uint64_t handle)
    {
        static_cast<void>(table.retired_.erase(handle));
    }
    static GuestGlContext *retired_at(GlContextTable &table, std::uint32_t slot) { return *table.retired_.at(slot); }
    static SliceGroups &groups(GlContextTable &table) { return table.groups_; }
    static void corrupt_contexts(GlContextTable &table, std::uint32_t count)
    {
        KeyedSlotsProbe::corrupt_count(table.contexts_, count);
    }
    static void corrupt_retired(GlContextTable &table, std::uint32_t count)
    {
        KeyedSlotsProbe::corrupt_count(table.retired_, count);
    }
    static void corrupt_contexts_free(GlContextTable &table, std::uint32_t count)
    {
        KeyedSlotsProbe::corrupt_free_count(table.contexts_, count);
    }
    static void corrupt_retired_free(GlContextTable &table, std::uint32_t count)
    {
        KeyedSlotsProbe::corrupt_free_count(table.retired_, count);
    }
    static void zero_group_counter(GlContextTable &table) { SliceGroupsProbe::set_next(table.groups_, 0u); }
    static std::uint32_t bindless_entries(const GlContextTable &table) { return table.bindless_.count(); }
};

}

namespace {

struct Table {
    GlContextRig        rig;
    RecordingThreadLock lock{rig.trace(), 'T'};
    RecordingThreadLock slice_lock{rig.trace(), 'L'};
    GlContextTable      table{rig.platform(), rig.connection(), lock, rig.send_lock(), slice_lock, rig.lines(),
                              rig.extensions(), rig.handles()};
};

}

TEST(gl_context_table, a_handle_names_its_context_until_it_is_destroyed)
{ Table fixture;
  GlContextTable &table = fixture.table;
  CHECK(table.invariants_hold());
  std::uint64_t first = 0u;
  std::uint64_t second = 0u;
  CHECK_STATUS(table.create(2, GlContextOptions(), first), Status::ok);
  CHECK_STATUS(table.create(3, GlContextOptions(), second), Status::ok);
  CHECK(table.invariants_hold());
  CHECK_EQ(first, 1u);
  CHECK_EQ(second, 2u);
  CHECK_EQ(table.live(), 2u);
  GuestGlContext *const context = table.resolve(second);
  CHECK(context != nullptr);
  CHECK_EQ(context->pixel_format(), 3);
  CHECK_STATUS(table.destroy(first), Status::ok);
  CHECK(table.invariants_hold());
  CHECK(table.resolve(first) == nullptr);
  CHECK_STATUS(table.destroy(first), Status::invalid_parameter);
  std::uint64_t third = 0u;
  CHECK_STATUS(table.create(4, GlContextOptions(), third), Status::ok);
  CHECK_EQ(third, 3u);
  CHECK(table.resolve(first) == nullptr);
  CHECK_EQ(table.resolve(third)->pixel_format(), 4);
  CHECK_EQ(table.live(), 2u); }

TEST(gl_context_table, forged_handles_resolve_to_nothing)
{ Table fixture;
  std::uint64_t handle = 0u;
  CHECK_STATUS(fixture.table.create(1, GlContextOptions(), handle), Status::ok);
  const std::uint64_t forged[] = {0u, 2u, 0x10000u, 0x10001u, 0x100000001ull, 0xFFFFFFFFu,
                                  0xFFFFFFFFFFFFFFFFull};
  for (const std::uint64_t each : forged) {
      CHECK(fixture.table.resolve(each) == nullptr);
      CHECK_STATUS(fixture.table.destroy(each), Status::invalid_parameter);
  }
  CHECK(fixture.table.resolve(handle) != nullptr);
  CHECK_EQ(fixture.table.live(), 1u); }

TEST(gl_context_table, holds_contexts_past_the_old_bound_and_refuses_one_with_no_memory)
{ Table fixture;
  constexpr std::uint32_t many = 600u;
  static std::uint64_t handles[many];
  for (std::uint32_t each = 0u; each < many; each++) {
      CHECK_STATUS(fixture.table.create(static_cast<std::int32_t>(each % 7u) + 1, GlContextOptions(), handles[each]),
                   Status::ok);
      CHECK_EQ(handles[each], each + 1u);
  }
  CHECK_EQ(fixture.table.live(), many);
  for (std::uint32_t each = 0u; each < many; each++)
      CHECK_EQ(fixture.table.resolve(handles[each])->pixel_format(), static_cast<std::int32_t>(each % 7u) + 1);
  CHECK(fixture.table.invariants_hold());
  for (std::uint32_t each = 0u; each < many; each += 2u) CHECK_STATUS(fixture.table.destroy(handles[each]), Status::ok);
  CHECK_EQ(fixture.table.live(), many / 2u);
  CHECK(fixture.table.resolve(handles[0]) == nullptr);
  CHECK(fixture.table.resolve(handles[1]) != nullptr);
  CHECK(fixture.table.invariants_hold());
  Table starved;
  std::uint64_t handle = 7u;
  starved.rig.platform().fail_allocation_at(1u);
  CHECK_STATUS(starved.table.create(1, GlContextOptions(), handle), Status::no_memory);
  CHECK_EQ(handle, 0u);
  CHECK_EQ(starved.table.live(), 0u);
  handle = 7u;
  starved.rig.platform().fail_allocation_at(3u);
  CHECK_STATUS(starved.table.create(1, GlContextOptions(), handle), Status::no_memory);
  CHECK_EQ(handle, 0u);
  CHECK_EQ(starved.table.live(), 0u);
  CHECK(starved.table.invariants_hold()); }

TEST(gl_context_table, a_handle_wraps_past_the_last_and_skips_one_in_use)
{ Table fixture;
  std::uint64_t first = 0u, last = 0u, wrapped = 0u;
  CHECK_STATUS(fixture.table.create(1, GlContextOptions(), first), Status::ok);
  CHECK_EQ(first, 1u);
  av::glicd::GlContextTableProbe::last_handle(fixture.table);
  CHECK_STATUS(fixture.table.create(1, GlContextOptions(), last), Status::ok);
  CHECK_EQ(last, 0xFFFFFFFFu);
  CHECK_STATUS(fixture.table.create(1, GlContextOptions(), wrapped), Status::ok);
  CHECK_EQ(wrapped, 2u);
  av::glicd::GlContextTableProbe::last_handle(fixture.table);
  std::uint64_t again = 0u;
  CHECK_STATUS(fixture.table.create(1, GlContextOptions(), again), Status::ok);
  CHECK_EQ(again, 3u);
  CHECK(fixture.table.invariants_hold()); }

TEST(gl_context_table, reports_each_live_context_under_its_handle)
{ Table fixture;
  std::uint64_t handle = 0u;
  CHECK_STATUS(fixture.table.create(1, GlContextOptions(), handle), Status::ok);
  char bytes[1024];
  av::StateWriter writer(bytes, sizeof bytes);
  fixture.table.report(writer);
  CHECK(std::strcmp(writer.dump(), "contexts/0 live=1 retired=0\n"
                                   "contexts/0/context/1 state=created owner=0 pixel_format=1 major=0 minor=0 "
                                   "profile=0 flags=0 share=0 share_target=0 error=0 device=0 lost=false "
                                   "fault_code=0 arena=false renderer= extensions=0\n"
                                   "contexts/0/context/1/windows/0 held=0 draws_window=false reads_window=false\n"
                                   "contexts/0/context/1/mappings/0 held=0 persistent_writers=0\n"
                                   "contexts/0/context/1/sliced_buffers/0 granted=false stopped=false group=1 "
                                   "owned=0 held=0\n"
                                   "contexts/0/context/1/shadows/0 trusted=true held=0 held_bytes=0 sizes=0") == 0); }

TEST(gl_context_table_invariants, fail_for_no_next_handle_or_a_broken_context)
{ Table zero;
  av::glicd::GlContextTableProbe::zero_next(zero.table);
  CHECK(!zero.table.invariants_hold());
  av::glicd::GlContextTableProbe::restore_next(zero.table);
  CHECK(zero.table.invariants_hold());
  Table broken;
  std::uint64_t handle = 0u;
  CHECK_STATUS(broken.table.create(1, GlContextOptions(), handle), Status::ok);
  GuestGlContext *const context = av::glicd::GlContextTableProbe::at(broken.table, 0u);
  av::glicd::GuestGlContextProbe::claim_made(*context);
  CHECK(!broken.table.invariants_hold());
  av::glicd::GuestGlContextProbe::unclaim(*context);
  CHECK(broken.table.invariants_hold());
  av::glicd::GlContextTableProbe::plant(broken.table, 99u, nullptr);
  CHECK(!broken.table.invariants_hold());
  av::glicd::GlContextTableProbe::pull(broken.table, 99u);
  av::glicd::GlContextTableProbe::plant(broken.table, 99u, context);
  CHECK(!broken.table.invariants_hold());
  av::glicd::GlContextTableProbe::pull(broken.table, 99u);
  CHECK(broken.table.invariants_hold()); }

namespace {

constexpr std::uint32_t sliced_storage = av::glicd::BufferMapping::map_persistent | av::glicd::BufferMapping::map_write;

struct Sharing {
    Table           fixture;
    std::uint64_t   owner = 0u;
    std::uint64_t   sharer = 0u;
    std::uint32_t   buffer = 5u;

    Sharing()
    {
        CHECK_STATUS(fixture.table.create(1, GlContextOptions(), owner), Status::ok);
        CHECK_STATUS(fixture.table.create(1, GlContextOptions(), sharer), Status::ok);
        CHECK_STATUS(fixture.table.join(sharer, owner), Status::ok);
        fixture.rig.host().gl_make("renderer", "4.6");
        fixture.rig.host().gl_slices(1u);
        CHECK_STATUS(fixture.table.resolve(owner)->make(), Status::ok);
        fixture.rig.host().blob_import(0u, 0x0000700000000100ull);
        fixture.rig.host().gl_slices(1u);
        GuestGlContext *const context = fixture.table.resolve(owner);
        CHECK_STATUS(context->slices().place(*context->wire(), buffer, 4096u, sliced_storage, nullptr), Status::ok);
    }

    void sharer_forgets_the_buffer()
    {
        fixture.table.resolve(sharer)->slices().forget(1, &buffer);
        CHECK_EQ(fixture.table.resolve(owner)->slices_owned(), 0u);
    }
};

}

TEST(gl_context_table, a_destroyed_context_still_owning_slices_a_sharer_may_read_is_retired_and_not_destroyed)
{ Sharing sharing;
  GlContextTable &table = sharing.fixture.table;
  CHECK_EQ(table.live(), 2u);
  CHECK_STATUS(table.destroy(sharing.owner), Status::ok);
  CHECK_EQ(table.live(), 1u);
  CHECK_EQ(table.retired(), 1u);
  CHECK(table.resolve(sharing.owner) == nullptr);
  CHECK(table.invariants_hold()); }

TEST(gl_context_table, reaping_destroys_a_retired_context_only_once_it_owes_its_sharers_nothing)
{ Sharing sharing;
  GlContextTable &table = sharing.fixture.table;
  CHECK_STATUS(table.destroy(sharing.owner), Status::ok);
  table.reap();
  CHECK_EQ(table.retired(), 1u);
  GuestGlContext *const sharer = table.resolve(sharing.sharer);
  sharer->slices().forget(1, &sharing.buffer);
  CHECK_EQ(table.retired(), 1u);
  table.reap();
  CHECK_EQ(table.retired(), 0u);
  CHECK_EQ(table.live(), 1u);
  table.reap();
  CHECK(table.invariants_hold()); }

TEST(gl_context_table, reaping_with_the_lock_already_held_does_the_same_without_taking_it)
{ Sharing sharing;
  GlContextTable &table = sharing.fixture.table;
  CHECK_STATUS(table.destroy(sharing.owner), Status::ok);
  sharing.fixture.table.resolve(sharing.sharer)->slices().forget(1, &sharing.buffer);
  sharing.fixture.lock.acquire();
  table.reap_held();
  sharing.fixture.lock.release();
  CHECK_EQ(table.retired(), 0u);
  CHECK(table.invariants_hold()); }

TEST(gl_context_table, destroying_the_last_sharer_reaps_the_retired_context_it_was_waiting_on)
{ Sharing sharing;
  GlContextTable &table = sharing.fixture.table;
  CHECK_STATUS(table.destroy(sharing.owner), Status::ok);
  CHECK_EQ(table.retired(), 1u);
  CHECK_STATUS(table.destroy(sharing.sharer), Status::ok);
  CHECK_EQ(table.retired(), 0u);
  CHECK_EQ(table.live(), 0u);
  CHECK(table.invariants_hold()); }

namespace {

struct Pair {
    std::uint64_t owner = 0u;
    std::uint64_t sharer = 0u;
    std::uint32_t buffer = 0u;

    Pair(Table &fixture, std::uint32_t buffer_name, std::uint64_t blob)
        : buffer(buffer_name)
    {
        CHECK_STATUS(fixture.table.create(1, GlContextOptions(), owner), Status::ok);
        CHECK_STATUS(fixture.table.create(1, GlContextOptions(), sharer), Status::ok);
        CHECK_STATUS(fixture.table.join(sharer, owner), Status::ok);
        fixture.rig.host().gl_make("renderer", "4.6");
        fixture.rig.host().gl_slices(1u);
        CHECK_STATUS(fixture.table.resolve(owner)->make(), Status::ok);
        fixture.rig.host().blob_import(0u, blob);
        fixture.rig.host().gl_slices(1u);
        GuestGlContext *const context = fixture.table.resolve(owner);
        CHECK_STATUS(context->slices().place(*context->wire(), buffer, 4096u, sliced_storage, nullptr), Status::ok);
    }

    void sharer_forgets(Table &fixture)
    {
        fixture.table.resolve(sharer)->slices().forget(1, &buffer);
    }
};

struct PlacingLock final : av::ThreadLock {
    void acquire() override
    {
        acquisitions++;
        if (acquisitions == placing_at && place != nullptr) place(context);
    }
    bool try_acquire() override { return true; }
    void release() override {}

    std::uint32_t acquisitions = 0u;
    std::uint32_t placing_at = 0u;
    void        (*place)(void *) = nullptr;
    void         *context = nullptr;
};

}

TEST(gl_context_table, a_new_handle_skips_the_one_a_retired_context_still_holds)
{ Sharing sharing;
  GlContextTable &table = sharing.fixture.table;
  CHECK_STATUS(table.destroy(sharing.owner), Status::ok);
  CHECK_EQ(table.retired(), 1u);
  av::glicd::GlContextTableProbe::restore_next(table);
  std::uint64_t made = 0u;
  CHECK_STATUS(table.create(1, GlContextOptions(), made), Status::ok);
  CHECK_EQ(made, 3u);
  CHECK(table.invariants_hold()); }

TEST(gl_context_table, a_join_with_a_handle_that_names_nothing_is_invalid)
{ Table fixture;
  std::uint64_t first = 0u, second = 0u;
  CHECK_STATUS(fixture.table.create(1, GlContextOptions(), first), Status::ok);
  CHECK_STATUS(fixture.table.create(1, GlContextOptions(), second), Status::ok);
  CHECK_STATUS(fixture.table.join(99u, first), Status::invalid_parameter);
  CHECK_STATUS(fixture.table.join(first, 99u), Status::invalid_parameter);
  CHECK_STATUS(fixture.table.join(first, second), Status::ok);
  CHECK(fixture.table.invariants_hold()); }

TEST(gl_context_table, a_context_that_already_placed_slices_cannot_join_another)
{ Table fixture;
  std::uint64_t first = 0u, second = 0u;
  CHECK_STATUS(fixture.table.create(1, GlContextOptions(), first), Status::ok);
  CHECK_STATUS(fixture.table.create(1, GlContextOptions(), second), Status::ok);
  av::glicd::SliceGroups::Row row = {};
  row.owner_ = &fixture.table.resolve(first)->slices();
  row.size_ = 4096u;
  row.slice_.bytes_ = 4096u;
  CHECK_STATUS(av::glicd::GlContextTableProbe::groups(fixture.table).insert(fixture.table.resolve(first)->slice_group(), 5u, row),
               Status::ok);
  CHECK_STATUS(fixture.table.join(first, second), Status::invalid_state);
  CHECK(!av::glicd::GlContextTableProbe::groups(fixture.table).same(fixture.table.resolve(first)->slice_group(),
                                                                    fixture.table.resolve(second)->slice_group()));
  av::glicd::GlContextTableProbe::groups(fixture.table).drop_owner(&fixture.table.resolve(first)->slices()); }

TEST(gl_context_table, a_join_that_loses_the_race_to_a_placement_in_its_group_is_refused)
{ GlContextRig rig;
  RecordingThreadLock lock{rig.trace(), 'T'};
  PlacingLock         slice_lock;
  GlContextTable      table{rig.platform(), rig.connection(), lock, rig.send_lock(), slice_lock, rig.lines(),
                            rig.extensions(), rig.handles()};
  std::uint64_t first = 0u, second = 0u;
  CHECK_STATUS(table.create(1, GlContextOptions(), first), Status::ok);
  CHECK_STATUS(table.create(1, GlContextOptions(), second), Status::ok);
  struct Race {
      GlContextTable *table;
      std::uint64_t   joiner;
  } race = {&table, first};
  slice_lock.context = &race;
  slice_lock.place = [](void *raw) {
      Race &race = *static_cast<Race *>(raw);
      GuestGlContext *const joiner = race.table->resolve(race.joiner);
      av::glicd::SliceGroups::Row row = {};
      row.owner_ = &joiner->slices();
      row.size_ = 4096u;
      row.slice_.bytes_ = 4096u;
      CHECK_STATUS(av::glicd::GlContextTableProbe::groups(*race.table).insert(joiner->slice_group(), 5u, row),
                   Status::ok);
  };
  slice_lock.placing_at = slice_lock.acquisitions + 3u;
  CHECK_STATUS(table.join(first, second), Status::invalid_state);
  slice_lock.place = nullptr;
  av::glicd::GlContextTableProbe::groups(table).drop_owner(&table.resolve(first)->slices()); }

TEST(gl_context_table, a_destroyed_owner_retires_only_while_a_context_outside_its_group_is_not_enough)
{ Table fixture;
  std::uint64_t unrelated = 0u;
  CHECK_STATUS(fixture.table.create(1, GlContextOptions(), unrelated), Status::ok);
  Pair pair(fixture, 5u, 0x0000700000000100ull);
  std::uint64_t second_sharer = 0u;
  CHECK_STATUS(fixture.table.create(1, GlContextOptions(), second_sharer), Status::ok);
  CHECK_STATUS(fixture.table.join(second_sharer, pair.owner), Status::ok);
  CHECK_STATUS(fixture.table.destroy(pair.owner), Status::ok);
  CHECK_EQ(fixture.table.retired(), 1u);
  CHECK_EQ(fixture.table.live(), 3u);
  CHECK(fixture.table.invariants_hold()); }

TEST(gl_context_table, an_owner_nobody_shares_with_any_more_is_destroyed_at_once)
{ Sharing sharing;
  GlContextTable &table = sharing.fixture.table;
  CHECK_STATUS(table.destroy(sharing.sharer), Status::ok);
  CHECK_STATUS(table.destroy(sharing.owner), Status::ok);
  CHECK_EQ(table.retired(), 0u);
  CHECK_EQ(table.live(), 0u);
  CHECK(table.invariants_hold()); }

TEST(gl_context_table, a_retired_context_whose_slices_are_pinned_waits_for_the_pin)
{ Sharing sharing;
  GlContextTable &table = sharing.fixture.table;
  CHECK_STATUS(table.destroy(sharing.owner), Status::ok);
  table.resolve(sharing.sharer)->slices().forget(1, &sharing.buffer);
  GuestGlContext *const retired = av::glicd::GlContextTableProbe::retired_at(table, 0u);
  retired->slices().pin();
  table.reap();
  CHECK_EQ(table.retired(), 1u);
  retired->slices().unpin();
  table.reap();
  CHECK_EQ(table.retired(), 0u);
  CHECK(table.invariants_hold()); }

TEST(gl_context_table, an_owner_that_cannot_be_kept_for_its_sharers_is_destroyed_with_no_memory)
{ Sharing sharing;
  GlContextTable &table = sharing.fixture.table;
  sharing.fixture.rig.platform().fail_allocation_at(1u);
  CHECK_STATUS(table.destroy(sharing.owner), Status::ok);
  CHECK_EQ(table.retired(), 0u);
  CHECK_EQ(table.live(), 1u);
  CHECK(table.invariants_hold()); }

TEST(gl_context_table, every_retired_context_that_owes_nothing_is_reaped_one_after_the_other)
{ Table fixture;
  Pair first(fixture, 5u, 0x0000700000000100ull);
  Pair second(fixture, 6u, 0x0000700000000200ull);
  GlContextTable &table = fixture.table;
  CHECK_STATUS(table.destroy(first.owner), Status::ok);
  CHECK_STATUS(table.destroy(second.owner), Status::ok);
  CHECK_EQ(table.retired(), 2u);
  first.sharer_forgets(fixture);
  second.sharer_forgets(fixture);
  table.reap();
  CHECK_EQ(table.retired(), 0u);
  CHECK_EQ(table.live(), 2u);
  CHECK(table.invariants_hold()); }

TEST(gl_context_table, a_retired_context_the_pool_does_not_know_is_dropped_and_logged)
{ Table fixture;
  Table other;
  std::uint64_t foreign = 0u;
  CHECK_STATUS(other.table.create(1, GlContextOptions(), foreign), Status::ok);
  av::glicd::GlContextTableProbe::plant_retired(fixture.table, 77u, other.table.resolve(foreign));
  fixture.table.reap();
  CHECK_EQ(fixture.table.retired(), 0u);
  CHECK_EQ(fixture.rig.log().holding("a retired OpenGL context could not be destroyed"), 1u);
  CHECK(other.table.invariants_hold()); }

TEST(gl_context_table_invariants, fail_for_contexts_broken_wherever_they_come_in_the_walk)
{ Table both;
  av::glicd::GlContextTableProbe::plant(both.table, 98u, nullptr);
  av::glicd::GlContextTableProbe::plant(both.table, 99u, nullptr);
  CHECK(!both.table.invariants_hold());
  av::glicd::GlContextTableProbe::pull(both.table, 98u);
  av::glicd::GlContextTableProbe::pull(both.table, 99u);
  Table kept;
  std::uint64_t handle = 0u;
  CHECK_STATUS(kept.table.create(1, GlContextOptions(), handle), Status::ok);
  av::glicd::GlContextTableProbe::plant_retired(kept.table, 50u, nullptr);
  CHECK(!kept.table.invariants_hold());
  av::glicd::GlContextTableProbe::pull_retired(kept.table, 50u);
  Table other;
  std::uint64_t foreign = 0u;
  CHECK_STATUS(other.table.create(1, GlContextOptions(), foreign), Status::ok);
  GuestGlContext *const stranger = other.table.resolve(foreign);
  av::glicd::GuestGlContextProbe::claim_made(*stranger);
  av::glicd::GlContextTableProbe::plant_retired(kept.table, 51u, stranger);
  CHECK(!kept.table.invariants_hold());
  av::glicd::GlContextTableProbe::pull_retired(kept.table, 51u);
  av::glicd::GuestGlContextProbe::unclaim(*stranger);
  av::glicd::GlContextTableProbe::plant_retired(kept.table, 52u, nullptr);
  av::glicd::GlContextTableProbe::plant_retired(kept.table, 53u, nullptr);
  CHECK(!kept.table.invariants_hold());
  av::glicd::GlContextTableProbe::pull_retired(kept.table, 52u);
  av::glicd::GlContextTableProbe::pull_retired(kept.table, 53u);
  CHECK(kept.table.invariants_hold()); }

TEST(gl_context_table_invariants, fail_for_tables_that_lost_their_shape)
{ Table contexts;
  av::glicd::GlContextTableProbe::corrupt_contexts(contexts.table, 99u);
  CHECK(!contexts.table.invariants_hold());
  av::glicd::GlContextTableProbe::corrupt_contexts(contexts.table, 0u);
  av::glicd::GlContextTableProbe::corrupt_contexts_free(contexts.table, 1u);
  CHECK(!contexts.table.invariants_hold());
  av::glicd::GlContextTableProbe::corrupt_contexts_free(contexts.table, 0u);
  Table freed;
  av::glicd::GlContextTableProbe::corrupt_retired_free(freed.table, 1u);
  CHECK(!freed.table.invariants_hold());
  av::glicd::GlContextTableProbe::corrupt_retired_free(freed.table, 0u);
  Table retired;
  av::glicd::GlContextTableProbe::corrupt_retired(retired.table, 99u);
  CHECK(!retired.table.invariants_hold());
  av::glicd::GlContextTableProbe::corrupt_retired(retired.table, 0u);
  Table groups;
  av::glicd::GlContextTableProbe::zero_group_counter(groups.table);
  CHECK(!groups.table.invariants_hold()); }

namespace {

using Kind = av::glicd::BindlessHandles::Kind;

std::uint32_t root_of(GlContextTable &table, std::uint64_t handle)
{
    return table.resolve(handle)->group_root();
}

}

TEST(gl_context_table, every_bindless_handle_access_holds_the_table_lock_and_releases_it)
{ Table fixture;
  GlContextTable &table = fixture.table;
  std::uint64_t first = 0u;
  CHECK_STATUS(table.create(1, GlContextOptions(), first), Status::ok);
  const std::uint32_t group = root_of(table, first);
  const std::uint64_t handles[] = {0x40u, 0x41u};
  const std::uint32_t textures[] = {7u};
  std::uint32_t taken = fixture.lock.acquisitions();
  CHECK_STATUS(table.remember_handle(group, handles[0], Kind::texture, 7u), Status::ok);
  CHECK_EQ(fixture.lock.acquisitions(), ++taken);
  CHECK(table.knows_handle(group, handles[0], Kind::texture));
  CHECK_EQ(fixture.lock.acquisitions(), ++taken);
  CHECK(!table.knows_handles(group, 2, handles));
  CHECK_EQ(fixture.lock.acquisitions(), ++taken);
  table.forget_handles(group, 1, textures);
  CHECK_EQ(fixture.lock.acquisitions(), ++taken);
  CHECK(!fixture.lock.held());
  CHECK(!table.knows_handle(group, handles[0], Kind::texture)); }

TEST(gl_context_table, a_handle_list_is_known_only_when_every_handle_of_either_kind_is)
{ Table fixture;
  GlContextTable &table = fixture.table;
  std::uint64_t first = 0u;
  CHECK_STATUS(table.create(1, GlContextOptions(), first), Status::ok);
  const std::uint32_t group = root_of(table, first);
  CHECK_STATUS(table.remember_handle(group, 0x40u, Kind::texture, 7u), Status::ok);
  CHECK_STATUS(table.remember_handle(group, 0x41u, Kind::image, 7u), Status::ok);
  const std::uint64_t both[] = {0x40u, 0x41u};
  const std::uint64_t stranger_last[] = {0x40u, 0x99u};
  CHECK(table.knows_handles(group, 2, both));
  CHECK(!table.knows_handles(group, 2, stranger_last));
  CHECK(!table.knows_handles(group + 1u, 1, both));
  CHECK(table.knows_handles(group, 0, nullptr)); }

TEST(gl_context_table, a_share_groups_bindless_handles_are_forgotten_with_its_last_context)
{ Table fixture;
  GlContextTable &table = fixture.table;
  std::uint64_t owner = 0u, sharer = 0u, stranger = 0u;
  CHECK_STATUS(table.create(1, GlContextOptions(), owner), Status::ok);
  CHECK_STATUS(table.create(1, GlContextOptions(), sharer), Status::ok);
  CHECK_STATUS(table.create(1, GlContextOptions(), stranger), Status::ok);
  CHECK_STATUS(table.join(sharer, owner), Status::ok);
  const std::uint32_t group = root_of(table, owner);
  const std::uint32_t other = root_of(table, stranger);
  CHECK_STATUS(table.remember_handle(group, 0x40u, Kind::texture, 7u), Status::ok);
  CHECK_STATUS(table.remember_handle(other, 0x50u, Kind::texture, 8u), Status::ok);
  CHECK_STATUS(table.destroy(owner), Status::ok);
  CHECK(table.knows_handle(group, 0x40u, Kind::texture));
  CHECK_EQ(av::glicd::GlContextTableProbe::bindless_entries(table), 2u);
  CHECK_STATUS(table.destroy(sharer), Status::ok);
  CHECK(!table.knows_handle(group, 0x40u, Kind::texture));
  CHECK(table.knows_handle(other, 0x50u, Kind::texture));
  CHECK_EQ(av::glicd::GlContextTableProbe::bindless_entries(table), 1u);
  CHECK_STATUS(table.destroy(stranger), Status::ok);
  CHECK_EQ(av::glicd::GlContextTableProbe::bindless_entries(table), 0u);
  CHECK(table.invariants_hold()); }

TEST(gl_context_table, a_context_whose_group_holds_bindless_handles_cannot_join_another_but_may_be_joined)
{ Table fixture;
  GlContextTable &table = fixture.table;
  std::uint64_t holder = 0u, other = 0u;
  CHECK_STATUS(table.create(1, GlContextOptions(), holder), Status::ok);
  CHECK_STATUS(table.create(1, GlContextOptions(), other), Status::ok);
  const std::uint32_t group = root_of(table, holder);
  CHECK_STATUS(table.remember_handle(group, 0x40u, Kind::texture, 7u), Status::ok);
  CHECK_STATUS(table.join(holder, other), Status::invalid_state);
  CHECK_EQ(root_of(table, holder), group);
  CHECK(table.knows_handle(root_of(table, holder), 0x40u, Kind::texture));
  CHECK_STATUS(table.join(other, holder), Status::ok);
  CHECK_EQ(root_of(table, other), group);
  CHECK(table.knows_handle(root_of(table, other), 0x40u, Kind::texture));
  CHECK(table.invariants_hold()); }

TEST(gl_context_table, a_store_replaced_or_deleted_reaches_what_the_other_contexts_of_its_group_hold_of_the_buffer)
{ Table fixture;
  GlContextTable &table = fixture.table;
  std::uint64_t first = 0u, second = 0u, third = 0u, outside = 0u;
  CHECK_STATUS(table.create(1, GlContextOptions(), first), Status::ok);
  CHECK_STATUS(table.create(1, GlContextOptions(), second), Status::ok);
  CHECK_STATUS(table.create(1, GlContextOptions(), third), Status::ok);
  CHECK_STATUS(table.create(1, GlContextOptions(), outside), Status::ok);
  constexpr std::uint32_t write = av::glicd::BufferMapping::map_write;
  constexpr std::uint32_t storage_flags = av::glicd::MappedBuffers::gl_buffer_storage_flags;
  GuestGlContext *const contexts[] = {table.resolve(first), table.resolve(second), table.resolve(third),
                                      table.resolve(outside)};
  fixture.rig.host().gl_make("renderer", "4.6");
  fixture.rig.host().gl_slices(0u);
  CHECK_STATUS(contexts[0]->make(), Status::ok);
  av::ClientTransport &wire = *contexts[0]->wire();
  for (GuestGlContext *const context : contexts) context->mappings().keep_flags(5u, write);
  const std::uint32_t names[] = {5u, 6u};
  fixture.rig.trace().clear();
  CHECK(!table.held_elsewhere(*contexts[0], 5u));
  table.end_elsewhere(*contexts[0], 2, names);
  CHECK_EQ(std::strcmp(fixture.rig.trace().text(), ""), 0);
  CHECK_STATUS(table.join(second, first), Status::ok);
  CHECK_STATUS(table.join(third, second), Status::ok);
  fixture.rig.trace().clear();
  CHECK(!table.held_elsewhere(*contexts[0], 0u));
  CHECK(!table.held_elsewhere(*contexts[0], 6u));
  table.end_elsewhere(*contexts[0], 0, names);
  table.end_elsewhere(*contexts[0], 2, nullptr);
  CHECK_EQ(fixture.rig.trace().text()[0], 'T');
  CHECK(table.held_elsewhere(*contexts[0], 5u));
  CHECK(table.held_elsewhere(*contexts[2], 5u));
  fixture.rig.trace().clear();
  table.end_elsewhere(*contexts[0], 2, names);
  const char *const walked = fixture.rig.trace().text();
  const std::size_t length = std::strlen(walked);
  CHECK(length > 2u);
  if (length > 2u) {
      CHECK_EQ(walked[0], 'T');
      CHECK_EQ(walked[length - 1u], 't');
      CHECK(std::strchr(walked + 1, 'T') == nullptr);
  }
  CHECK(!fixture.lock.held());
  CHECK(!fixture.slice_lock.held());
  std::int64_t value = 0;
  CHECK(contexts[0]->mappings().map_state(wire, 5u, storage_flags, value));
  CHECK(!contexts[1]->mappings().map_state(wire, 5u, storage_flags, value));
  CHECK(!contexts[2]->mappings().map_state(wire, 5u, storage_flags, value));
  CHECK(contexts[3]->mappings().map_state(wire, 5u, storage_flags, value));
  CHECK(!table.held_elsewhere(*contexts[0], 5u));
  CHECK(table.held_elsewhere(*contexts[1], 5u));
  CHECK(table.invariants_hold()); }

TEST(gl_context_table, a_store_that_cannot_be_ended_in_a_sharer_for_want_of_memory_is_logged)
{ Table fixture;
  GlContextTable &table = fixture.table;
  std::uint64_t first = 0u, second = 0u;
  CHECK_STATUS(table.create(1, GlContextOptions(), first), Status::ok);
  CHECK_STATUS(table.create(1, GlContextOptions(), second), Status::ok);
  CHECK_STATUS(table.join(second, first), Status::ok);
  fixture.rig.host().gl_make("renderer", "4.6");
  fixture.rig.host().gl_slices(0u);
  CHECK_STATUS(table.resolve(first)->make(), Status::ok);
  av::ClientTransport &wire = *table.resolve(first)->wire();
  table.resolve(second)->mappings().keep_flags(5u, av::glicd::BufferMapping::map_write);
  const std::uint32_t five = 5u;
  fixture.rig.platform().fail_allocation_at(1u);
  table.end_elsewhere(*table.resolve(first), 1, &five);
  fixture.rig.platform().fail_allocation_at(0u);
  CHECK_EQ(fixture.rig.log().holding("stays mapped in a context sharing it"), 1u);
  CHECK(table.held_elsewhere(*table.resolve(first), 5u));
  table.end_elsewhere(*table.resolve(first), 1, &five);
  std::int64_t value = 0;
  CHECK(!table.resolve(second)->mappings().map_state(wire, 5u, av::glicd::MappedBuffers::gl_buffer_storage_flags, value));
  CHECK_EQ(fixture.rig.log().holding("stays mapped in a context sharing it"), 1u);
  CHECK(table.invariants_hold()); }

namespace {

alignas(4096) std::uint8_t pinned_pages[4096];

struct PinSharing {
    Table         fixture;
    std::uint64_t owner = 0u;
    std::uint64_t sharer = 0u;
    std::uint32_t buffer = 6u;

    PinSharing()
    {
        CHECK_STATUS(fixture.table.create(1, GlContextOptions(), owner), Status::ok);
        CHECK_STATUS(fixture.table.create(1, GlContextOptions(), sharer), Status::ok);
        CHECK_STATUS(fixture.table.join(sharer, owner), Status::ok);
        fixture.rig.host().gl_make("renderer", "4.6");
        fixture.rig.host().gl_slices(1u);
        GuestGlContext *const context = fixture.table.resolve(owner);
        CHECK_STATUS(context->make(), Status::ok);
        context->pinned().bind(buffer);
        fixture.rig.host().blob_import(0u, 0x0000700000000200ull);
        av::HostAllocation *lent = nullptr;
        std::uint64_t       offset = 0u;
        CHECK_STATUS(context->pinned().lend(pinned_pages, 64u, lent, offset), Status::ok);
        CHECK_STATUS(context->pinned().pin(buffer, *lent), Status::ok);
    }
};

}

TEST(gl_context_table, a_destroyed_context_whose_pages_a_pinned_buffer_of_its_group_holds_is_retired_until_a_sharer_deletes_it)
{ PinSharing sharing;
  GlContextTable &table = sharing.fixture.table;
  CHECK_EQ(table.resolve(sharing.owner)->pins_held(), 1u);
  CHECK_STATUS(table.destroy(sharing.owner), Status::ok);
  CHECK_EQ(table.retired(), 1u);
  CHECK_EQ(table.live(), 1u);
  table.reap();
  CHECK_EQ(table.retired(), 1u);
  table.resolve(sharing.sharer)->pinned().forget(1, &sharing.buffer);
  table.reap();
  CHECK_EQ(table.retired(), 0u);
  CHECK(table.invariants_hold()); }

TEST(gl_context_table, a_context_whose_pinned_buffers_no_other_context_can_use_is_destroyed_at_once)
{ PinSharing sharing;
  GlContextTable &table = sharing.fixture.table;
  CHECK_STATUS(table.destroy(sharing.sharer), Status::ok);
  CHECK_STATUS(table.destroy(sharing.owner), Status::ok);
  CHECK_EQ(table.retired(), 0u);
  CHECK_EQ(table.live(), 0u);
  CHECK(table.invariants_hold()); }
