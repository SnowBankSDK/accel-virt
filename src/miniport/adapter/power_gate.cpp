#include "miniport/adapter/power_gate.hpp"

#include "core/platform/spin_lock.hpp"
#include "core/platform/spin_lock_guard.hpp"
#include "core/trace/function_scope.hpp"
#include "miniport/ddi/entry_points.hpp"
#include "miniport/driver/dxgkrnl_interface.hpp"

namespace av {

PowerGate::PowerGate(Platform &platform, DxgkrnlInterface &dxgkrnl, SpinLock &dpc_lock)
    : platform_(platform), dxgkrnl_(dxgkrnl), dpc_lock_(dpc_lock), open_(0u)
{
    AV_SCOPE("PowerGate::PowerGate");
}

void PowerGate::open()
{
    AV_SCOPE("PowerGate::open");
    platform_.require_irql_at_most(Irql::passive, "PowerGate::open");
    platform_.store_atomic(open_, 1u);
}

Status PowerGate::close()
{
    AV_SCOPE("PowerGate::close");
    platform_.require_irql_at_most(Irql::passive, "PowerGate::close");
    // The ISR runs under the interrupt lock synchronize_execution takes, and the DPC holds dpc_lock_ for its whole
    // run, so once both have been taken no interrupt or DPC that saw the gate open is still running.
    const Status fenced = dxgkrnl_.synchronize_execution(&AvSynchronizedShut, this);
    if (fenced != Status::ok) platform_.store_atomic(open_, 0u);
    SpinLockGuard drained(dpc_lock_);
    return fenced;
}

bool PowerGate::admits()
{
    AV_SCOPE("PowerGate::admits");
    platform_.require_irql_at_most(Irql::isr, "PowerGate::admits");
    return platform_.load_atomic(open_) != 0u;
}

uint8_t PowerGate::shut()
{
    AV_SCOPE("PowerGate::shut");
    platform_.require_irql_at_most(Irql::isr, "PowerGate::shut");
    platform_.store_atomic(open_, 0u);
    return 1u;
}

}
