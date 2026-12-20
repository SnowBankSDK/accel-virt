#include "harness/framework/test_registry.hpp"
#include "harness/icd/gl_context_rig.hpp"
#include "harness/icd/recording_thread_lock.hpp"
#include "icd/opengl/buffer_mapping.hpp"
#include "icd/opengl/buffer_shadows.hpp"
#include "icd/opengl/gl_context_table.hpp"
#include "icd/opengl/guest_gl_context.hpp"
#include "icd/opengl/mapped_buffers.hpp"
#include "icd/opengl/pinned_buffers.hpp"
#include "icd/opengl/store_replacement.hpp"
#include "proto/client/client_blob_arena.hpp"
#include "proto/client/client_transport.hpp"
#include "proto/generated/glmem/glmem_protocol_ids.h"

#include <cstdint>

using av::GlContextOptions;
using av::GlContextRig;
using av::RecordingThreadLock;
using av::Status;
using av::glicd::GlContextTable;
using av::glicd::GuestGlContext;
using av::glicd::MappedBuffers;
using av::glicd::StoreReplacement;

namespace {

constexpr std::uint32_t map_write = av::glicd::BufferMapping::map_write;
constexpr std::uint32_t invalid_operation = 0x0502u, out_of_memory = 0x0505u;

struct Group {
    GlContextRig        rig;
    RecordingThreadLock lock{rig.trace(), 'T'};
    RecordingThreadLock slice_lock{rig.trace(), 'L'};
    GlContextTable      table{rig.platform(), rig.connection(), lock, rig.send_lock(), slice_lock, rig.lines(),
                              rig.extensions(), rig.handles()};
    std::uint64_t       owner_handle = 0u;
    std::uint64_t       sharer_handle = 0u;
    GuestGlContext     *owner = nullptr;
    GuestGlContext     *sharer = nullptr;
    av::ClientTransport *transport = nullptr;

    Group()
    {
        CHECK_STATUS(table.create(1, GlContextOptions(), owner_handle), Status::ok);
        CHECK_STATUS(table.create(1, GlContextOptions(), sharer_handle), Status::ok);
        CHECK_STATUS(table.join(sharer_handle, owner_handle), Status::ok);
        rig.host().gl_make("renderer", "4.6");
        rig.host().gl_slices(0u);
        owner = table.resolve(owner_handle);
        sharer = table.resolve(sharer_handle);
        CHECK_STATUS(owner->make(), Status::ok);
        transport = owner->wire();
    }
    std::uint32_t commands()
    {
        owner->flush();
        return rig.kmt().commands();
    }
    std::uint32_t id(std::uint32_t index) { return rig.kmt().command_id(index); }
    bool          keeps(GuestGlContext &context, std::uint32_t buffer)
    {
        std::int64_t value = 0;
        return context.mappings().map_state(*transport, buffer, MappedBuffers::gl_buffer_storage_flags, value);
    }
};

}

TEST(store_replacement, a_store_nothing_here_or_in_the_group_depends_on_is_taken_without_asking_the_host)
{ Group group;
  std::uint64_t handle = 0u;
  CHECK_STATUS(group.table.create(1, GlContextOptions(), handle), Status::ok);
  GuestGlContext *const alone = group.table.resolve(handle);
  group.rig.host().gl_make("renderer", "4.6");
  group.rig.host().gl_slices(0u);
  CHECK_STATUS(alone->make(), Status::ok);
  alone->flush();
  const std::uint32_t mark = group.rig.kmt().commands();
  StoreReplacement    store(group.table, *alone, 5u, 16, false);
  store.open();
  CHECK(store.taken());
  alone->flush();
  CHECK_EQ(group.rig.kmt().commands(), mark);
  CHECK(alone->shadows().fresh(5u));
  std::uint64_t known = 0u;
  CHECK(alone->shadows().size_of(5u, known));
  CHECK_EQ(known, 16u);
  CHECK(group.table.invariants_hold()); }

