#ifndef AV_GL_PRIVATE_BUFFERS_HPP
#define AV_GL_PRIVATE_BUFFERS_HPP

#include "executor/opengl/gl_reserved_buffers.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"

#include <stdint.h>

namespace av {

class GlSharedBuffer;

class GlPrivateBuffers {
public:
    static constexpr GLsizei deleted_at_once = 64;

    explicit GlPrivateBuffers(const glproto::RealGl &gl);
    GlPrivateBuffers(const GlPrivateBuffers &) = delete;
    GlPrivateBuffers &operator=(const GlPrivateBuffers &) = delete;

    void join(GlReservedBuffers &group);
    void part();

    [[nodiscard]] bool make(GLuint &name);
    [[nodiscard]] bool make_over(GlSharedBuffer &shared, int fd, uint64_t size, uint32_t &memory, uint32_t &buffer);
    void               destroy(GLuint name);
    void               destroy_over(GlSharedBuffer &shared, uint32_t memory, uint32_t buffer);
    void               forget(GLuint name);
    void               spare(GLsizei count, const GLuint *names);

    bool holds(GLuint name);

    bool invariants_hold();

private:
    const glproto::RealGl &gl_;
    GlReservedBuffers      own_;
    GlReservedBuffers     *table_;
};

}

#endif
