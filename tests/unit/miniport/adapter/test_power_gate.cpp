#include "miniport/adapter/power_gate.hpp"
#include "miniport/driver/dxgkrnl_interface.hpp"
#include "core/platform/lock_rank.hpp"
#include "core/platform/spin_lock.hpp"
#include "core/support/status.hpp"
#include "harness/dxgkrnl/fake_dxgkrnl_adapter.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "harness/platform/violation.hpp"
#include "harness/virtio/fake_virtio_gpu_function.hpp"

#include <cstdint>

using av::DxgkrnlInterface;
using av::FakeDxgkrnlAdapter;
using av::FakeVirtioGpuFunction;
using av::Irql;
using av::LockRank;
using av::MockPlatform;
using av::PowerGate;
using av::SpinLock;
using av::Status;
using av::Violation;

namespace {

class Fixture {
public:
    Fixture()
        : dxgkrnl_(platform_, function_), interface_(platform_), dpc_lock_(platform_, LockRank::dpc),
          gate_(platform_, interface_, dpc_lock_)
    {
        if (interface_.initialize(&dxgkrnl_.record()) != Status::ok)
            av::TestRegistry::instance().record_failure(__FILE__, __LINE__, "interface");
    }

    MockPlatform       &platform() { return platform_; }
    FakeDxgkrnlAdapter &dxgkrnl() { return dxgkrnl_; }
    PowerGate          &gate() { return gate_; }

private:
    MockPlatform          platform_;
    FakeVirtioGpuFunction function_;
    FakeDxgkrnlAdapter    dxgkrnl_;
    DxgkrnlInterface      interface_;
    SpinLock              dpc_lock_;
    PowerGate             gate_;
};

struct Drain {
    Fixture      *fixture;
    std::uint32_t taken;
    std::uint32_t taken_open;
};

}

TEST(power_gate, admits_only_between_open_and_close)
{ Fixture fixture;
  CHECK(!fixture.gate().admits());
  fixture.gate().open();
  CHECK(fixture.gate().admits());
  CHECK_STATUS(fixture.gate().close(), Status::ok);
  CHECK(!fixture.gate().admits());
  fixture.gate().open();
  CHECK(fixture.gate().admits());
  CHECK_EQ(fixture.platform().locks_held(), 0u); }

TEST(power_gate_close, shuts_under_the_interrupt_lock_and_then_waits_out_the_dpc)
{ Fixture fixture;
  fixture.gate().open();
  Drain drain = {&fixture, 0u, 0u};
  fixture.platform().on_acquire(+[](void *context) {
      auto *const seen = static_cast<Drain *>(context);
      seen->taken++;
      if (seen->fixture->gate().admits()) seen->taken_open++;
  }, &drain);
  CHECK_STATUS(fixture.gate().close(), Status::ok);
  fixture.platform().on_acquire(nullptr, nullptr);
  CHECK_EQ(drain.taken, 1u);
  CHECK_EQ(drain.taken_open, 0u);
  CHECK_EQ(fixture.platform().current_irql(), Irql::passive);
  CHECK_EQ(fixture.platform().locks_held(), 0u);
  CHECK_EQ(fixture.platform().unclaimed_violations(), 0u); }

TEST(power_gate_close, a_refused_interrupt_lock_still_shuts_and_answers_the_refusal)
{ Fixture fixture;
  fixture.gate().open();
  fixture.dxgkrnl().refuse_synchronize(0xC0000001u);
  CHECK(fixture.gate().close() != Status::ok);
  CHECK(!fixture.gate().admits());
  CHECK_EQ(fixture.platform().locks_held(), 0u); }

TEST(power_gate_shut, closes_from_the_interrupt_and_claims_it)
{ Fixture fixture;
  fixture.gate().open();
  fixture.platform().set_irql(Irql::isr);
  CHECK(fixture.gate().admits());
  CHECK_EQ(fixture.gate().shut(), 1u);
  CHECK(!fixture.gate().admits());
  fixture.platform().set_irql(Irql::passive);
  CHECK_EQ(fixture.platform().unclaimed_violations(), 0u); }

TEST(power_gate, names_its_irql_ceilings)
{ Fixture fixture;
  fixture.platform().set_irql(Irql::dispatch);
  fixture.gate().open();
  CHECK(fixture.platform().claim(Violation::irql_ceiling));
  static_cast<void>(fixture.gate().close());
  CHECK(fixture.platform().claim(Violation::irql_ceiling));
  fixture.platform().set_irql(Irql::passive);
  while (fixture.platform().claim(Violation::irql_ceiling)) {}
  CHECK_EQ(fixture.platform().unclaimed_violations(), 0u); }
