#include "executor/opengl/gl_buffer_stores.hpp"
#include "executor/opengl/gl_pinned_pages.hpp"
#include "executor/opengl/gl_store_book.hpp"
#include "executor/opengl/gl_group_books.hpp"
#include "executor/opengl/gl_vram_books.hpp"
#include "executor/source_memory.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/executor/lent_pages.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <cstdint>

using av::GlBufferStores;
using av::GlStoreBook;
using Kind = av::GlBufferStores::Kind;

namespace {

constexpr std::uint32_t invalid_operation = 0x0502u;
const GlBufferStores::Store first{Kind::storage, 0x0042u, 16u};
const GlBufferStores::Store second{Kind::storage, 0x0002u, 32u};

struct Answer {
    bool                  recorded = false;
    bool                  refused = false;
    GlBufferStores::Store store{Kind::data, 9u, 9u};
};

Answer answer(GlStoreBook &book, std::uint32_t buffer)
{
    Answer told;
    told.recorded = book.answer(buffer, told.store, told.refused);
    return told;
}

void made(GlStoreBook &book, std::uint32_t buffer, const GlBufferStores::Store &store, std::uint32_t verdict)
{
    CHECK_EQ(book.open(buffer, store), av::Status::ok);
    CHECK(book.pending());
    book.settle(verdict);
    CHECK(!book.pending());
}

struct SharedRig {
    SharedRig() : blocks(), group(blocks), one(blocks), other(blocks)
    { one.join(group, nullptr);
      other.join(group, nullptr); }

    av::FailingBlocks blocks;
    GlBufferStores    group;
    GlStoreBook       one;
    GlStoreBook       other;
};

}

TEST(gl_store_book, a_store_the_gl_takes_is_the_groups_and_a_refusal_is_only_the_refusing_contexts)
{ SharedRig rig;
  made(rig.one, 3u, first, 0u);
  Answer told = answer(rig.other, 3u);
  CHECK(told.recorded);
  CHECK(!told.refused);
  CHECK_EQ(told.store.flags_, 0x0042u);
  made(rig.other, 3u, second, invalid_operation);
  told = answer(rig.other, 3u);
  CHECK(told.recorded);
  CHECK(told.refused);
  CHECK_EQ(told.store.flags_, 0x0042u);
  CHECK_EQ(told.store.size_, 16u);
  told = answer(rig.one, 3u);
  CHECK(!told.refused);
  made(rig.other, 3u, second, 0u);
  told = answer(rig.other, 3u);
  CHECK(!told.refused);
  CHECK_EQ(told.store.flags_, 0x0002u);
  CHECK_EQ(answer(rig.one, 3u).store.size_, 32u);
  CHECK(rig.one.invariants_hold());
  CHECK(rig.other.invariants_hold()); }

TEST(gl_store_book, a_call_that_never_reached_the_driver_records_nothing)
{ SharedRig rig;
  CHECK_EQ(rig.one.open(3u, first), av::Status::ok);
  rig.one.drop();
  CHECK(!rig.one.pending());
  rig.one.settle(0u);
  rig.one.settle(invalid_operation);
  Answer told = answer(rig.one, 3u);
  CHECK(!told.recorded);
  CHECK(!told.refused);
  CHECK_EQ(rig.one.open(3u, first), av::Status::ok);
  CHECK_EQ(rig.one.open(4u, second), av::Status::ok);
  rig.one.settle(0u);
  CHECK(!answer(rig.one, 3u).recorded);
  CHECK(answer(rig.one, 4u).recorded);
  rig.one.drop();
  CHECK_EQ(rig.group.count(), 1u);
  CHECK(rig.group.invariants_hold()); }

TEST(gl_store_book, a_call_there_is_no_room_to_record_is_refused_before_it_runs)
{ av::FailingBlocks blocks;
  GlStoreBook       book(blocks);
  blocks.fail_from(blocks.requests() + 1u);
  CHECK_EQ(book.open(3u, first), av::Status::no_memory);
  CHECK(!book.pending());
  blocks.heal();
  CHECK_EQ(book.open(3u, first), av::Status::ok);
  book.drop();
  av::FailingBlocks group_blocks;
  GlBufferStores    group(group_blocks);
  group_blocks.fail_from(group_blocks.requests() + 1u);
  book.join(group, nullptr);
  CHECK_EQ(book.open(3u, first), av::Status::no_memory);
  CHECK(!book.pending());
  book.settle(invalid_operation);
  CHECK(!answer(book, 3u).refused);
  CHECK(book.invariants_hold()); }

