#ifndef AV_HOST_MEMORY_FREE_HPP
#define AV_HOST_MEMORY_FREE_HPP

#include "device/threading/errand.hpp"

#include <stdint.h>

namespace av {

class ContextPlane;
template <typename T>
class ErrandPool;

class HostMemoryFree final : public Errand {
public:
    HostMemoryFree(ErrandPool<HostMemoryFree> &pool, ContextPlane &plane, uint64_t key);
    ~HostMemoryFree() = default;

protected:
    void run() override;
    void finish(bool ran) override;

private:
    ErrandPool<HostMemoryFree> &pool_;
    ContextPlane               &plane_;
    uint64_t                    key_;
};

}

#endif
