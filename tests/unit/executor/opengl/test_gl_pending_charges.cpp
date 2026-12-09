#include "executor/opengl/gl_group_books.hpp"
#include "executor/opengl/gl_pending_charges.hpp"
#include "executor/opengl/gl_vram_books.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <cstdint>

using av::GlPendingCharges;
using Kind = av::GlVramBooks::Kind;

namespace {

constexpr std::uint64_t mib = 1ull << 20;

struct Rig {
    Rig() : blocks(), books(blocks), group(books), vram(), pending()
    { vram.learn(2048 * mib);
      static_cast<void>(books.enter(&vram, nullptr)); }

    av::FailingBlocks blocks;
    av::GlVramBooks   books;
    av::GlGroupBooks  group;
    av::VramLedger    vram;
    GlPendingCharges  pending;
};

}

TEST(gl_pending_charges, a_kept_command_takes_its_new_sizes_and_a_refused_one_its_old)
{ Rig rig;
  rig.pending.begin(rig.group, rig.books);
  CHECK(rig.pending.raise(Kind::buffer, 1u, 0u, 600 * mib));
  CHECK(rig.pending.pending());
  rig.pending.keep();
  CHECK(!rig.pending.pending());
  CHECK_EQ(rig.vram.used(), 600 * mib);
  rig.pending.begin(rig.group, rig.books);
  CHECK(rig.pending.raise(Kind::buffer, 1u, 0u, mib));
  CHECK_EQ(rig.vram.used(), 600 * mib);
  CHECK(rig.pending.invariants_hold());
  rig.pending.undo();
  CHECK_EQ(rig.vram.used(), 600 * mib);
  rig.pending.begin(rig.group, rig.books);
  CHECK(rig.pending.raise(Kind::buffer, 1u, 0u, 1000 * mib));
  CHECK_EQ(rig.vram.used(), 1000 * mib);
  rig.pending.undo();
  CHECK_EQ(rig.vram.used(), 600 * mib);
  rig.pending.begin(rig.group, rig.books);
  CHECK(rig.pending.raise(Kind::buffer, 1u, 0u, mib));
  rig.pending.keep();
  CHECK_EQ(rig.vram.used(), mib);
  CHECK(rig.pending.invariants_hold());
  CHECK(rig.books.invariants_hold()); }

TEST(gl_pending_charges, an_unchanged_size_is_nothing_to_settle_and_a_refused_new_object_leaves_no_row)
{ Rig rig;
  rig.pending.begin(rig.group, rig.books);
  CHECK(rig.pending.raise(Kind::texture, 4u, 0u, 8 * mib));
  rig.pending.keep();
  rig.pending.begin(rig.group, rig.books);
  CHECK(rig.pending.raise(Kind::texture, 4u, 0u, 8 * mib));
  CHECK(!rig.pending.pending());
  CHECK(rig.pending.raise(Kind::texture, 5u, 0u, 8 * mib));
  CHECK_EQ(rig.books.objects(), 2u);
  rig.pending.undo();
  CHECK_EQ(rig.books.objects(), 1u);
  CHECK_EQ(rig.vram.used(), 8 * mib);
  CHECK(rig.books.invariants_hold()); }

TEST(gl_pending_charges, the_charges_of_a_command_never_settled_go_back_when_the_next_begins)
{ Rig rig;
  rig.pending.begin(rig.group, rig.books);
  CHECK(rig.pending.raise(Kind::renderbuffer, 2u, 0u, 500 * mib));
  rig.pending.mark(3u, true, 4u);
  rig.pending.begin(rig.group, rig.books);
  CHECK(!rig.pending.pending());
  CHECK_EQ(rig.vram.used(), 0u);
  std::uint64_t texel = 0u;
  CHECK(!rig.books.texel_of(3u, texel));
  CHECK(rig.pending.invariants_hold()); }

