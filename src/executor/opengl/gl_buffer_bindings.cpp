#include "executor/opengl/gl_buffer_bindings.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/generated/opengl/gl_sizes.h"

namespace av {

GlBufferBindings::GlBufferBindings(const glproto::RealGl &gl) : gl_(gl)
{
    AV_SCOPE("GlBufferBindings::GlBufferBindings");
}

bool GlBufferBindings::bound(uint32_t target, uint32_t &buffer) const
{
    AV_SCOPE("GlBufferBindings::bound");
    buffer = 0u;
    const uint32_t binding = glproto::buffer_target_binding(target);
    if (binding == 0u) return false;
    GLint name = 0;
    if (gl_.glGetIntegerv != nullptr) gl_.glGetIntegerv(binding, &name);
    buffer = name > 0 ? static_cast<uint32_t>(name) : 0u;
    return true;
}

}