TEST(store_replacement, a_store_storage_flags_depend_on_asks_the_host_and_changes_nothing_it_refuses)
{ Group group;
  group.owner->mappings().keep_flags(5u, map_write);
  std::uint32_t mark = group.commands();
  { StoreReplacement store(group.table, *group.owner, 5u, 16, false);
    store.open();
    group.rig.host().gl_errors_since_mark(invalid_operation);
    CHECK(!store.taken()); }
  CHECK_EQ(group.commands() - mark, 2u);
  CHECK_EQ(group.id(mark), av::glmemproto::kCmd_MarkGlErrors);
  CHECK_EQ(group.id(mark + 1u), av::glmemproto::kCmd_ErrorsSinceMark);
  CHECK(group.keeps(*group.owner, 5u));
  mark = group.commands();
  { StoreReplacement store(group.table, *group.owner, 5u, 16, false);
    store.open();
    group.rig.host().gl_errors_since_mark(0u);
    CHECK(store.taken()); }
  CHECK_EQ(group.commands() - mark, 2u);
  CHECK(!group.keeps(*group.owner, 5u));
  CHECK(group.owner->mappings().invariants_hold()); }

TEST(store_replacement, an_unanswered_verdict_takes_nothing_even_once_the_context_is_lost)
{ Group group;
  group.owner->mappings().keep_flags(5u, map_write);
  StoreReplacement store(group.table, *group.owner, 5u, 16, false);
  store.open();
  group.rig.kmt().withhold_answer_at(1u);
  CHECK(!store.taken());
  CHECK(group.owner->wire() == nullptr);
  CHECK(!store.taken());
  CHECK(group.keeps(*group.owner, 5u)); }

TEST(store_replacement, what_another_context_of_the_group_holds_is_judged_and_ended_there_only_once_taken)
{ Group group;
  group.sharer->mappings().keep_flags(5u, map_write);
  std::uint32_t mark = group.commands();
  { StoreReplacement store(group.table, *group.owner, 5u, 16, false);
    store.open();
    group.rig.host().gl_errors_since_mark(out_of_memory);
    CHECK(!store.taken()); }
  CHECK_EQ(group.commands() - mark, 2u);
  CHECK(group.keeps(*group.sharer, 5u));
  { StoreReplacement store(group.table, *group.owner, 5u, 16, false);
    store.open();
    group.rig.host().gl_errors_since_mark(0u);
    CHECK(store.taken()); }
  CHECK(!group.keeps(*group.sharer, 5u));
  CHECK(group.table.invariants_hold()); }

TEST(store_replacement, state_kept_for_the_call_needs_the_hosts_verdict_and_data_that_follows_it_does_not)
{ Group group;
  av::ClientTransport &wire = *group.owner->wire();
  const std::size_t    room = wire.room().inline_write() > wire.blobs().room() ? wire.room().inline_write()
                                                                               : wire.blobs().room();
  std::uint32_t        mark = group.commands();
  { StoreReplacement store(group.table, *group.owner, 5u, 16, true);
    store.open();
    CHECK(store.taken()); }
  { StoreReplacement store(group.table, *group.owner, 6u, static_cast<intptr_t>(room) + 1, true);
    store.open();
    CHECK(store.taken()); }
  CHECK_EQ(group.commands(), mark);
  { StoreReplacement store(group.table, *group.owner, 7u, 16, false);
    store.keeps();
    store.open();
    group.rig.host().gl_errors_since_mark(0x0501u);
    CHECK(!store.taken()); }
  CHECK_EQ(group.commands() - mark, 2u);
  mark = group.commands();
  { StoreReplacement store(group.table, *group.owner, 8u, 16, false);
    store.keeps();
    store.open();
    group.rig.host().gl_errors_since_mark(0u);
    CHECK(store.taken()); }
  CHECK_EQ(group.commands() - mark, 2u);
  CHECK(group.owner->mappings().invariants_hold()); }

