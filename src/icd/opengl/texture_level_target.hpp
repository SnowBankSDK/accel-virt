#ifndef AV_GLICD_TEXTURE_LEVEL_TARGET_HPP
#define AV_GLICD_TEXTURE_LEVEL_TARGET_HPP

#include <stdint.h>

namespace av::glicd {

class TextureLevelTarget {
public:
    enum : uint32_t {
        gl_texture_1d = 0x0DE0u, gl_texture_2d = 0x0DE1u, gl_texture_rectangle = 0x84F5u,
        gl_texture_1d_array = 0x8C18u, gl_cube_map_positive_x = 0x8515u, gl_cube_map_negative_z = 0x851Au,
    };

    explicit TextureLevelTarget(uint32_t target);

    uint32_t dimensions() const;

private:
    uint32_t target_;
};

}

#endif
