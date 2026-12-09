#include "core/support/object_storage.hpp"
#include "executor/opengl/gl_group_books.hpp"
#include "executor/opengl/gl_vram_books.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <cstdint>

using av::GlGroupBooks;
using av::GlVramBooks;
using Kind = av::GlVramBooks::Kind;

namespace {

constexpr std::uint64_t mib = 1ull << 20;

// A share group whose books draw on one GPU's ledger, and the own books of a member drawing on another's.
struct Rig {
    Rig() : blocks(), shared(blocks), away(blocks), near(), far(), group(shared)
    { near.learn(1024 * mib);
      far.learn(1024 * mib);
      static_cast<void>(shared.enter(&near, nullptr));
      static_cast<void>(away.enter(&far, nullptr)); }

    av::FailingBlocks blocks;
    GlVramBooks       shared;
    GlVramBooks       away;
    av::VramLedger    near;
    av::VramLedger    far;
    GlGroupBooks      group;
};

}

TEST(gl_group_books, a_member_on_the_group_s_ledgers_charges_its_books_and_one_on_others_keeps_its_own_among_them)
{ Rig rig;
  GlVramBooks own(rig.blocks);
  CHECK(own.enter(&rig.near, nullptr));
  CHECK(&rig.group.join(own, &rig.near, nullptr) == &rig.shared);
  CHECK_EQ(rig.shared.members(), 2u);
  CHECK_EQ(rig.group.books(), 1u);
  CHECK(&rig.group.join(rig.away, &rig.far, nullptr) == &rig.away);
  CHECK_EQ(rig.shared.members(), 2u);
  CHECK_EQ(rig.group.books(), 2u);
  CHECK(rig.group.invariants_hold());
  CHECK(rig.away.charge(Kind::buffer, 3u, 0u, 100 * mib));
  rig.group.part(rig.away);
  CHECK_EQ(rig.group.books(), 1u);
  CHECK_EQ(rig.away.members(), 0u);
  CHECK_EQ(rig.far.used(), 0u);
  CHECK(rig.away.enter(&rig.far, nullptr));
  CHECK(&rig.group.join(rig.away, &rig.far, nullptr) == &rig.away);
  CHECK(rig.away.charge(Kind::buffer, 3u, 0u, 100 * mib));
  rig.group.abandon(rig.away);
  CHECK_EQ(rig.group.books(), 1u);
  CHECK_EQ(rig.away.members(), 0u);
  CHECK_EQ(rig.far.used(), 100 * mib);
  rig.group.part(rig.shared);
  CHECK_EQ(rig.shared.members(), 1u);
  CHECK(rig.group.invariants_hold()); }

TEST(gl_group_books, a_kept_row_is_its_holder_s_and_the_same_row_another_books_held_is_given_back_there)
{ Rig rig;
  static_cast<void>(rig.group.join(rig.away, &rig.far, nullptr));
  rig.group.keep(rig.away, Kind::texture, 4u, 0u, 8 * mib);
  CHECK_EQ(rig.far.used(), 8 * mib);
  CHECK_EQ(rig.near.used(), 0u);
  rig.group.keep(rig.shared, Kind::texture, 4u, 0u, 2 * mib);
  CHECK_EQ(rig.near.used(), 2 * mib);
  CHECK_EQ(rig.far.used(), 0u);
  rig.group.keep(rig.away, Kind::texture, 4u, 1u, mib);
  CHECK_EQ(rig.far.used(), mib);
  CHECK_EQ(rig.near.used(), 2 * mib);
  CHECK_EQ(rig.group.row(Kind::texture, 4u, 0u), 2 * mib);
  CHECK_EQ(rig.group.row(Kind::texture, 4u, 1u), mib);
  CHECK_EQ(rig.group.row(Kind::texture, 9u, 0u), 0u);
  rig.group.keep(rig.shared, Kind::texture, 4u, 1u, 0u);
  CHECK_EQ(rig.far.used(), 0u);
  CHECK_EQ(rig.near.used(), 2 * mib);
  CHECK(rig.shared.invariants_hold());
  CHECK(rig.away.invariants_hold()); }

