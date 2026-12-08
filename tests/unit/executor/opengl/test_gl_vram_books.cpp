#include "executor/opengl/gl_vram_books.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <cstdint>

using av::GlVramBooks;
using Kind = av::GlVramBooks::Kind;

namespace {

constexpr std::uint64_t mib = 1ull << 20;

struct Rig {
    Rig() : blocks(), books(blocks), vram(), host()
    { vram.learn(1024 * mib);
      host.learn(1024 * mib); }

    av::FailingBlocks blocks;
    GlVramBooks       books;
    av::VramLedger    vram;
    av::VramLedger    host;
};

}

TEST(gl_vram_books, the_charges_are_refunded_only_when_the_last_member_leaves)
{ Rig rig;
  CHECK(rig.books.enter(&rig.vram, &rig.host));
  CHECK(rig.books.enter(&rig.vram, &rig.host));
  CHECK(rig.books.charge(Kind::texture, 3u, 0u, 10 * mib));
  CHECK(rig.books.charge(Kind::host_buffer, 4u, 0u, 5 * mib));
  CHECK_EQ(rig.vram.used(), 10 * mib);
  CHECK_EQ(rig.host.used(), 5 * mib);
  rig.books.leave();
  CHECK_EQ(rig.books.members(), 1u);
  CHECK_EQ(rig.vram.used(), 10 * mib);
  rig.books.leave();
  CHECK_EQ(rig.vram.used(), 0u);
  CHECK_EQ(rig.host.used(), 0u);
  CHECK_EQ(rig.books.objects(), 0u);
  rig.books.leave();
  CHECK_EQ(rig.books.members(), 0u);
  CHECK(rig.books.invariants_hold()); }

TEST(gl_vram_books, a_member_on_other_ledgers_is_refused_and_an_empty_group_takes_new_ones)
{ Rig rig;
  av::VramLedger other;
  other.learn(1024 * mib);
  CHECK(rig.books.enter(&rig.vram, &rig.host));
  CHECK(!rig.books.enter(&other, &rig.host));
  CHECK(!rig.books.enter(&rig.vram, nullptr));
  CHECK_EQ(rig.books.members(), 1u);
  rig.books.leave();
  CHECK(rig.books.enter(&other, nullptr));
  CHECK(rig.books.charge(Kind::buffer, 1u, 0u, mib));
  CHECK_EQ(other.used(), mib);
  CHECK_EQ(rig.vram.used(), 0u);
  rig.books.leave();
  CHECK_EQ(other.used(), 0u); }

TEST(gl_vram_books, a_leaked_member_writes_every_charge_off_when_the_group_empties)
{ Rig rig;
  CHECK(rig.books.enter(&rig.vram, &rig.host));
  CHECK(rig.books.enter(&rig.vram, &rig.host));
  CHECK(rig.books.charge(Kind::buffer, 1u, 0u, 7 * mib));
  CHECK(rig.books.charge(Kind::host_buffer, 1u, 0u, 3 * mib));
  rig.books.abandon();
  CHECK(rig.books.invariants_hold());
  rig.books.leave();
  CHECK_EQ(rig.vram.used(), 7 * mib);
  CHECK_EQ(rig.host.used(), 3 * mib);
  CHECK_EQ(rig.books.held(), 0u);
  CHECK_EQ(rig.books.host_held(), 0u);
  CHECK_EQ(rig.books.objects(), 0u);
  rig.books.abandon();
  CHECK_EQ(rig.books.members(), 0u);
  CHECK(rig.books.invariants_hold());
  CHECK(rig.books.enter(&rig.vram, &rig.host));
  CHECK(rig.books.charge(Kind::buffer, 1u, 0u, mib));
  rig.books.leave();
  CHECK_EQ(rig.vram.used(), 7 * mib); }

TEST(gl_vram_books, a_row_follows_its_object_s_size_and_a_refused_take_leaves_it_as_it_was)
{ Rig rig;
  CHECK(rig.books.enter(&rig.vram, nullptr));
  CHECK(rig.books.charge(Kind::buffer, 1u, 0u, 0u));
  CHECK_EQ(rig.books.objects(), 0u);
  CHECK(rig.books.charge(Kind::buffer, 1u, 0u, 100 * mib));
  CHECK(rig.books.charge(Kind::buffer, 1u, 0u, 40 * mib));
  CHECK_EQ(rig.books.row(Kind::buffer, 1u, 0u), 40 * mib);
  CHECK(!rig.books.charge(Kind::buffer, 1u, 0u, 2048 * mib));
  CHECK_EQ(rig.books.row(Kind::buffer, 1u, 0u), 40 * mib);
  CHECK_EQ(rig.vram.used(), 40 * mib);
  CHECK_EQ(rig.books.row(Kind::texture, 1u, 0u), 0u);
  CHECK(rig.books.invariants_hold()); }

