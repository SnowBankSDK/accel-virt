#include "icd/d3d/map_read_answer.hpp"

#include "core/trace/function_scope.hpp"

namespace av::d3d {

MapReadAnswer::MapReadAnswer(uint32_t ddi_flags) : flags_(ddi_flags)
{
    AV_SCOPE("MapReadAnswer::MapReadAnswer");
}

bool MapReadAnswer::waits() const
{
    AV_SCOPE("MapReadAnswer::waits");
    return (flags_ & do_not_wait) == 0u;
}

// A host out of memory for the read's staging copy fails the map and leaves the device, as a Windows driver out of
// memory does. A copy still drawing reaches only a map that may not wait: a map that waits was answered so only after
// the host's backstop, by a GPU that has stopped finishing work, which Windows removes as hung.
Hresult MapReadAnswer::of(Hresult host) const
{
    AV_SCOPE("MapReadAnswer::of");
    if (host == hr_ok || host == hr_out_of_memory) return host;
    if (host == hr_dxgi_was_still_drawing) return waits() ? hr_dxgi_device_removed : host;
    if (host == hr_dxgi_device_removed || host == hr_dxgi_device_hung || host == hr_dxgi_device_reset)
        return hr_dxgi_device_removed;
    return hr_dxgi_driver_internal_error;
}

}
