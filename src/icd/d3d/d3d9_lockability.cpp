#include "icd/d3d/d3d9_lockability.hpp"

#include "core/trace/function_scope.hpp"

namespace av::d3d {

D3d9Lockability::D3d9Lockability(uint32_t flags, uint32_t format, uint32_t multisample) : lockable_(false)
{
    AV_SCOPE("D3d9Lockability::D3d9Lockability");
    if (multisample != 0u || (flags & flag_not_lockable) != 0u) return;
    lockable_ = (flags & flag_z_buffer) == 0u || format == format_d16_lockable || format == format_d32f_lockable ||
                format == format_d32_lockable || format == format_s8_lockable;
}

bool D3d9Lockability::lockable() const
{
    AV_SCOPE("D3d9Lockability::lockable");
    return lockable_;
}

}
