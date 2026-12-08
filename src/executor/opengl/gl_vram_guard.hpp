#ifndef AV_GL_VRAM_GUARD_HPP
#define AV_GL_VRAM_GUARD_HPP

#include "executor/opengl/gl_vram_books.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"

#include <stdint.h>

namespace av {

class BlockSource;
class GlBufferBindings;
class GlErrorQueue;
class GlTextureTargets;
class ByteLedger;
class SessionLease;

class GlVramGuard {
public:
    GlVramGuard(BlockSource &blocks, glproto::RealGl &gl, const GlBufferBindings &bindings, GlErrorQueue &errors,
                GlTextureTargets &targets);
    GlVramGuard(const GlVramGuard &) = delete;
    GlVramGuard &operator=(const GlVramGuard &) = delete;

    void bind(ByteLedger *vram, ByteLedger *host);
    void install();
    void join(GlVramBooks &group);
    void part();
    void abandon();

    bool admit(uint32_t command, const uint64_t *args);

    uint64_t held() const;
    uint64_t host_held() const;
    uint32_t objects();

    bool invariants_hold();

private:
    using Kind = GlVramBooks::Kind;

    [[nodiscard]] bool buffer_bytes(uint32_t name, uint64_t size, bool resident);
    [[nodiscard]] bool refuse();
    uint32_t           bound(uint32_t binding);
    bool               buffer_target(uint32_t target, uint64_t size, bool resident);
    bool               buffer_named(uint32_t name, uint64_t size, bool resident);
    bool               image(uint32_t target, uint32_t level, uint32_t format, uint64_t width, uint64_t height,
                             uint64_t depth, uint64_t samples);
    bool               storage(uint32_t texture, uint32_t target, uint64_t levels, uint32_t format, uint64_t width,
                               uint64_t height, uint64_t depth, uint64_t samples);
    bool               named_storage(uint32_t texture, uint64_t levels, uint32_t format, uint64_t width,
                                     uint64_t height, uint64_t depth, uint64_t samples);
    bool               compressed(uint32_t target, uint32_t level, int64_t bytes);
    bool               renderbuffer(uint32_t name, uint32_t format, uint64_t width, uint64_t height,
                                    uint64_t samples);
    void               sparse_parameter(uint32_t texture, uint32_t target, uint32_t pname, int64_t value);
    bool               commitment(uint32_t texture, uint32_t target, uint32_t level, uint64_t width, uint64_t height,
                                  uint64_t depth, bool commit);

    glproto::RealGl &gl_;
    const GlBufferBindings &bindings_;
    GlErrorQueue    &errors_;
    GlTextureTargets &targets_;
    GlVramBooks      own_;
    GlVramBooks     *books_;
    ByteLedger      *vram_;
    ByteLedger      *host_;
};

}

#endif
