#include "executor/host_gpu_pin.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

HostGpuPin::HostGpuPin(const char *text)
    : uuid_(), pinned_(text != nullptr && text[0] != '\0'), named_(false)
{
    AV_SCOPE("HostGpuPin::HostGpuPin");
    if (pinned_) named_ = uuid_.parse(text) == Status::ok;
}

bool HostGpuPin::admits(const uint8_t *uuid) const
{
    AV_SCOPE("HostGpuPin::admits");
    // A pin that names no GPU admits none: falling back to every GPU would open the desktop's.
    if (!pinned_) return true;
    return named_ && uuid_.equals(uuid);
}

}
