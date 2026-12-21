#ifndef AV_UM_PRESENT_ORDER_HPP
#define AV_UM_PRESENT_ORDER_HPP

#include "um/d3d/batch_follower.hpp"
#include "um/d3d/kernel_context_gate.hpp"
#include "um/d3d/kernel_lane.hpp"

namespace av::d3d {

class D3dDeviceChannel;

class PresentOrder {
public:
    enum class Reuse { immediate, after_context };

    PresentOrder(const D3DDDI_DEVICECALLBACKS &kernel, HANDLE device, HANDLE context,
                 KmtTransport &transport, KeyedLog &lines, const KernelLane &lane, D3dDeviceChannel &channel);
    ~PresentOrder();
    PresentOrder(const PresentOrder &) = delete;
    PresentOrder &operator=(const PresentOrder &) = delete;

    [[nodiscard]] HRESULT follow();
    [[nodiscard]] HRESULT submitted(HRESULT status, Reuse reuse);

private:
    HANDLE context_;
    const KernelLane &lane_;
    KmtTransport &transport_;
    D3dDeviceChannel &channel_;
    BatchFollower follower_;
    KernelContextGate gate_;
};

}

#endif