TEST(gl_vram_books, forgetting_a_name_frees_every_row_its_kind_keeps_for_it)
{ Rig rig;
  CHECK(rig.books.enter(&rig.vram, &rig.host));
  CHECK(rig.books.charge(Kind::texture, 5u, 0u, mib));
  CHECK(rig.books.charge(Kind::texture, 5u, 0xFFu, mib));
  CHECK(rig.books.charge(Kind::commitment, 5u, 31u, mib));
  rig.books.make_sparse(5u, 4u);
  CHECK(rig.books.charge(Kind::buffer, 5u, 0u, mib));
  CHECK(rig.books.charge(Kind::host_buffer, 5u, 0u, mib));
  CHECK(rig.books.charge(Kind::renderbuffer, 5u, 0u, mib));
  const std::uint32_t names[] = {5u};
  rig.books.forget(Kind::texture, 1u, names);
  std::uint64_t texel = 0u;
  CHECK(!rig.books.texel_of(5u, texel));
  CHECK_EQ(rig.vram.used(), 2 * mib);
  rig.books.forget(Kind::buffer, 1u, names);
  CHECK_EQ(rig.host.used(), 0u);
  rig.books.forget(Kind::renderbuffer, 1u, names);
  rig.books.forget(Kind::renderbuffer, 1u, nullptr);
  CHECK_EQ(rig.vram.used(), 0u);
  CHECK_EQ(rig.books.objects(), 0u);
  CHECK(rig.books.invariants_hold()); }

TEST(gl_vram_books, a_sparse_texture_keeps_the_texel_size_of_its_latest_storage_until_it_is_made_dense)
{ Rig rig;
  std::uint64_t texel = 9u;
  CHECK(!rig.books.texel_of(5u, texel));
  CHECK_EQ(texel, 0u);
  rig.books.make_sparse(5u, 4u);
  CHECK(rig.books.texel_of(5u, texel));
  CHECK_EQ(texel, 4u);
  rig.books.make_sparse(5u, 16u);
  CHECK(rig.books.texel_of(5u, texel));
  CHECK_EQ(texel, 16u);
  rig.books.make_dense(5u);
  CHECK(!rig.books.texel_of(5u, texel));
  rig.books.make_dense(5u);
  CHECK(rig.books.invariants_hold()); }

TEST(gl_vram_books, a_row_that_cannot_be_recorded_gives_its_bytes_back)
{ Rig rig;
  CHECK(rig.books.enter(&rig.vram, nullptr));
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  CHECK(!rig.books.charge(Kind::buffer, 1u, 0u, mib));
  CHECK_EQ(rig.vram.used(), 0u);
  CHECK(rig.books.invariants_hold()); }

TEST(gl_vram_books, a_group_past_its_row_limit_records_no_new_object)
{ Rig rig;
  CHECK(rig.books.enter(nullptr, nullptr));
  bool kept = true;
  for (std::uint32_t name = 1u; name <= GlVramBooks::most_rows && kept; name++)
      kept = rig.books.charge(Kind::buffer, name, 0u, 1u);
  CHECK(kept);
  CHECK(!rig.books.charge(Kind::buffer, GlVramBooks::most_rows + 1u, 0u, 1u));
  CHECK(rig.books.charge(Kind::buffer, GlVramBooks::most_rows + 1u, 0u, 0u));
  CHECK(rig.books.charge(Kind::buffer, 1u, 0u, 2u));
  CHECK_EQ(rig.books.objects(), GlVramBooks::most_rows);
  rig.books.leave();
  CHECK_EQ(rig.books.objects(), 0u); }

TEST(gl_vram_books, a_raise_grows_a_row_to_the_larger_size_and_answers_what_it_held)
{ Rig rig;
  CHECK(rig.books.enter(&rig.vram, nullptr));
  std::uint64_t before = 7u;
  CHECK(rig.books.raise(Kind::buffer, 1u, 0u, 100 * mib, before));
  CHECK_EQ(before, 0u);
  CHECK(rig.books.raise(Kind::buffer, 1u, 0u, 10 * mib, before));
  CHECK_EQ(before, 100 * mib);
  CHECK_EQ(rig.books.row(Kind::buffer, 1u, 0u), 100 * mib);
  CHECK_EQ(rig.vram.used(), 100 * mib);
  CHECK(!rig.books.raise(Kind::buffer, 1u, 0u, 2048 * mib, before));
  CHECK_EQ(before, 100 * mib);
  CHECK_EQ(rig.books.row(Kind::buffer, 1u, 0u), 100 * mib);
  CHECK(rig.books.raise(Kind::buffer, 2u, 0u, 0u, before));
  CHECK_EQ(before, 0u);
  CHECK_EQ(rig.books.objects(), 1u);
  CHECK(rig.books.invariants_hold()); }

TEST(gl_vram_books, a_row_charged_nothing_leaves_the_books)
{ Rig rig;
  CHECK(rig.books.enter(&rig.vram, nullptr));
  CHECK(rig.books.charge(Kind::texture, 1u, 3u, mib));
  CHECK_EQ(rig.books.objects(), 1u);
  CHECK(rig.books.charge(Kind::texture, 1u, 3u, 0u));
  CHECK_EQ(rig.books.objects(), 0u);
  CHECK_EQ(rig.vram.used(), 0u);
  CHECK(rig.books.invariants_hold()); }
