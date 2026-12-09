#include "executor/opengl/gl_buffer_stores.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <cstdint>

namespace av {

struct GlBufferStoresProbe {
    static std::uint32_t promised(const GlBufferStores &stores) { return stores.promised_; }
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
  CHECK_EQ(rig.stores.promise(), av::Status::ok);
  rig.stores.keep(3u, GlBufferStores::Store{Kind::data, data_flags, 16u});
  store = found(rig.stores, 3u);
  CHECK(store.kind_ == Kind::data);
  CHECK_EQ(store.flags_, data_flags);
  CHECK_EQ(store.size_, 16u);
  CHECK_EQ(rig.stores.promise(), av::Status::ok);
  rig.stores.keep(3u, GlBufferStores::Store{Kind::storage, 0x42u, 32u});
  store = found(rig.stores, 3u);
  CHECK(store.kind_ == Kind::storage);
  CHECK_EQ(store.flags_, 0x42u);
  CHECK_EQ(store.size_, 32u);
  CHECK_EQ(rig.stores.count(), 1u);
  CHECK_EQ(GlBufferStoresProbe::promised(rig.stores), 0u);
  CHECK(rig.stores.invariants_hold()); }

TEST(gl_buffer_stores, each_promise_holds_room_for_its_row_until_it_is_kept_or_withdrawn)
{ Rig rig;
  CHECK_EQ(rig.stores.promise(), av::Status::ok);
  CHECK_EQ(rig.stores.promise(), av::Status::ok);
  CHECK_EQ(GlBufferStoresProbe::promised(rig.stores), 2u);
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  rig.stores.keep(1u, GlBufferStores::Store{Kind::memory, 0u, 8u});
  rig.stores.keep(2u, GlBufferStores::Store{Kind::pinned, data_flags, 8u});
  CHECK_EQ(rig.stores.count(), 2u);
  CHECK_EQ(rig.blocks.refused(), 0u);
  CHECK_EQ(GlBufferStoresProbe::promised(rig.stores), 0u);
  rig.stores.withdraw();
  CHECK_EQ(GlBufferStoresProbe::promised(rig.stores), 0u);
  CHECK_EQ(rig.stores.promise(), av::Status::ok);
  rig.stores.withdraw();
  CHECK_EQ(GlBufferStoresProbe::promised(rig.stores), 0u);
  CHECK(rig.stores.invariants_hold()); }

TEST(gl_buffer_stores, a_promise_there_is_no_room_for_is_refused_and_promises_nothing)
{ Rig rig;
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  CHECK_EQ(rig.stores.promise(), av::Status::no_memory);
  CHECK_EQ(GlBufferStoresProbe::promised(rig.stores), 0u);
  rig.blocks.heal();
  CHECK_EQ(rig.stores.promise(), av::Status::ok);
  CHECK_EQ(GlBufferStoresProbe::promised(rig.stores), 1u);
  CHECK(rig.stores.invariants_hold()); }

TEST(gl_buffer_stores, the_stores_and_promises_are_forgotten_only_when_the_last_member_leaves)
{ Rig rig;
  rig.stores.enter();
  CHECK_EQ(rig.stores.promise(), av::Status::ok);
  rig.stores.keep(3u, GlBufferStores::Store{Kind::data, data_flags, 16u});
  CHECK_EQ(rig.stores.promise(), av::Status::ok);
  rig.stores.leave();
  CHECK_EQ(rig.stores.count(), 1u);
  CHECK_EQ(GlBufferStoresProbe::promised(rig.stores), 1u);
  CHECK(rig.stores.invariants_hold());
  rig.stores.leave();
  CHECK_EQ(rig.stores.count(), 0u);
  CHECK_EQ(GlBufferStoresProbe::promised(rig.stores), 0u);
  CHECK(rig.stores.invariants_hold());
  rig.stores.leave();
  CHECK(rig.stores.invariants_hold());
  rig.stores.enter();
  CHECK_EQ(rig.stores.promise(), av::Status::ok);
  rig.stores.keep(4u, GlBufferStores::Store{Kind::data, data_flags, 16u});
  CHECK_EQ(rig.stores.count(), 1u); }

TEST(gl_buffer_stores, forgetting_buffers_drops_only_theirs)
{ Rig rig;
  for (std::uint32_t buffer = 1u; buffer <= 3u; buffer++) {
      CHECK_EQ(rig.stores.promise(), av::Status::ok);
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
      CHECK_EQ(rig.stores.promise(), av::Status::ok);
      rig.stores.keep(3u, store);
      CHECK(!rig.stores.invariants_hold());
  }
  Rig rig;
  CHECK_EQ(rig.stores.promise(), av::Status::ok);
  rig.stores.keep(3u, GlBufferStores::Store{Kind::storage, 0x0042u, 8u});
  CHECK(rig.stores.invariants_hold());
  rig.stores.leave();
  CHECK(rig.stores.invariants_hold());
  rig.stores.keep(4u, GlBufferStores::Store{Kind::storage, 0u, 8u});
  CHECK(!rig.stores.invariants_hold()); }