TEST(gl_store_book, joining_a_group_leaves_what_the_context_recorded_alone_and_parting_starts_it_afresh)
{ av::FailingBlocks blocks;
  GlBufferStores    group(blocks);
  GlStoreBook       book(blocks);
  made(book, 3u, first, 0u);
  made(book, 4u, first, invalid_operation);
  CHECK(answer(book, 3u).recorded);
  CHECK(answer(book, 4u).refused);
  CHECK_EQ(book.open(5u, first), av::Status::ok);
  book.join(group, nullptr);
  CHECK(!book.pending());
  CHECK(!answer(book, 3u).recorded);
  CHECK(!answer(book, 4u).refused);
  made(book, 6u, second, 0u);
  book.join(group, nullptr);
  CHECK(answer(book, 6u).recorded);
  CHECK(book.invariants_hold());
  book.part();
  CHECK(!answer(book, 6u).recorded);
  CHECK_EQ(group.count(), 0u);
  CHECK(group.invariants_hold());
  made(book, 7u, first, 0u);
  CHECK(answer(book, 7u).recorded);
  CHECK(book.invariants_hold()); }

TEST(gl_store_book, a_deleted_buffer_loses_its_store_and_its_refusal)
{ SharedRig rig;
  made(rig.one, 3u, first, 0u);
  made(rig.one, 3u, second, invalid_operation);
  made(rig.one, 4u, first, 0u);
  const std::uint32_t gone[] = {3u};
  rig.one.forget(1, gone);
  rig.one.forget(1, nullptr);
  const Answer told = answer(rig.one, 3u);
  CHECK(!told.recorded);
  CHECK(!told.refused);
  CHECK(answer(rig.other, 4u).recorded);
  CHECK(rig.one.invariants_hold()); }

TEST(gl_store_book, a_buffer_is_held_in_the_share_group_from_the_store_the_gl_takes_until_any_member_deletes_it)
{ SharedRig rig;
  CHECK(!rig.other.holds(3u));
  made(rig.one, 3u, first, invalid_operation);
  CHECK(!rig.one.holds(3u));
  made(rig.one, 3u, first, 0u);
  CHECK(rig.one.holds(3u));
  CHECK(rig.other.holds(3u));
  made(rig.other, 3u, second, invalid_operation);
  CHECK(rig.other.holds(3u));
  const std::uint32_t deleted[] = {3u};
  rig.other.forget(1, deleted);
  CHECK(!rig.one.holds(3u));
  CHECK(!rig.other.holds(3u)); }

TEST(gl_store_book, the_last_store_call_names_its_buffer_only_when_the_gl_took_it_and_nothing_allocated_since)
{ SharedRig rig;
  std::uint32_t buffer = 9u;
  CHECK(!rig.one.made(buffer));
  CHECK_EQ(buffer, 0u);
  made(rig.one, 3u, first, 0u);
  CHECK(rig.one.made(buffer));
  CHECK_EQ(buffer, 3u);
  CHECK(!rig.other.made(buffer));
  made(rig.one, 3u, second, invalid_operation);
  CHECK(!rig.one.made(buffer));
  made(rig.one, 4u, first, 0u);
  rig.one.drop();
  CHECK(!rig.one.made(buffer));
  made(rig.one, 5u, first, 0u);
  CHECK_EQ(rig.one.open(6u, first), av::Status::ok);
  CHECK(!rig.one.made(buffer));
  rig.one.settle(0u);
  CHECK(rig.one.made(buffer));
  CHECK_EQ(buffer, 6u);
  const std::uint32_t others[] = {5u};
  rig.one.forget(1, others);
  CHECK(rig.one.made(buffer));
  const std::uint32_t deleted[] = {6u};
  rig.one.forget(1, deleted);
  CHECK(!rig.one.made(buffer));
  made(rig.one, 7u, first, 0u);
  rig.one.part();
  CHECK(!rig.one.made(buffer)); }

