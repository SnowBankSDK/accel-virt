#ifndef AV_SURFACE_COPY_HPP
#define AV_SURFACE_COPY_HPP

#include "core/support/status.hpp"
#include "device/present/present_frames.hpp"
#include "device/threading/errand.hpp"
#include "proto/renderer/copy_surface_message.hpp"

#include <stdint.h>

namespace av {

class ContextPlane;
class Host;
class RendererService;

class SurfaceCopy final : public Errand {
public:
    SurfaceCopy(RendererService &service, Host &host, ContextPlane &plane, const uint8_t *gpu_uuid,
                uint64_t sequence, const CopySurfaceMessage &request);
    ~SurfaceCopy() = default;

    uint64_t sequence() const;
    Status   status() const;

protected:
    void run() override;
    void finish(bool ran) override;

private:
    RendererService   &service_;
    Host              &host_;
    PresentFrames      frames_;
    uint64_t           sequence_;
    uint64_t           deadline_;
    CopySurfaceMessage request_;
    Status             status_;
};

}

#endif
