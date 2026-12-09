#ifndef AV_GL_STORE_BOOK_HPP
#define AV_GL_STORE_BOOK_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"
#include "executor/opengl/gl_buffer_stores.hpp"

#include <stdint.h>

namespace av {

class BlockSource;
class GlGroupBooks;
class GlPinnedPages;
class GlVramBooks;
class SourceMemory;

// What one context's store calls leave in its share group's stores, by the GL's verdict on each: a store the GL takes
// is the group's (GlBufferStores), and a refusal is kept here, since the guest asks its own context whether the last
// store it sent on a buffer was taken (a refused call has no effect, GL 4.6 2.3.1) while another context's store may
// have made the storage the group holds. One call is open at a time: the one the driver is about to judge. A store that
// replaces a pin ends it in the group's pinned pages, as deleting the buffer does (AMD_pinned_memory). What the books
// charge for a buffer is its store's: the store a kept call replaces gives its charge back to whichever of the group's
// books it was charged to (charge_to names the group's books and the ones the context charges).
class GlStoreBook {
public:
    explicit GlStoreBook(BlockSource &blocks);
    GlStoreBook(const GlStoreBook &) = delete;
    GlStoreBook &operator=(const GlStoreBook &) = delete;

    void join(GlBufferStores &group, GlPinnedPages *pins);
    void part();
    void charge_to(GlGroupBooks &group, GlVramBooks &books);

    [[nodiscard]] Status open(uint32_t buffer, const GlBufferStores::Store &store);
    void                 settle(uint32_t verdict);
    void                 drop();
    bool                 pending() const;
    bool                 answer(uint32_t buffer, GlBufferStores::Store &store, bool &refused);
    bool                 holds(uint32_t buffer);
    bool                 made(uint32_t &buffer) const;
    [[nodiscard]] Status room_for_pin();
    void                 keep_pin(SourceMemory &pages);
    void                 forget(int32_t count, const uint32_t *buffers);

    bool invariants_hold();

private:
    void leave();
    void note_refusal();

    GlBufferStores                own_;
    GlBufferStores               *stores_;
    GlPinnedPages                *pins_;
    GlGroupBooks                 *group_;
    GlVramBooks                  *books_;
    KeyedSlots<uint32_t, uint8_t> refused_;
    GlBufferStores::Store         store_;
    uint32_t                      buffer_;
    uint32_t                      made_;
    bool                          open_;
    bool                          spare_;
};

}

#endif