TEST(gl_store_book, room_for_a_refusal_is_kept_ahead_and_a_call_is_refused_only_when_it_cannot_be_made)
{ av::FailingBlocks blocks;
  GlStoreBook       book(blocks);
  made(book, 3u, first, 0u);
  const std::uint32_t asked = blocks.requests();
  for (std::uint32_t again = 0u; again < 4u; again++) made(book, 3u, again % 2u == 0u ? second : first, 0u);
  CHECK_EQ(blocks.requests(), asked);
  for (std::uint32_t buffer = 10u; buffer < 17u; buffer++) made(book, buffer, first, invalid_operation);
  blocks.fail_from(blocks.requests() + 1u);
  made(book, 17u, second, invalid_operation);
  CHECK(answer(book, 17u).refused);
  CHECK_EQ(book.open(18u, first), av::Status::no_memory);
  CHECK(!book.pending());
  CHECK_EQ(book.open(3u, first), av::Status::no_memory);
  blocks.heal();
  made(book, 18u, first, invalid_operation);
  CHECK(answer(book, 18u).refused);
  made(book, 10u, second, 0u);
  CHECK(!answer(book, 10u).refused);
  CHECK(answer(book, 11u).refused);
  CHECK(book.invariants_hold()); }

namespace {

const GlBufferStores::Store pinned{Kind::pinned, 0x0103u, 0x800u};
const GlBufferStores::Store refilled{Kind::data, 0x0103u, 64u};

struct PinRig {
    PinRig() : blocks(), lent(), group(blocks), pins(blocks), one(blocks), other(blocks)
    { one.join(group, &pins);
      other.join(group, &pins); }

    void pin(GlStoreBook &book, std::uint32_t buffer, std::uint64_t piece, std::uint32_t verdict)
    {
        CHECK_EQ(book.room_for_pin(), av::Status::ok);
        av::SourceMemory &pages = lent.take(piece);
        lent.give_back(piece);
        made(book, buffer, pinned, verdict);
        book.keep_pin(pages);
    }

    av::FailingBlocks  blocks;
    av::LentPages      lent;
    GlBufferStores     group;
    av::GlPinnedPages  pins;
    GlStoreBook        one;
    GlStoreBook        other;
};

}

TEST(gl_store_book, a_store_any_context_of_the_group_makes_over_a_pin_ends_it_and_a_refused_one_leaves_it)
{ PinRig rig;
  rig.pin(rig.one, 3u, 1u, 0u);
  CHECK_EQ(rig.pins.pinned(), 1u);
  CHECK_EQ(answer(rig.other, 3u).store.kind_, Kind::pinned);
  made(rig.other, 3u, second, invalid_operation);
  CHECK_EQ(rig.pins.pinned(), 1u);
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 0u);
  made(rig.other, 3u, refilled, 0u);
  CHECK_EQ(rig.pins.pinned(), 0u);
  CHECK_EQ(rig.pins.ending(), 1u);
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 1u);
  made(rig.other, 3u, refilled, 0u);
  CHECK_EQ(rig.pins.ending(), 0u);
  CHECK(rig.pins.invariants_hold());
  CHECK(rig.one.invariants_hold()); }

TEST(gl_store_book, a_pin_the_gl_refused_gives_its_pages_back_and_deleting_a_pinned_buffer_ends_its_pin)
{ PinRig rig;
  rig.pin(rig.one, 3u, 1u, invalid_operation);
  CHECK_EQ(rig.lent.unmapped(), 1u);
  CHECK_EQ(rig.pins.pinned(), 0u);
  rig.pin(rig.one, 4u, 2u, 0u);
  const std::uint32_t gone[] = {4u};
  rig.other.forget(1, gone);
  CHECK_EQ(rig.pins.pinned(), 0u);
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 2u);
  rig.other.forget(1, nullptr);
  CHECK(rig.pins.invariants_hold()); }

