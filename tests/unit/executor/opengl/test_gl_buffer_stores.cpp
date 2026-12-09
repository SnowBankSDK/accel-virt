#include "executor/opengl/gl_buffer_stores.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <cstdint>

namespace av {

struct GlBufferStoresProbe {
    static bool room(const GlBufferStores &stores) { return stores.room_; }
};

}

using av::GlBufferStores;
using av::GlBufferStoresProbe;
using Kind = av::GlBufferStores::Kind;

namespace {

constexpr std::uint32_t data_flags = 0x0103u;

struct Rig {
    Rig() : blocks(), stores(blocks) { stores.enter(); }

    av::FailingBlocks blocks;
    GlBufferStores    stores;
};

GlBufferStores::Store found(GlBufferStores &stores, std::uint32_t buffer)
{
    GlBufferStores::Store store{Kind::data, 9u, 9u};
    CHECK(stores.find(buffer, store));
    return store;
}

}

TEST(gl_buffer_stores, a_kept_store_is_found_as_made_and_the_next_store_of_the_buffer_replaces_it)
{ Rig rig;
  GlBufferStores::Store store{Kind::data, 9u, 9u};
  CHECK(!rig.stores.find(3u, store));
  CHECK_EQ(rig.stores.room(), av::Status::ok);
  rig.stores.keep(3u, GlBufferStores::Store{Kind::data, data_flags, 16u});
  store = found(rig.stores, 3u);
  CHECK(store.kind_ == Kind::data);
  CHECK_EQ(store.flags_, data_flags);
  CHECK_EQ(store.size_, 16u);
  CHECK_EQ(rig.stores.room(), av::Status::ok);
  rig.stores.keep(3u, GlBufferStores::Store{Kind::storage, 0x42u, 32u});
  store = found(rig.stores, 3u);
  CHECK(store.kind_ == Kind::storage);
  CHECK_EQ(store.flags_, 0x42u);
  CHECK_EQ(store.size_, 32u);
  CHECK_EQ(rig.stores.count(), 1u);
  CHECK(GlBufferStoresProbe::room(rig.stores));
  CHECK(rig.stores.invariants_hold()); }

TEST(gl_buffer_stores, room_for_each_members_next_row_is_kept_ahead_so_a_call_that_found_it_keeps_its_row)
{ Rig rig;
  rig.stores.enter();
  CHECK(!GlBufferStoresProbe::room(rig.stores));
  CHECK_EQ(rig.stores.room(), av::Status::ok);
  CHECK(GlBufferStoresProbe::room(rig.stores));
  for (std::uint32_t buffer = 1u; buffer <= 6u; buffer++)
      rig.stores.keep(buffer, GlBufferStores::Store{Kind::data, data_flags, buffer});
  CHECK(GlBufferStoresProbe::room(rig.stores));
  CHECK_EQ(rig.stores.room(), av::Status::ok);
  CHECK_EQ(rig.stores.room(), av::Status::ok);
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  rig.stores.keep(7u, GlBufferStores::Store{Kind::memory, 0u, 8u});
  CHECK(!GlBufferStoresProbe::room(rig.stores));
  rig.stores.keep(8u, GlBufferStores::Store{Kind::pinned, data_flags, 8u});
  CHECK_EQ(rig.stores.count(), 8u);
  CHECK(found(rig.stores, 8u).kind_ == Kind::pinned);
  CHECK_EQ(rig.stores.room(), av::Status::no_memory);
  rig.blocks.heal();
  CHECK_EQ(rig.stores.room(), av::Status::ok);
  const std::uint32_t settled = rig.blocks.requests();
  for (std::uint32_t again = 0u; again < 4u; again++) {
      CHECK_EQ(rig.stores.room(), av::Status::ok);
      rig.stores.keep(2u, GlBufferStores::Store{Kind::storage, 0x42u, 16u + again});
  }
  CHECK_EQ(rig.blocks.requests(), settled);
  CHECK_EQ(found(rig.stores, 2u).size_, 19u);
  CHECK(rig.stores.invariants_hold()); }

