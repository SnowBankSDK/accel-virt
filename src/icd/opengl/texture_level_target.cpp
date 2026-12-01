#include "icd/opengl/texture_level_target.hpp"

#include "core/trace/function_scope.hpp"

namespace av::glicd {

TextureLevelTarget::TextureLevelTarget(uint32_t target) : target_(target)
{
    AV_SCOPE("TextureLevelTarget::TextureLevelTarget");
}

// A level of fewer dimensions reports 1 for the others, so they need not be asked; any other target is asked all three.
uint32_t TextureLevelTarget::dimensions() const
{
    AV_SCOPE("TextureLevelTarget::dimensions");
    if (target_ == gl_texture_1d) return 1u;
    if (target_ == gl_texture_2d || target_ == gl_texture_rectangle || target_ == gl_texture_1d_array) return 2u;
    return target_ >= gl_cube_map_positive_x && target_ <= gl_cube_map_negative_z ? 2u : 3u;
}

}
