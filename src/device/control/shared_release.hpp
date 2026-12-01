#ifndef AV_SHARED_RELEASE_HPP
#define AV_SHARED_RELEASE_HPP

#include "device/threading/errand.hpp"

#include <stdint.h>

namespace av {

class ContextPlane;
class ExportService;
class HeldRequests;
template <typename T>
class ErrandPool;

class SharedRelease final : public Errand {
public:
    struct Answer {
        HeldRequests  *held_;
        ExportService *exports_;
        uint32_t       ticket_;
    };

    SharedRelease(ErrandPool<SharedRelease> &pool, ContextPlane &plane, const uint8_t *gpu_uuid, uint64_t object_id,
                  const Answer &answer);
    ~SharedRelease() = default;

protected:
    void run() override;
    void finish(bool ran) override;

private:
    ErrandPool<SharedRelease> &pool_;
    ContextPlane              &plane_;
    const uint8_t             *gpu_uuid_;
    uint64_t                   object_id_;
    Answer                     answer_;
};

}

#endif
