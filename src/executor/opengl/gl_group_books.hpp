#ifndef AV_GL_GROUP_BOOKS_HPP
#define AV_GL_GROUP_BOOKS_HPP

#include "device/shim/posix_lock.hpp"
#include "executor/opengl/gl_pinned_pages.hpp"
#include "executor/opengl/gl_vram_books.hpp"

#include <stdint.h>

namespace av {

class ByteLedger;

// Every books the contexts of one share group charge: the group's, which each member drawing on its ledgers shares,
// and the own books of each member drawing on other ledgers. A GL object is the group's whichever context charged it
// (GL 4.6 chapter 5), so what it was charged is read from, and given back by, the books it was charged to, whoever deletes,
// replaces or decommits it: a row is held by one books, and a row kept in one gives back the same row held in another.
class GlGroupBooks {
public:
    static constexpr uint32_t most_members = GlPinnedPages::most_members;

    explicit GlGroupBooks(GlVramBooks &shared);
    GlGroupBooks(const GlGroupBooks &) = delete;
    GlGroupBooks &operator=(const GlGroupBooks &) = delete;

    GlVramBooks &join(GlVramBooks &own, ByteLedger *vram, ByteLedger *host);
    void         part(GlVramBooks &books);
    void         abandon(GlVramBooks &books);

    void     keep(GlVramBooks &holder, GlVramBooks::Kind kind, uint32_t name, uint32_t slot, uint64_t bytes);
    void     forget(GlVramBooks::Kind kind, uint64_t count, const uint32_t *names);
    void     forget_except(const GlVramBooks &holder, GlVramBooks::Kind kind, uint32_t name);
    uint64_t row(GlVramBooks::Kind kind, uint32_t name, uint32_t slot);
    bool     texel_of(uint32_t name, uint64_t &bytes);
    uint32_t books();

    bool invariants_hold();

private:
    void drop(const GlVramBooks &books);

    PosixLock    lock_;
    GlVramBooks &shared_;
    GlVramBooks *others_[most_members];
    uint32_t     count_;
};

}

#endif
