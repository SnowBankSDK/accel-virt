#include "executor/host_ram_ledger.hpp"
#include "executor/d3d/leased_objects.hpp"
#include "executor/session_lease.hpp"
#include "executor/shim/host_heap.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/executor/fake_memory_gauge.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "proto/submission/lease_record.hpp"

#include <cstdint>

namespace {

constexpr std::uint64_t mib = std::uint64_t{1} << 20u;
constexpr av::LeaseRecord::Kind device = av::LeaseRecord::Kind::device;

class Leased {
public:
    explicit Leased(std::uint64_t room) : heap(), ledger(), lease(), leased(heap)
    {
        ledger.learn(std::uint64_t{8} << 30u);
        lease.bind(&ledger, nullptr);
        CHECK_EQ(lease.extend(0u, room, 0u), room);
        leased.draw_from(&lease);
    }
    ~Leased()
    {
        leased.draw_from(nullptr);
        static_cast<void>(lease.close());
    }

    std::uint64_t idle() const { return lease.idle(device); }

    av::HostHeap      heap;
    av::VramLedger    ledger;
    av::SessionLease  lease;
    av::LeasedObjects leased;
};

}

TEST(leased_objects, a_create_whose_object_is_never_kept_leaves_no_charge_and_the_whole_lease_idle)
{ Leased rig(64u * mib);
  const std::uint64_t used = rig.ledger.used();
  rig.leased.charge(16u * mib);
  CHECK_EQ(rig.idle(), 0u);
  rig.leased.settle();
  CHECK(rig.leased.invariants_hold());
  CHECK_EQ(rig.idle(), 64u * mib);
  CHECK_EQ(rig.ledger.used(), used);
  CHECK_EQ(rig.leased.count(), 0u);
  rig.leased.release(7u);
  CHECK_EQ(rig.idle(), 64u * mib); }

TEST(leased_objects, a_kept_object_holds_its_charge_until_it_is_released)
{ Leased rig(64u * mib);
  const std::uint64_t used = rig.ledger.used();
  rig.leased.charge(16u * mib);
  rig.leased.assign(7u);
  CHECK(rig.leased.invariants_hold());
  rig.leased.settle();
  CHECK_EQ(rig.idle(), 48u * mib);
  CHECK_EQ(rig.leased.charged(7u), 16u * mib);
  CHECK_EQ(rig.ledger.used(), used - 16u * mib);
  rig.leased.assign(8u);
  CHECK_EQ(rig.leased.charged(8u), 0u);
  rig.leased.release(7u);
  CHECK_EQ(rig.idle(), 64u * mib);
  CHECK_EQ(rig.ledger.used(), used);
  CHECK_EQ(rig.leased.count(), 0u); }

TEST(leased_objects, an_object_charged_past_what_the_lease_held_gives_back_only_what_it_drew)
{ Leased rig(4u * mib);
  const std::uint64_t used = rig.ledger.used();
  rig.leased.charge(16u * mib);
  rig.leased.assign(7u);
  rig.leased.settle();
  CHECK_EQ(rig.leased.charged(7u), 4u * mib);
  CHECK_EQ(rig.idle(), 0u);
  rig.leased.release(7u);
  CHECK_EQ(rig.idle(), 4u * mib);
  CHECK_EQ(rig.ledger.used(), used);
  CHECK(rig.leased.invariants_hold()); }

TEST(leased_objects, a_lease_with_nothing_idle_charges_a_kept_object_nothing)
{ Leased rig(4u * mib);
  rig.leased.charge(4u * mib);
  rig.leased.assign(1u);
  rig.leased.settle();
  const std::uint64_t used = rig.ledger.used();
  rig.leased.charge(8u * mib);
  rig.leased.assign(2u);
  rig.leased.settle();
  CHECK_EQ(rig.leased.charged(2u), 0u);
  CHECK_EQ(rig.leased.count(), 1u);
  rig.leased.release(2u);
  CHECK_EQ(rig.ledger.used(), used);
  CHECK_EQ(rig.idle(), 0u); }

TEST(leased_objects, an_id_kept_again_gives_back_the_charge_it_replaces)
{ Leased rig(64u * mib);
  rig.leased.charge(8u * mib);
  rig.leased.assign(7u);
  rig.leased.settle();
  CHECK_EQ(rig.idle(), 56u * mib);
  rig.leased.charge(4u * mib);
  rig.leased.assign(7u);
  rig.leased.settle();
  CHECK_EQ(rig.leased.charged(7u), 4u * mib);
  CHECK_EQ(rig.idle(), 60u * mib);
  CHECK_EQ(rig.leased.count(), 1u);
  rig.leased.release(7u);
  CHECK_EQ(rig.idle(), 64u * mib); }

TEST(leased_objects, a_recharge_holds_back_what_an_object_grows_by_and_restores_what_it_shrinks_by)
{ Leased rig(64u * mib);
  rig.leased.charge(16u * mib);
  rig.leased.assign(7u);
  rig.leased.settle();
  CHECK_EQ(rig.idle(), 48u * mib);
  rig.leased.charge(24u * mib);
  rig.leased.recharge(7u, 40u * mib);
  rig.leased.settle();
  CHECK_EQ(rig.idle(), 24u * mib);
  CHECK_EQ(rig.leased.charged(7u), 40u * mib);
  rig.leased.recharge(7u, 8u * mib);
  CHECK_EQ(rig.idle(), 56u * mib);
  CHECK_EQ(rig.leased.charged(7u), 8u * mib);
  rig.leased.charge(4u * mib);
  rig.leased.recharge(9u, 4u * mib);
  rig.leased.settle();
  CHECK_EQ(rig.idle(), 52u * mib);
  rig.leased.recharge(9u, 0u);
  CHECK_EQ(rig.leased.count(), 1u);
  CHECK_EQ(rig.idle(), 56u * mib);
  rig.leased.release(7u);
  CHECK_EQ(rig.idle(), 64u * mib);
  CHECK_EQ(rig.leased.count(), 0u);
  CHECK(rig.leased.invariants_hold()); }

