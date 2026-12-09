#include "icd/d3d/d3d9_read_answer.hpp"

#include "core/trace/function_scope.hpp"

namespace av::d3d {

D3d9ReadAnswer::D3d9ReadAnswer(Hresult host) : host_(host)
{
    AV_SCOPE("D3d9ReadAnswer::D3d9ReadAnswer");
}

// A host out of memory for the read's copy fails the call and keeps the device, as a Windows driver out of memory does;
// a lost host device loses the guest's. The guest asks only for reads Direct3D 9 allows, so any other refusal means the
// guest and the host disagree about the surface, a driver bug.
D3d9ReadAnswer::Meaning D3d9ReadAnswer::meaning() const
{
    AV_SCOPE("D3d9ReadAnswer::meaning");
    if (host_ == hr_ok) return Meaning::read;
    if (host_ == hr_out_of_memory || host_ == hr_d3d9_out_of_video_memory) return Meaning::out_of_memory;
    if (host_ == hr_d3d9_device_lost || host_ == hr_d3d9_device_not_reset || host_ == hr_d3d9_device_removed ||
        host_ == hr_d3d9_device_hung || host_ == hr_dxgi_device_removed || host_ == hr_dxgi_device_hung ||
        host_ == hr_dxgi_device_reset)
        return Meaning::device_lost;
    return Meaning::disagreement;
}

}
