#ifndef AV_GL_TEXTURE_TARGETS_HPP
#define AV_GL_TEXTURE_TARGETS_HPP

#include "proto/generated/opengl/gl_real_dispatch.h"

#include <stdint.h>

namespace av {

class GlErrorQueue;

// Answers which target a texture name has from the driver, when it is asked: texture names belong to the share
// group, so whatever one context remembered of a name goes stale when a sibling deletes and remakes it.
class GlTextureTargets {
public:
    GlTextureTargets(const glproto::RealGl &gl, GlErrorQueue &errors);
    GlTextureTargets(const GlTextureTargets &) = delete;
    GlTextureTargets &operator=(const GlTextureTargets &) = delete;

    uint32_t target_of(uint32_t texture);

private:
    bool     asked(uint32_t texture, uint32_t &target);
    uint32_t probed(uint32_t texture);
    bool     binds_to(uint32_t texture, uint32_t target);
    uint32_t drained();

    const glproto::RealGl &gl_;
    GlErrorQueue          &errors_;
};

}

#endif
