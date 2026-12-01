#include "executor/session_lease.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "harness/transport/lease_host_transport.hpp"
#include "icd/common/leased_handles.hpp"
#include "proto/submission/lease_record.hpp"

#include <cstdint>

using av::LeaseHostTransport;
using av::LeaseRecord;
using av::SessionLease;
using av::VramLedger;
using av::icd::LeasedHandles;

namespace {

constexpr std::uint64_t gib = 1ull << 30;
constexpr LeaseRecord::Kind device = LeaseRecord::Kind::device;
constexpr std::uint64_t whole = LeaseRecord::initial_bytes[0];

struct Rig {
    Rig() : transport(host), handles(memory)
    {
        ledger.learn(8 * gib);
        host.bind(&ledger, nullptr);
        host.open();
    }

    VramLedger         ledger;
    SessionLease       host;
    LeaseHostTransport transport;
    av::MockPlatform   memory;
    LeasedHandles      handles;
};

}

TEST(leased_handles, a_released_handle_gives_its_bytes_back_so_the_next_take_needs_no_host)
{ Rig rig;
  CHECK(rig.handles.take(rig.transport, device, whole));
  rig.handles.keep(0x10u, device, whole);
  CHECK_EQ(rig.transport.extensions(), 0u);
  rig.handles.release(rig.transport, 0x10u);
  CHECK(rig.handles.take(rig.transport, device, whole));
  CHECK_EQ(rig.transport.extensions(), 0u); }

TEST(leased_handles, a_handle_is_released_once_and_one_never_kept_gives_back_nothing)
{ Rig rig;
  CHECK(rig.handles.take(rig.transport, device, whole));
  rig.handles.keep(0x10u, device, whole);
  rig.handles.release(rig.transport, 0x10u);
  rig.handles.release(rig.transport, 0x10u);
  rig.handles.release(rig.transport, 0x99u);
  CHECK(rig.handles.take(rig.transport, device, whole));
  CHECK_EQ(rig.transport.extensions(), 0u);
  CHECK(rig.handles.take(rig.transport, device, whole));
  CHECK_EQ(rig.transport.extensions(), 1u); }

TEST(leased_handles, a_handle_kept_with_no_bytes_holds_nothing_to_give_back)
{ Rig rig;
  CHECK(rig.handles.take(rig.transport, device, whole));
  rig.handles.keep(0x10u, device, 0u);
  rig.handles.release(rig.transport, 0x10u);
  CHECK(rig.handles.take(rig.transport, device, 1u));
  CHECK_EQ(rig.transport.extensions(), 1u); }

TEST(leased_handles, a_refund_returns_bytes_no_handle_was_kept_for)
{ Rig rig;
  CHECK(rig.handles.take(rig.transport, device, whole));
  rig.handles.refund(rig.transport, device, whole);
  CHECK(rig.handles.take(rig.transport, device, whole));
  CHECK_EQ(rig.transport.extensions(), 0u); }

TEST(leased_handles, a_reset_forgets_every_handle_and_starts_from_the_initial_lease)
{ Rig rig;
  CHECK(rig.handles.take(rig.transport, device, whole));
  rig.handles.keep(0x10u, device, whole);
  rig.handles.reset();
  CHECK(rig.handles.take(rig.transport, device, whole));
  CHECK_EQ(rig.transport.extensions(), 0u);
  rig.handles.release(rig.transport, 0x10u);
  CHECK(rig.handles.take(rig.transport, device, 1u));
  CHECK_EQ(rig.transport.extensions(), 1u); }
