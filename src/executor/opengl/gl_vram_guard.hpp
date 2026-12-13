#ifndef AV_GL_VRAM_GUARD_HPP
#define AV_GL_VRAM_GUARD_HPP

#include "executor/opengl/gl_group_books.hpp"
#include "executor/opengl/gl_pending_charges.hpp"
#include "executor/opengl/gl_vram_books.hpp"
#include "proto/generated/opengl/gl_real_dispatch.h"

#include <stdint.h>

namespace av {

class BlockSource;
class GlBufferBindings;
class GlErrorQueue;
class GlStoreBook;
class GlTextureTargets;
class ByteLedger;
class SessionLease;

class GlVramGuard {
public:
    GlVramGuard(BlockSource &blocks, glproto::RealGl &gl, GlBufferBindings &bindings, GlErrorQueue &errors,
                GlTextureTargets &targets, GlStoreBook &stores);
    GlVramGuard(const GlVramGuard &) = delete;
    GlVramGuard &operator=(const GlVramGuard &) = delete;

    void bind(ByteLedger *vram, ByteLedger *host);
    void install();
    void join(GlGroupBooks &group);
    void part();
    void abandon();

    bool admit(uint32_t command, const uint64_t *args);
    void settle();

    uint64_t held() const;
    uint64_t host_held() const;
    uint32_t objects();

    bool invariants_hold();

private:
    using Kind = GlVramBooks::Kind;
    enum class SparseHost { unasked, listed, absent };

    // One charged command's arguments, read through the layout the generator gave its command.
    class Call {
    public:
        Call(const glproto::VramLayout &layout, const uint64_t *args);

        glproto::VramAct act() const;
        bool             has(glproto::VramSlot slot) const;
        uint64_t         at(glproto::VramSlot slot, uint64_t absent) const;
        uint32_t         word(glproto::VramSlot slot) const;
        int64_t          signed_at(glproto::VramSlot slot, int64_t absent) const;

    private:
        const glproto::VramLayout &layout_;
        const uint64_t            *args_;
    };

    [[nodiscard]] bool book(const Call &call, uint32_t buffer_name);
    [[nodiscard]] bool store_name(const Call &call, uint32_t &name);
    [[nodiscard]] bool note_store(const Call &call, uint32_t name);
    [[nodiscard]] bool buffer_bytes(uint32_t name, uint64_t size, bool resident);
    [[nodiscard]] bool refuse();
    uint32_t           bound(uint32_t binding);
    uint32_t           bound_on(uint32_t unit, uint32_t binding);
    uint32_t           texture(const Call &call, uint32_t binding);
    bool               texture_state(const Call &call, uint32_t name, uint32_t target, uint32_t pname, GLint &value);
    bool               level_state(const Call &call, uint32_t name, uint32_t target, uint32_t level, uint32_t pname,
                                   GLint &value);
    bool               sparse(const Call &call, uint32_t name, uint32_t target);
    bool               host_lists_sparse();
    bool               buffer(const Call &call, uint32_t name, bool resident);
    bool               level_image(const Call &call, uint32_t binding, uint32_t &name, uint32_t &slot);
    bool               image(const Call &call);
    bool               storage(const Call &call);
    bool               compressed(const Call &call);
    bool               renderbuffer(const Call &call);
    bool               commitment(const Call &call);
    bool               mipmaps(const Call &call);
    bool               derived_levels(const Call &call, uint32_t name, uint32_t target, uint32_t base, uint32_t top);
    void               forget(const Call &call, Kind kind);

    glproto::RealGl &gl_;
    GlBufferBindings &bindings_;
    GlErrorQueue    &errors_;
    GlTextureTargets &targets_;
    GlStoreBook      &stores_;
    GlVramBooks      own_;
    GlGroupBooks     solo_;
    GlGroupBooks    *group_;
    GlVramBooks     *books_;
    GlPendingCharges pending_;
    ByteLedger      *vram_;
    ByteLedger      *host_;
    SparseHost       sparse_host_;
};

}

#endif
