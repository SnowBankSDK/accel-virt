#include "miniport/driver/interrupt_notification.hpp"

#include "miniport/ddi/entry_points.hpp"
#include "miniport/driver/dxgkrnl_interface.hpp"
#include "core/trace/function_scope.hpp"

namespace av {

InterruptNotification::InterruptNotification(Platform &platform, DxgkrnlInterface &dxgkrnl)
    : platform_(platform), dxgkrnl_(dxgkrnl), data_()
    {
        AV_SCOPE("InterruptNotification::InterruptNotification");
    }

Status InterruptNotification::report()
{
    AV_SCOPE("InterruptNotification::report");
    return dxgkrnl_.synchronize_execution(&AvSynchronizedNotify, this);
}

Status InterruptNotification::report_completed(uint32_t fence, uint32_t node)
{
    AV_SCOPE("InterruptNotification::report_completed");
    platform_.require_irql_at_most(Irql::dispatch, "InterruptNotification::report_completed");
    data_ = DxgkargcbNotifyInterruptDataRecord{};
    data_.InterruptType = dma_completed;
    data_.FenceId = fence;
    data_.Argument1 = node;
    return report();
}

Status InterruptNotification::report_preempted(uint32_t preemption_fence, uint32_t last_completed_fence,
                                               uint32_t node)
{
    AV_SCOPE("InterruptNotification::report_preempted");
    platform_.require_irql_at_most(Irql::dispatch, "InterruptNotification::report_preempted");
    data_ = DxgkargcbNotifyInterruptDataRecord{};
    data_.InterruptType = dma_preempted;
    data_.FenceId = preemption_fence;
    data_.Argument1 = last_completed_fence;
    data_.Argument2 = node;
    return report();
}

Status InterruptNotification::report_monitored_fence_signaled(uint32_t node, uint32_t engine)
{
    AV_SCOPE("InterruptNotification::report_monitored_fence_signaled");
    platform_.require_irql_at_most(Irql::dispatch, "InterruptNotification::report_monitored_fence_signaled");
    data_ = DxgkargcbNotifyInterruptDataRecord{};
    data_.InterruptType = monitored_fence_signaled;
    data_.FenceId = node;
    data_.Argument1 = engine;
    return report();
}

Status InterruptNotification::report_vsync(uint32_t target, uint64_t address)
{
    AV_SCOPE("InterruptNotification::report_vsync");
    platform_.require_irql_at_most(Irql::dispatch, "InterruptNotification::report_vsync");
    data_ = DxgkargcbNotifyInterruptDataRecord{};
    data_.InterruptType = crtc_vsync;
    data_.FenceId = target;
    data_.Argument2 = static_cast<uint32_t>(address);
    data_.Argument3 = static_cast<uint32_t>(address >> 32u);
    data_.UnionRemainder[0] = physical_adapter_mask;
    return report();
}

Status InterruptNotification::report_multiplane_vsync(uint32_t target, const DxgkMultiplaneOverlayVsyncInfoRecord *layers,
                                                      uint32_t count)
{
    AV_SCOPE("InterruptNotification::report_multiplane_vsync");
    platform_.require_irql_at_most(Irql::dispatch, "InterruptNotification::report_multiplane_vsync");
    data_ = DxgkargcbNotifyInterruptDataRecord{};
    data_.InterruptType = crtc_vsync_with_multiplane_overlay;
    data_.FenceId = target;
    data_.Argument1 = physical_adapter_mask;
    data_.Argument2 = layers != nullptr ? count : 0u;
    const auto address = reinterpret_cast<uintptr_t>(layers);
    data_.UnionRemainder[0] = static_cast<uint32_t>(address);
    data_.UnionRemainder[1] = static_cast<uint32_t>(static_cast<uint64_t>(address) >> 32u);
    return report();
}

Status InterruptNotification::report_presented_vsync(uint32_t target, const DxgkMultiplaneOverlayVsyncInfo2Record *layers,
                                                     uint32_t count, uint64_t ago_ns)
{
    AV_SCOPE("InterruptNotification::report_presented_vsync");
    platform_.require_irql_at_most(Irql::dispatch, "InterruptNotification::report_presented_vsync");
    data_ = DxgkargcbNotifyInterruptDataRecord{};
    data_.InterruptType = crtc_vsync_with_multiplane_overlay2;
    data_.FenceId = target;
    data_.Argument1 = physical_adapter_mask;
    data_.Argument2 = layers != nullptr ? count : 0u;
    const auto address = reinterpret_cast<uintptr_t>(layers);
    data_.UnionRemainder[0] = static_cast<uint32_t>(address);
    data_.UnionRemainder[1] = static_cast<uint32_t>(static_cast<uint64_t>(address) >> 32u);
    uint64_t       frequency = 0u;
    const uint64_t now = platform_.performance_counter(frequency);
    const uint64_t back = ago_ns / nanoseconds_per_second * frequency + ago_ns % nanoseconds_per_second * frequency / nanoseconds_per_second;
    const uint64_t counter = back < now ? now - back : 0u;
    data_.UnionRemainder[2] = static_cast<uint32_t>(frequency);
    data_.UnionRemainder[3] = static_cast<uint32_t>(frequency >> 32u);
    data_.UnionRemainder[4] = static_cast<uint32_t>(counter);
    data_.UnionRemainder[5] = static_cast<uint32_t>(counter >> 32u);
    return report();
}

uint8_t InterruptNotification::notify()
{
    AV_SCOPE("InterruptNotification::notify");
    platform_.require_irql_at_most(Irql::isr, "InterruptNotification::notify");
    dxgkrnl_.notify_interrupt(data_);
    return 1u;
}

}
