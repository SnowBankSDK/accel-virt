#ifndef AV_GL_BUFFER_BINDINGS_HPP
#define AV_GL_BUFFER_BINDINGS_HPP

#include "proto/generated/opengl/gl_real_dispatch.h"

#include <stdint.h>

namespace av {

class GlBufferBindings {
public:
    explicit GlBufferBindings(const glproto::RealGl &gl);
    GlBufferBindings(const GlBufferBindings &) = delete;
    GlBufferBindings &operator=(const GlBufferBindings &) = delete;

    [[nodiscard]] bool bound(uint32_t target, uint32_t &buffer) const;

private:
    const glproto::RealGl &gl_;
};

}

#endif
