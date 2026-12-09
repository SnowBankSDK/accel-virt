#ifndef AV_D3D_D3D9_LOCKABILITY_HPP
#define AV_D3D_D3D9_LOCKABILITY_HPP

#include <stdint.h>

namespace av::d3d {

// Whether Direct3D 9 lets the application lock a surface: a render target only when it was made lockable, a depth
// surface only in a lockable depth format, and no multisampled surface, whose samples have no layout a lock could show.
class D3d9Lockability {
public:
    static constexpr uint32_t flag_z_buffer = 0x2u;
    static constexpr uint32_t flag_not_lockable = 0x80u;
    static constexpr uint32_t format_d16_lockable = 70u;
    static constexpr uint32_t format_d32f_lockable = 82u;
    static constexpr uint32_t format_d32_lockable = 84u;
    static constexpr uint32_t format_s8_lockable = 85u;

    D3d9Lockability(uint32_t flags, uint32_t format, uint32_t multisample);

    [[nodiscard]] bool lockable() const;

private:
    bool lockable_;
};

}

#endif
