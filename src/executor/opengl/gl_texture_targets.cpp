#include "executor/opengl/gl_texture_targets.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opengl/gl_error_queue.hpp"
#include "executor/opengl/gl_texture_shape.hpp"

namespace av {

namespace {

constexpr GLenum   gl_texture_target = 0x1006u;
constexpr uint32_t gl_invalid_enum = 0x0500u;
constexpr uint32_t texture_targets[] = {0x0DE0u, 0x0DE1u, 0x806Fu, 0x8C18u, 0x8C1Au,
                                        0x84F5u, 0x8513u, 0x9009u, 0x9100u, 0x9102u};

}

GlTextureTargets::GlTextureTargets(const glproto::RealGl &gl, GlErrorQueue &errors) : gl_(gl), errors_(errors)
{
    AV_SCOPE("GlTextureTargets::GlTextureTargets");
}

uint32_t GlTextureTargets::target_of(uint32_t texture)
{
    AV_SCOPE("GlTextureTargets::target_of");
    if (texture == 0u) return 0u;
    uint32_t target = 0u;
    return asked(texture, target) ? target : probed(texture);
}

// A driver that refuses the name (no texture, or one never bound) has answered that it has no target; only a driver
// that refuses the query itself, as Mesa does in a compatibility profile, is asked again by binding.
bool GlTextureTargets::asked(uint32_t texture, uint32_t &target)
{
    AV_SCOPE("GlTextureTargets::asked");
    target = 0u;
    if (gl_.glGetTextureParameteriv == nullptr) return false;
    errors_.collect();
    GLint answer = 0;
    gl_.glGetTextureParameteriv(texture, gl_texture_target, &answer);
    const uint32_t error = drained();
    if (error == gl_invalid_enum) return false;
    if (error == 0u && answer > 0) target = static_cast<uint32_t>(answer);
    return true;
}

uint32_t GlTextureTargets::probed(uint32_t texture)
{
    AV_SCOPE("GlTextureTargets::probed");
    if (gl_.glIsTexture == nullptr || gl_.glBindTexture == nullptr || gl_.glGetIntegerv == nullptr) return 0u;
    if (gl_.glIsTexture(texture) == 0u) return 0u;
    for (const uint32_t target : texture_targets)
        if (binds_to(texture, target)) return target;
    return 0u;
}

bool GlTextureTargets::binds_to(uint32_t texture, uint32_t target)
{
    AV_SCOPE("GlTextureTargets::binds_to");
    errors_.collect();
    GLint previous = 0;
    gl_.glGetIntegerv(GlTextureShape(target, 0u, 1, 1, 1, 1, 1).binding(), &previous);
    gl_.glBindTexture(target, texture);
    if (drained() != 0u) return false;
    gl_.glBindTexture(target, static_cast<GLuint>(previous));
    static_cast<void>(drained());
    return true;
}

// The executor's own queries raise errors the guest never made, so they are taken off the context and dropped.
uint32_t GlTextureTargets::drained()
{
    AV_SCOPE("GlTextureTargets::drained");
    const uint32_t first = errors_.take();
    for (uint32_t flag = 1u; first != 0u && flag < GlErrorQueue::most_collected && errors_.take() != 0u; flag++) {
    }
    return first;
}

}
