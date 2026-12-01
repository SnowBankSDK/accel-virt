#include "device/control/shared_release.hpp"

#include "core/trace/function_scope.hpp"
#include "device/context/context_plane.hpp"
#include "device/control/held_requests.hpp"
#include "device/export/export_service.hpp"
#include "device/threading/errand_pool.hpp"

namespace av {

SharedRelease::SharedRelease(ErrandPool<SharedRelease> &pool, ContextPlane &plane, const uint8_t *gpu_uuid,
                             uint64_t object_id, const Answer &answer)
    : pool_(pool), plane_(plane), gpu_uuid_(gpu_uuid), object_id_(object_id), answer_(answer)
{
    AV_SCOPE("SharedRelease::SharedRelease");
    if (answer.held_ == nullptr && answer.exports_ == nullptr) detach();
}

void SharedRelease::run()
{
    AV_SCOPE("SharedRelease::run");
    plane_.shared_released(gpu_uuid_, object_id_);
}

void SharedRelease::finish(bool ran)
{
    AV_SCOPE("SharedRelease::finish");
    if (answer_.exports_ != nullptr) answer_.exports_->revoke(object_id_, ExportRevocation::released);
    if (answer_.held_ != nullptr) answer_.held_->conclude(answer_.ticket_, ran ? Status::ok : Status::invalid_state);
    pool_.release(*this);
}

}