TEST(gl_store_book, a_context_outside_a_share_group_has_no_room_for_a_pin)
{ PinRig rig;
  rig.one.part();
  CHECK_EQ(rig.one.room_for_pin(), av::Status::not_supported);
  const std::uint32_t gone[] = {4u};
  rig.one.forget(1, gone);
  made(rig.one, 4u, refilled, 0u);
  GlStoreBook alone(rig.blocks);
  CHECK_EQ(alone.room_for_pin(), av::Status::not_supported);
  CHECK_EQ(rig.other.room_for_pin(), av::Status::ok);
  CHECK(rig.one.invariants_hold()); }

TEST(gl_store_book, a_kept_store_that_charges_nothing_gives_back_the_charge_the_buffer_held_in_the_books_it_charges_to)
{ constexpr std::uint64_t mib = 1ull << 20;
  using Charge = av::GlVramBooks::Kind;
  av::FailingBlocks blocks;
  av::GlVramBooks   books(blocks);
  av::VramLedger    vram;
  av::VramLedger    host;
  vram.learn(1024 * mib);
  host.learn(1024 * mib);
  CHECK(books.enter(&vram, &host));
  av::GlGroupBooks group(books);
  GlStoreBook      book(blocks);
  CHECK(books.charge(Charge::buffer, 3u, 0u, 100 * mib));
  CHECK(books.charge(Charge::host_buffer, 3u, 0u, 100 * mib));
  made(book, 3u, GlBufferStores::Store{Kind::pinned, 0u, 16u}, 0u);
  CHECK_EQ(vram.used(), 100 * mib);
  book.charge_to(group, books);
  made(book, 3u, GlBufferStores::Store{Kind::slice, 0u, 16u}, invalid_operation);
  made(book, 3u, first, 0u);
  made(book, 3u, GlBufferStores::Store{Kind::data, GlBufferStores::data_flags, 16u}, 0u);
  CHECK_EQ(vram.used(), 100 * mib);
  CHECK_EQ(host.used(), 100 * mib);
  made(book, 3u, GlBufferStores::Store{Kind::memory, 0u, 16u}, 0u);
  CHECK_EQ(vram.used(), 0u);
  CHECK_EQ(host.used(), 0u);
  CHECK_EQ(books.objects(), 0u);
  CHECK(book.invariants_hold());
  CHECK(books.invariants_hold()); }

TEST(gl_store_book, a_kept_store_takes_the_buffer_s_charge_from_every_books_of_the_group_but_the_one_its_context_charges)
{ constexpr std::uint64_t mib = 1ull << 20;
  using Charge = av::GlVramBooks::Kind;
  av::FailingBlocks blocks;
  av::GlVramBooks   shared(blocks);
  av::GlVramBooks   away(blocks);
  av::VramLedger    near;
  av::VramLedger    far;
  near.learn(1024 * mib);
  far.learn(1024 * mib);
  CHECK(shared.enter(&near, nullptr));
  CHECK(away.enter(&far, nullptr));
  av::GlGroupBooks group(shared);
  CHECK(&group.join(away, &far, nullptr) == &away);
  GlStoreBook book(blocks);
  book.charge_to(group, away);
  CHECK(shared.charge(Charge::buffer, 3u, 0u, 100 * mib));
  CHECK(away.charge(Charge::buffer, 3u, 0u, 10 * mib));
  made(book, 3u, GlBufferStores::Store{Kind::storage, 0u, 16u}, invalid_operation);
  CHECK_EQ(near.used(), 100 * mib);
  made(book, 3u, GlBufferStores::Store{Kind::storage, 0u, 16u}, 0u);
  CHECK_EQ(near.used(), 0u);
  CHECK_EQ(far.used(), 10 * mib);
  CHECK(shared.charge(Charge::buffer, 3u, 0u, 100 * mib));
  book.charge_to(group, shared);
  made(book, 3u, GlBufferStores::Store{Kind::data, GlBufferStores::data_flags, 16u}, 0u);
  CHECK_EQ(far.used(), 0u);
  CHECK_EQ(near.used(), 100 * mib);
  CHECK(away.charge(Charge::buffer, 3u, 0u, 10 * mib));
  made(book, 3u, GlBufferStores::Store{Kind::pinned, GlBufferStores::data_flags, 16u}, 0u);
  CHECK_EQ(near.used(), 0u);
  CHECK_EQ(far.used(), 0u);
  CHECK(book.invariants_hold());
  group.part(away); }