TEST(gl_pending_charges, a_row_past_what_one_command_can_hold_or_past_the_ledger_is_refused)
{ Rig rig;
  CHECK(!rig.pending.raise(Kind::buffer, 1u, 0u, mib));
  rig.pending.begin(rig.group, rig.books);
  CHECK(!rig.pending.raise(Kind::buffer, 1u, 0u, 1025 * mib));
  CHECK(!rig.pending.pending());
  CHECK_EQ(rig.books.objects(), 0u);
  for (std::uint32_t name = 1u; name <= GlPendingCharges::most_rows; name++)
      CHECK(rig.pending.raise(Kind::buffer, name, 0u, mib));
  CHECK(!rig.pending.raise(Kind::buffer, 99u, 0u, mib));
  CHECK_EQ(rig.vram.used(), GlPendingCharges::most_rows * mib);
  CHECK(rig.pending.invariants_hold());
  rig.pending.undo();
  CHECK_EQ(rig.vram.used(), 0u);
  CHECK_EQ(rig.books.objects(), 0u); }

TEST(gl_pending_charges, a_texture_is_marked_sparse_or_dense_only_when_the_driver_keeps_its_storage)
{ Rig rig;
  std::uint64_t texel = 0u;
  rig.pending.begin(rig.group, rig.books);
  rig.pending.mark(5u, true, 4u);
  CHECK(rig.pending.pending());
  rig.pending.undo();
  CHECK(!rig.books.texel_of(5u, texel));
  rig.pending.begin(rig.group, rig.books);
  rig.pending.mark(5u, true, 16u);
  rig.pending.keep();
  CHECK(rig.books.texel_of(5u, texel));
  CHECK_EQ(texel, 16u);
  rig.pending.begin(rig.group, rig.books);
  rig.pending.mark(5u, false, 0u);
  rig.pending.undo();
  CHECK(rig.books.texel_of(5u, texel));
  rig.pending.begin(rig.group, rig.books);
  rig.pending.mark(5u, false, 0u);
  rig.pending.keep();
  CHECK(!rig.books.texel_of(5u, texel));
  CHECK(rig.pending.invariants_hold()); }

TEST(gl_pending_charges, a_kept_row_is_the_charging_books_and_the_group_s_other_books_give_back_the_same_row)
{ Rig rig;
  av::GlVramBooks away(rig.blocks);
  av::VramLedger  far;
  far.learn(1024 * mib);
  CHECK(away.enter(&far, nullptr));
  CHECK(&rig.group.join(away, &far, nullptr) == &away);
  rig.pending.begin(rig.group, away);
  CHECK(rig.pending.raise(Kind::texture, 4u, 0u, 8 * mib));
  CHECK(rig.pending.raise(Kind::commitment, 4u, 0u, 2 * mib));
  rig.pending.keep();
  CHECK_EQ(far.used(), 10 * mib);
  rig.pending.begin(rig.group, rig.books);
  CHECK(rig.pending.raise(Kind::texture, 4u, 0u, mib));
  CHECK_EQ(far.used(), 10 * mib);
  rig.pending.undo();
  CHECK_EQ(far.used(), 10 * mib);
  CHECK_EQ(rig.vram.used(), 0u);
  rig.pending.begin(rig.group, rig.books);
  CHECK(rig.pending.raise(Kind::texture, 4u, 0u, mib));
  rig.pending.keep();
  CHECK_EQ(rig.vram.used(), mib);
  CHECK_EQ(far.used(), 2 * mib);
  rig.pending.begin(rig.group, rig.books);
  CHECK(rig.pending.raise(Kind::texture, 9u, 0u, 0u));
  CHECK(!rig.pending.pending());
  CHECK(rig.pending.raise(Kind::commitment, 4u, 0u, 0u));
  CHECK(rig.pending.pending());
  CHECK(rig.pending.invariants_hold());
  rig.pending.keep();
  CHECK_EQ(far.used(), 0u);
  CHECK_EQ(away.objects(), 0u);
  CHECK(rig.group.invariants_hold());
  rig.group.part(away); }