TEST(gl_buffer_stores, a_member_whose_room_cannot_be_made_is_refused_until_it_can_and_a_joining_member_makes_it_again)
{ Rig rig;
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  CHECK_EQ(rig.stores.room(), av::Status::no_memory);
  CHECK(!GlBufferStoresProbe::room(rig.stores));
  rig.blocks.heal();
  CHECK_EQ(rig.stores.room(), av::Status::ok);
  CHECK(GlBufferStoresProbe::room(rig.stores));
  rig.stores.enter();
  CHECK(!GlBufferStoresProbe::room(rig.stores));
  CHECK_EQ(rig.stores.room(), av::Status::ok);
  CHECK(rig.stores.invariants_hold()); }

TEST(gl_buffer_stores, the_stores_and_their_room_are_forgotten_only_when_the_last_member_leaves)
{ Rig rig;
  rig.stores.enter();
  CHECK_EQ(rig.stores.room(), av::Status::ok);
  rig.stores.keep(3u, GlBufferStores::Store{Kind::data, data_flags, 16u});
  CHECK_EQ(rig.stores.room(), av::Status::ok);
  rig.stores.leave();
  CHECK_EQ(rig.stores.count(), 1u);
  CHECK(GlBufferStoresProbe::room(rig.stores));
  CHECK(rig.stores.invariants_hold());
  rig.stores.leave();
  CHECK_EQ(rig.stores.count(), 0u);
  CHECK(!GlBufferStoresProbe::room(rig.stores));
  CHECK(rig.stores.invariants_hold());
  rig.stores.leave();
  CHECK(rig.stores.invariants_hold());
  rig.stores.enter();
  CHECK_EQ(rig.stores.room(), av::Status::ok);
  rig.stores.keep(4u, GlBufferStores::Store{Kind::data, data_flags, 16u});
  CHECK_EQ(rig.stores.count(), 1u); }

TEST(gl_buffer_stores, forgetting_buffers_drops_only_theirs)
{ Rig rig;
  for (std::uint32_t buffer = 1u; buffer <= 3u; buffer++) {
      CHECK_EQ(rig.stores.room(), av::Status::ok);
      rig.stores.keep(buffer, GlBufferStores::Store{Kind::data, data_flags, buffer});
  }
  const std::uint32_t gone[] = {1u, 3u, 7u};
  rig.stores.forget(3, gone);
  rig.stores.forget(2, nullptr);
  CHECK_EQ(rig.stores.count(), 1u);
  CHECK_EQ(found(rig.stores, 2u).size_, 2u);
  GlBufferStores::Store store{Kind::data, 0u, 0u};
  CHECK(!rig.stores.find(1u, store));
  CHECK(!rig.stores.find(3u, store));
  CHECK(rig.stores.invariants_hold()); }

TEST(gl_buffer_stores, the_invariants_refuse_a_row_no_store_call_makes)
{ const GlBufferStores::Store wrong[] = {
      {Kind::data, 0x0042u, 8u},
      {Kind::pinned, 0x0003u, 8u},
      {Kind::memory, 0x0100u, 8u},
      {static_cast<Kind>(0u), 0u, 8u},
      {static_cast<Kind>(6u), 0u, 8u},
  };
  for (const GlBufferStores::Store &store : wrong) {
      Rig rig;
      CHECK_EQ(rig.stores.room(), av::Status::ok);
      rig.stores.keep(3u, store);
      CHECK(!rig.stores.invariants_hold());
  }
  Rig rig;
  CHECK_EQ(rig.stores.room(), av::Status::ok);
  rig.stores.keep(3u, GlBufferStores::Store{Kind::storage, 0x0042u, 8u});
  CHECK(rig.stores.invariants_hold());
  rig.stores.leave();
  CHECK(rig.stores.invariants_hold());
  rig.stores.keep(4u, GlBufferStores::Store{Kind::storage, 0u, 8u});
  CHECK(!rig.stores.invariants_hold()); }