TEST(gl_group_books, a_deleted_object_is_given_back_by_every_books_of_the_group_that_charged_it)
{ Rig rig;
  static_cast<void>(rig.group.join(rig.away, &rig.far, nullptr));
  CHECK(rig.away.charge(Kind::buffer, 3u, 0u, 100 * mib));
  CHECK(rig.away.charge(Kind::host_buffer, 3u, 0u, 100 * mib));
  CHECK(rig.shared.charge(Kind::texture, 4u, 0u, 8 * mib));
  CHECK(rig.away.charge(Kind::texture, 4u, 1u, mib));
  CHECK(rig.away.charge(Kind::renderbuffer, 5u, 0u, 4 * mib));
  const std::uint32_t buffers[] = {3u}, textures[] = {4u}, renderbuffers[] = {5u};
  rig.group.forget(Kind::buffer, 1u, buffers);
  CHECK_EQ(rig.far.used(), 5 * mib);
  rig.group.forget(Kind::texture, 1u, textures);
  CHECK_EQ(rig.near.used(), 0u);
  CHECK_EQ(rig.far.used(), 4 * mib);
  rig.group.forget(Kind::renderbuffer, 1u, nullptr);
  CHECK_EQ(rig.far.used(), 4 * mib);
  rig.group.forget(Kind::renderbuffer, 1u, renderbuffers);
  CHECK_EQ(rig.far.used(), 0u);
  CHECK_EQ(rig.shared.objects() + rig.away.objects(), 0u); }

TEST(gl_group_books, a_store_kept_in_one_books_leaves_the_buffer_s_charge_there_and_takes_it_from_every_other)
{ Rig rig;
  static_cast<void>(rig.group.join(rig.away, &rig.far, nullptr));
  CHECK(rig.shared.charge(Kind::buffer, 3u, 0u, 100 * mib));
  CHECK(rig.away.charge(Kind::buffer, 3u, 0u, 50 * mib));
  CHECK(rig.away.charge(Kind::host_buffer, 3u, 0u, 50 * mib));
  rig.group.forget_except(rig.away, Kind::buffer, 3u);
  CHECK_EQ(rig.near.used(), 0u);
  CHECK_EQ(rig.far.used(), 50 * mib);
  rig.group.forget_except(rig.shared, Kind::buffer, 3u);
  CHECK_EQ(rig.far.used(), 0u);
  CHECK(rig.shared.charge(Kind::buffer, 6u, 0u, mib));
  rig.group.forget_except(rig.shared, Kind::buffer, 6u);
  CHECK_EQ(rig.near.used(), mib); }

TEST(gl_group_books, a_texture_is_sparse_by_whichever_books_marked_it)
{ Rig rig;
  static_cast<void>(rig.group.join(rig.away, &rig.far, nullptr));
  rig.shared.make_sparse(5u, 16u);
  rig.away.make_sparse(6u, 4u);
  std::uint64_t texel = 0u;
  CHECK(rig.group.texel_of(6u, texel));
  CHECK_EQ(texel, 4u);
  CHECK(rig.group.texel_of(5u, texel));
  CHECK_EQ(texel, 16u);
  CHECK(!rig.group.texel_of(7u, texel)); }

TEST(gl_group_books, own_books_past_the_most_members_a_group_has_are_not_reached_by_its_refunds)
{ Rig rig;
  constexpr std::uint32_t most = GlGroupBooks::most_members;
  av::ObjectStorage<GlVramBooks> members[most + 1u];
  for (av::ObjectStorage<GlVramBooks> &member : members) {
      CHECK_EQ(member.construct(rig.blocks), av::Status::ok);
      CHECK(member.object().enter(&rig.far, nullptr));
      CHECK(&rig.group.join(member.object(), &rig.far, nullptr) == &member.object());
  }
  CHECK_EQ(rig.group.books(), most + 1u);
  CHECK(rig.group.invariants_hold());
  CHECK(members[most].object().charge(Kind::buffer, 3u, 0u, mib));
  CHECK(members[0].object().charge(Kind::buffer, 4u, 0u, mib));
  const std::uint32_t buffers[] = {3u, 4u};
  rig.group.forget(Kind::buffer, 2u, buffers);
  CHECK_EQ(rig.far.used(), mib);
  rig.group.part(members[most].object());
  CHECK_EQ(rig.group.books(), most + 1u);
  for (std::uint32_t at = 0u; at < most; at++) rig.group.part(members[at].object());
  CHECK_EQ(rig.group.books(), 1u);
  CHECK_EQ(rig.far.used(), 0u);
  for (av::ObjectStorage<GlVramBooks> &member : members) member.destroy(); }
