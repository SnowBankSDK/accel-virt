#ifndef AV_GL_VRAM_BOOKS_HPP
#define AV_GL_VRAM_BOOKS_HPP

#include "core/support/keyed_slots.hpp"
#include "device/shim/posix_lock.hpp"
#include "executor/vram_account.hpp"

#include <stdint.h>

namespace av {

class BlockSource;
class ByteLedger;

// What the GL objects of one share group cost, by object. The objects belong to the share group, not to the context
// that made them, so the charges stay until the group's last context leaves: one context shutting down refunds
// nothing its siblings still keep alive, and a sibling's delete refunds what another context charged.
class GlVramBooks {
public:
    enum class Kind : uint64_t { buffer = 1u, texture = 2u, renderbuffer = 3u, host_buffer = 4u, commitment = 5u };

    static constexpr uint32_t most_rows = 1u << 20u;

    explicit GlVramBooks(BlockSource &blocks);
    GlVramBooks(const GlVramBooks &) = delete;
    GlVramBooks &operator=(const GlVramBooks &) = delete;

    [[nodiscard]] bool enter(ByteLedger *vram, ByteLedger *host);
    void               leave();
    void               abandon();

    [[nodiscard]] bool charge(Kind kind, uint32_t name, uint32_t slot, uint64_t bytes);
    [[nodiscard]] bool raise(Kind kind, uint32_t name, uint32_t slot, uint64_t bytes, uint64_t &before);
    uint64_t           row(Kind kind, uint32_t name, uint32_t slot);
    void               forget(Kind kind, uint64_t count, const uint32_t *names);

    bool texel_of(uint32_t name, uint64_t &bytes);
    void make_sparse(uint32_t name, uint64_t texel_bytes);
    void make_dense(uint32_t name);

    uint64_t held() const;
    uint64_t host_held() const;
    uint32_t objects();
    uint32_t members();

    bool invariants_hold();

private:
    VramAccount       &account_for(Kind kind);
    [[nodiscard]] bool set_row(Kind kind, uint64_t key, uint64_t bytes);
    void               close_books();

    PosixLock                      lock_;
    VramAccount                    vram_;
    VramAccount                    host_;
    KeyedSlots<uint64_t, uint64_t> sizes_;
    KeyedSlots<uint64_t, uint64_t> sparse_;
    uint32_t                       members_;
    bool                           abandoned_;
};

}

#endif