TEST(store_replacement, a_store_the_host_already_answered_it_took_ends_the_old_one_without_asking)
{ Group group;
  group.owner->mappings().keep_flags(5u, map_write);
  group.sharer->mappings().keep_flags(5u, map_write);
  const std::uint32_t mark = group.commands();
  StoreReplacement    store(group.table, *group.owner, 5u, 16, false);
  store.took();
  CHECK_EQ(group.commands(), mark);
  CHECK(!group.keeps(*group.owner, 5u));
  CHECK(!group.keeps(*group.sharer, 5u));
  CHECK(group.table.invariants_hold()); }

TEST(store_replacement, flags_of_a_store_not_judged_wait_for_the_host_and_those_of_a_judged_one_hold_at_once)
{ Group group;
  std::uint32_t mark = group.commands();
  { StoreReplacement store(group.table, *group.owner, 5u, 16, false);
    store.open();
    CHECK(store.taken());
    store.keep_flags(5u, map_write); }
  CHECK_EQ(group.commands(), mark);
  CHECK(group.owner->mappings().holds(5u));
  { StoreReplacement store(group.table, *group.owner, 5u, 16, false);
    store.open();
    group.rig.host().gl_errors_since_mark(invalid_operation);
    CHECK(!store.taken()); }
  CHECK_EQ(group.commands() - mark, 2u);
  group.rig.host().gl_storage_state(MappedBuffers::immutable_storage, map_write);
  CHECK(group.keeps(*group.owner, 5u));
  CHECK_EQ(group.commands() - mark, 3u);
  CHECK_EQ(group.id(mark + 2u), av::glmemproto::kCmd_BufferStorageState);
  { StoreReplacement store(group.table, *group.owner, 6u, 16, false);
    store.keeps();
    store.open();
    group.rig.host().gl_errors_since_mark(0u);
    CHECK(store.taken());
    store.keep_flags(6u, map_write); }
  mark = group.commands();
  CHECK(group.keeps(*group.owner, 6u));
  CHECK_EQ(group.commands(), mark);
  CHECK(group.owner->mappings().invariants_hold()); }

TEST(store_replacement, a_data_store_leaves_mutable_storage_known_and_one_that_makes_immutable_storage_ends_it_everywhere)
{ Group group;
  group.owner->mappings().keep_mutable(5u);
  group.sharer->mappings().keep_mutable(5u);
  const std::uint32_t mark = group.commands();
  { StoreReplacement store(group.table, *group.owner, 5u, 16, false);
    store.refills();
    store.open();
    CHECK(store.taken()); }
  CHECK_EQ(group.commands(), mark);
  CHECK(group.keeps(*group.owner, 5u));
  CHECK(group.keeps(*group.sharer, 5u));
  { StoreReplacement store(group.table, *group.owner, 5u, 16, false);
    store.open();
    CHECK(store.taken()); }
  CHECK_EQ(group.commands(), mark);
  CHECK(!group.keeps(*group.owner, 5u));
  CHECK(!group.keeps(*group.sharer, 5u));
  CHECK(group.table.invariants_hold()); }

TEST(store_replacement, a_store_over_a_pin_is_judged_and_gives_the_pinned_pages_back_only_once_taken)
{ Group group;
  alignas(4096) static std::uint8_t pages[4096];
  group.owner->pinned().bind(5u);
  group.rig.host().blob_import(0u, 0x0000700000000300ull);
  av::HostAllocation *lent = nullptr;
  std::uint64_t       offset = 0u;
  CHECK_STATUS(group.owner->pinned().lend(pages, 64u, lent, offset), Status::ok);
  CHECK_STATUS(group.owner->pinned().pin(5u, *lent), Status::ok);
  std::uint32_t mark = group.commands();
  { StoreReplacement here(group.table, *group.owner, 5u, 16, false);
    here.open();
    group.rig.host().gl_errors_since_mark(out_of_memory);
    CHECK(!here.taken()); }
  CHECK_EQ(group.commands() - mark, 2u);
  CHECK_EQ(group.owner->pinned().held(), 1u);
  { StoreReplacement here(group.table, *group.owner, 5u, 16, false);
    here.open();
    group.rig.host().gl_errors_since_mark(0u);
    CHECK(here.taken()); }
  CHECK_EQ(group.owner->pinned().held(), 0u);
  CHECK(group.table.invariants_hold()); }