TEST(leased_objects, a_recharge_past_the_lease_or_with_nothing_drawn_charges_only_what_was_drawn)
{ Leased rig(8u * mib);
  rig.leased.charge(4u * mib);
  rig.leased.assign(7u);
  rig.leased.settle();
  rig.leased.recharge(7u, 32u * mib);
  CHECK_EQ(rig.leased.charged(7u), 4u * mib);
  rig.leased.recharge(8u, 32u * mib);
  CHECK_EQ(rig.leased.count(), 1u);
  rig.leased.charge(28u * mib);
  rig.leased.recharge(7u, 32u * mib);
  rig.leased.settle();
  CHECK_EQ(rig.leased.charged(7u), 8u * mib);
  CHECK_EQ(rig.idle(), 0u);
  rig.leased.release(7u);
  CHECK_EQ(rig.idle(), 8u * mib); }

TEST(leased_objects, with_no_lease_or_no_room_to_remember_nothing_is_drawn)
{ av::MockPlatform platform;
  av::VramLedger    ledger;
  ledger.learn(std::uint64_t{8} << 30u);
  av::SessionLease lease;
  lease.bind(&ledger, nullptr);
  CHECK_EQ(lease.extend(0u, 16u * mib, 0u), 16u * mib);
  av::LeasedObjects leased(platform);
  leased.charge(4u * mib);
  leased.assign(1u);
  CHECK_EQ(leased.count(), 0u);
  CHECK(leased.invariants_hold());
  leased.draw_from(&lease);
  platform.fail_allocation_at(1u);
  leased.charge(4u * mib);
  CHECK_EQ(lease.idle(device), 16u * mib);
  leased.assign(1u);
  CHECK_EQ(leased.count(), 0u);
  leased.settle();
  CHECK_EQ(lease.idle(device), 16u * mib);
  leased.draw_from(nullptr);
  static_cast<void>(lease.close()); }

// A staging resource's bytes are the host's RAM: its charge is drawn from the lease of that kind and leaves the
// video memory lease alone.
TEST(leased_objects, objects_of_the_host_kind_draw_from_the_host_lease_only)
{ av::HostHeap      heap;
  av::VramLedger    vram;
  av::HostRamLedger host;
  av::SessionLease  lease;
  vram.learn(std::uint64_t{8} << 30u);
  lease.bind(&vram, &host);
  CHECK_EQ(lease.extend(0u, 64u * mib, 0u), 64u * mib);
  CHECK_EQ(lease.extend(1u, 32u * mib, 0u), 32u * mib);
  av::LeasedObjects staging(heap, av::LeaseRecord::Kind::host);
  staging.draw_from(&lease);
  staging.charge(16u * mib);
  staging.assign(9u);
  staging.settle();
  CHECK(staging.invariants_hold());
  CHECK_EQ(staging.charged(9u), 16u * mib);
  CHECK_EQ(lease.idle(av::LeaseRecord::Kind::host), 16u * mib);
  CHECK_EQ(lease.idle(device), 64u * mib);
  staging.release(9u);
  CHECK_EQ(lease.idle(av::LeaseRecord::Kind::host), 32u * mib);
  staging.draw_from(nullptr);
  static_cast<void>(lease.close()); }

TEST(leased_objects, a_granted_lease_is_not_judged_again_when_the_host_makes_its_object)
{ av::HostRamLedger host;
  av::FakeMemoryGauge gauge;
  gauge.free_bytes = 6u * (std::uint64_t{1} << 30u);
  host.watch(&gauge);
  host.floor(4u * (std::uint64_t{1} << 30u));
  av::HostHeap heap;
  av::VramLedger ledger;
  ledger.share_host_ram(&host);
  ledger.learn(std::uint64_t{64} << 30u);
  av::SessionLease lease;
  lease.bind(&ledger, nullptr);
  CHECK_EQ(lease.extend(0u, 256u * mib, 0u), 256u * mib);
  av::LeasedObjects leased(heap);
  leased.draw_from(&lease);
  gauge.set(4u * (std::uint64_t{1} << 30u), av::HostRamLedger::refresh_ms);
  CHECK(!ledger.take(mib));
  leased.charge(256u * mib);
  CHECK(ledger.take(256u * mib));
  leased.assign(7u);
  leased.settle();
  CHECK(leased.invariants_hold());
  CHECK_EQ(ledger.passing(), 0u);
  CHECK_EQ(ledger.used(), 256u * mib);
  CHECK_EQ(host.used(), 256u * mib);
  CHECK_EQ(lease.idle(device), 0u);
  ledger.give(256u * mib);
  leased.release(7u);
  CHECK_EQ(lease.idle(device), 256u * mib);
  leased.draw_from(nullptr);
  static_cast<void>(lease.close());
  CHECK_EQ(ledger.used(), 0u); }
