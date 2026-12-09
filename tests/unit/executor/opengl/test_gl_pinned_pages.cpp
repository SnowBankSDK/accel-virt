#include "executor/eventfd_wake.hpp"
#include "executor/opengl/gl_batch_progress.hpp"
#include "executor/opengl/gl_pinned_pages.hpp"
#include "executor/shim/gl_native_fences.hpp"
#include "executor/source_memory.hpp"
#include "harness/executor/lent_pages.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"

#include <cstdint>

using av::GlBatchProgress;
using av::GlPinnedPages;

namespace {

constexpr GLenum        already_signalled = 0x911Au;
constexpr GLenum        timeout_expired = 0x911Bu;

std::uintptr_t next_sync = 0x1000u;
std::uint32_t  signalled_through = 0u;

GLsync make_sync(GLenum, GLbitfield)
{
    next_sync += 0x10u;
    return reinterpret_cast<GLsync>(next_sync);
}

GLenum wait_sync(GLsync sync, GLbitfield, GLuint64)
{
    return reinterpret_cast<std::uintptr_t>(sync) <= 0x1000u + 0x10u * signalled_through ? already_signalled
                                                                                       : timeout_expired;
}

void delete_sync(GLsync) {}

GLenum no_error() { return 0u; }

struct Rig {
    av::glproto::RealGl gl;
    av::GlNativeFences  natives;
    av::EventfdWake     wake;
    GlBatchProgress     first{gl, natives, wake};
    GlBatchProgress     second{gl, natives, wake};
    av::FailingBlocks   blocks;
    GlPinnedPages       pins{blocks};
    av::LentPages       lent;

    Rig()
    {
        next_sync = 0x1000u;
        signalled_through = 0u;
        gl.glFenceSync = make_sync;
        gl.glClientWaitSync = wait_sync;
        gl.glDeleteSync = delete_sync;
        gl.glGetError = no_error;
        CHECK_EQ(lent.made(), 4u);
        CHECK(pins.join(first));
        CHECK(pins.join(second));
    }

    void pin(std::uint32_t buffer, std::uint64_t key)
    {
        CHECK_EQ(pins.room(), av::Status::ok);
        pins.pin(buffer, lent.take(key));
    }
};

}

TEST(gl_pinned_pages, a_pin_keeps_the_mapping_after_the_guest_gives_the_memory_back_until_the_pin_ends)
{ Rig rig;
  rig.pin(3u, 1u);
  rig.lent.give_back(1u);
  CHECK_EQ(rig.pins.pinned(), 1u);
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 0u);
  const std::uint32_t ended[] = {3u};
  rig.pins.end(1, ended);
  CHECK_EQ(rig.pins.pinned(), 0u);
  CHECK_EQ(rig.pins.ending(), 1u);
  CHECK_EQ(rig.lent.unmapped(), 0u);
  rig.pins.reclaim();
  CHECK_EQ(rig.pins.ending(), 0u);
  CHECK_EQ(rig.lent.unmapped(), 1u);
  CHECK(rig.pins.invariants_hold()); }

TEST(gl_pinned_pages, the_mapping_outlives_the_last_batch_of_any_member_issued_before_the_pin_ended)
{ Rig rig;
  rig.pin(3u, 1u);
  rig.lent.give_back(1u);
  rig.second.owe();
  const std::uint32_t ended[] = {3u};
  rig.pins.end(1, ended);
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 0u);
  rig.first.owe();
  rig.first.fence();
  signalled_through = 1u;
  CHECK(!rig.first.settle());
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 0u);
  rig.second.fence();
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 0u);
  signalled_through = 2u;
  CHECK(!rig.second.settle());
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 1u);
  CHECK(rig.pins.invariants_hold()); }

TEST(gl_pinned_pages, a_fence_made_before_the_pin_ended_does_not_free_a_member_that_owes_work)
{ Rig rig;
  rig.pin(3u, 1u);
  rig.lent.give_back(1u);
  rig.first.owe();
  rig.first.fence();
  const std::uint32_t ended[] = {3u};
  rig.pins.end(1, ended);
  rig.first.owe();
  signalled_through = 1u;
  CHECK(!rig.first.settle());
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 0u);
  rig.first.fence();
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 0u);
  signalled_through = 2u;
  CHECK(!rig.first.settle());
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 1u);
  CHECK(rig.pins.invariants_hold()); }

TEST(gl_pinned_pages, a_member_whose_every_fence_was_reached_and_that_owes_nothing_holds_no_pages)
{ Rig rig;
  rig.pin(3u, 1u);
  rig.lent.give_back(1u);
  rig.first.owe();
  rig.first.fence();
  rig.first.owe();
  rig.first.fence();
  const std::uint32_t ended[] = {3u};
  rig.pins.end(1, ended);
  signalled_through = 1u;
  CHECK(rig.first.settle());
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 0u);
  signalled_through = 2u;
  CHECK(!rig.first.settle());
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 1u);
  CHECK(rig.pins.invariants_hold()); }

