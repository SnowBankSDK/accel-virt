#include "device/renderer/surface_copy.hpp"

#include "core/trace/function_scope.hpp"
#include "device/context/context_plane.hpp"
#include "device/host/host.hpp"
#include "device/renderer/renderer_service.hpp"

namespace av {

namespace {

constexpr uint64_t limit_nanoseconds = uint64_t{PresentFrames::copy_wait_ms} * 1000000u;

}

SurfaceCopy::SurfaceCopy(RendererService &service, Host &host, ContextPlane &plane, const uint8_t *gpu_uuid,
                         uint64_t sequence, const CopySurfaceMessage &request)
    : service_(service), host_(host), frames_(plane, gpu_uuid), sequence_(sequence),
      deadline_(host.monotonic_nanoseconds() + limit_nanoseconds), request_(request), status_(Status::invalid_state)
{
    AV_SCOPE("SurfaceCopy::SurfaceCopy");
}

void SurfaceCopy::run()
{
    AV_SCOPE("SurfaceCopy::run");
    // QEMU stopped waiting and failed the present: its frame would land over a newer one.
    if (host_.monotonic_nanoseconds() >= deadline_) return;
    status_ = frames_.copy(request_.surfaces(), request_.regions(), request_.count()) ? Status::ok : Status::not_found;
}

void SurfaceCopy::finish(bool)
{
    AV_SCOPE("SurfaceCopy::finish");
    service_.copied(*this);
}

uint64_t SurfaceCopy::sequence() const
{
    AV_SCOPE("SurfaceCopy::sequence");
    return sequence_;
}

Status SurfaceCopy::status() const
{
    AV_SCOPE("SurfaceCopy::status");
    return status_;
}

}
