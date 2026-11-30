#ifndef AV_POWER_GATE_HPP
#define AV_POWER_GATE_HPP

#include "core/platform/platform.hpp"
#include "core/support/status.hpp"

#include <stdint.h>

namespace av {

class DxgkrnlInterface;
class SpinLock;

class PowerGate {
public:
    PowerGate(Platform &platform, DxgkrnlInterface &dxgkrnl, SpinLock &dpc_lock);
    PowerGate(const PowerGate &) = delete;
    PowerGate &operator=(const PowerGate &) = delete;

    void                 open();
    [[nodiscard]] Status close();
    bool                 admits();
    uint8_t              shut();

private:
    Platform         &platform_;
    DxgkrnlInterface &dxgkrnl_;
    SpinLock         &dpc_lock_;
    uint64_t          open_;
};

}

#endif