TEST(gl_pinned_pages, pinning_a_buffer_again_ends_its_old_pin_and_ending_twice_ends_once)
{ Rig rig;
  rig.pin(3u, 1u);
  rig.lent.give_back(1u);
  rig.pin(3u, 2u);
  rig.lent.give_back(2u);
  CHECK_EQ(rig.pins.pinned(), 1u);
  CHECK_EQ(rig.pins.ending(), 1u);
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 1u);
  const std::uint32_t ended[] = {3u, 3u, 9u};
  rig.pins.end(3, ended);
  rig.pins.end(1, nullptr);
  CHECK_EQ(rig.pins.ending(), 1u);
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 2u);
  rig.pins.end(1, ended);
  CHECK_EQ(rig.pins.ending(), 0u);
  CHECK(rig.pins.invariants_hold()); }

TEST(gl_pinned_pages, pages_the_gl_never_took_go_back_at_once)
{ Rig rig;
  CHECK_EQ(rig.pins.room(), av::Status::ok);
  rig.pins.give_back(rig.lent.take(1u));
  rig.lent.give_back(1u);
  CHECK_EQ(rig.lent.unmapped(), 1u);
  CHECK_EQ(rig.pins.pinned(), 0u);
  CHECK(rig.pins.invariants_hold()); }

TEST(gl_pinned_pages, a_member_parting_stops_holding_pins_and_the_last_one_gives_every_pin_back)
{ Rig rig;
  rig.pin(3u, 1u);
  rig.pin(4u, 2u);
  rig.lent.give_back(1u);
  rig.lent.give_back(2u);
  rig.second.owe();
  const std::uint32_t ended[] = {3u};
  rig.pins.end(1, ended);
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 0u);
  rig.second.release();
  rig.pins.part(rig.second);
  rig.pins.part(rig.second);
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 1u);
  CHECK_EQ(rig.pins.pinned(), 1u);
  rig.pins.part(rig.first);
  CHECK_EQ(rig.lent.unmapped(), 2u);
  CHECK_EQ(rig.pins.pinned(), 0u);
  CHECK_EQ(rig.pins.ending(), 0u);
  CHECK(rig.pins.invariants_hold()); }

namespace {

av::glproto::RealGl crowd_gl;
av::GlNativeFences  crowd_natives;
av::EventfdWake     crowd_wake;

struct Member {
    GlBatchProgress progress{crowd_gl, crowd_natives, crowd_wake};
};

}

TEST(gl_pinned_pages, a_member_joins_once_and_no_more_than_the_group_holds)
{ Rig rig;
  CHECK(rig.pins.join(rig.first));
  Member        crowd[GlPinnedPages::most_members];
  std::uint32_t joined = 0u;
  for (Member &member : crowd) joined += rig.pins.join(member.progress) ? 1u : 0u;
  CHECK_EQ(joined, GlPinnedPages::most_members - 2u);
  CHECK(rig.pins.invariants_hold());
  for (Member &member : crowd) rig.pins.part(member.progress);
  CHECK(rig.pins.invariants_hold()); }

TEST(gl_pinned_pages, room_the_heap_cannot_give_refuses_the_pin_and_a_pin_with_no_room_is_kept_for_good)
{ Rig rig;
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  CHECK_EQ(rig.pins.room(), av::Status::no_memory);
  CHECK_EQ(rig.pins.room(), av::Status::no_memory);
  av::SourceMemory &pages = rig.lent.take(1u);
  rig.pins.pin(3u, pages);
  CHECK_EQ(rig.pins.kept_for_good(), 1u);
  CHECK_EQ(rig.pins.pinned(), 0u);
  rig.blocks.heal();
  CHECK_EQ(rig.pins.room(), av::Status::ok);
  CHECK(rig.pins.invariants_hold());
  rig.pins.give_back(pages); }

TEST(gl_pinned_pages, a_member_that_parts_with_work_no_reached_fence_covers_keeps_every_pin_of_the_group_for_good)
{ Rig rig;
  rig.pin(3u, 1u);
  rig.pin(4u, 2u);
  rig.lent.give_back(1u);
  rig.lent.give_back(2u);
  const std::uint32_t ended[] = {3u};
  rig.pins.end(1, ended);
  rig.second.owe();
  rig.second.fence();
  rig.pins.part(rig.second);
  CHECK_EQ(rig.pins.kept_for_good(), 2u);
  CHECK_EQ(rig.pins.pinned(), 0u);
  CHECK_EQ(rig.pins.ending(), 0u);
  rig.pins.reclaim();
  const std::uint32_t later[] = {4u};
  rig.pins.end(1, later);
  rig.pins.reclaim();
  rig.pins.part(rig.first);
  CHECK_EQ(rig.lent.unmapped(), 0u);
  CHECK(rig.pins.invariants_hold()); }

TEST(gl_pinned_pages, a_forgotten_member_is_never_taken_for_finished_and_one_whose_work_was_reached_holds_nothing)
{ Rig rig;
  rig.pin(3u, 1u);
  rig.lent.give_back(1u);
  rig.second.owe();
  rig.second.forget();
  rig.pins.part(rig.second);
  CHECK_EQ(rig.pins.kept_for_good(), 1u);
  rig.pin(4u, 2u);
  rig.lent.give_back(2u);
  rig.first.owe();
  rig.first.fence();
  signalled_through = 1u;
  CHECK(!rig.first.settle());
  rig.pins.part(rig.first);
  CHECK_EQ(rig.pins.kept_for_good(), 1u);
  CHECK_EQ(rig.lent.unmapped(), 1u);
  CHECK(rig.pins.invariants_hold()); }
