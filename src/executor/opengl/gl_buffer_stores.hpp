#ifndef AV_GL_BUFFER_STORES_HPP
#define AV_GL_BUFFER_STORES_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"
#include "device/shim/posix_lock.hpp"

#include <stdint.h>

namespace av {

class BlockSource;

// The store each buffer of one share group holds, as the application made it. The host's GL holds a store the host
// shaped (glBufferStorage with the dynamic storage the ICD's own writes need, the pages of a pin or a slice under a
// memory object), so what a context reads of a buffer, and whether the buffer takes its sub-data, is answered from the
// store call the GL took: its kind, the flags the application gave and its size (GL 4.6 6.2, EXT_external_objects,
// AMD_pinned_memory). Room for one more row per member context is kept ahead, since a context has one store call open
// at a time (GlStoreBook): a call finds its room without the lock, the room is made again when a member joins or a new
// row takes it, a call is refused before it runs only when the room cannot be made, and a store the GL takes is always
// recorded.
class GlBufferStores {
public:
    // A slice is a glBufferStorage the ICD placed over a memory object's pages, which keeps the application's flags.
    // None is no store: what a store replaces on a buffer that had none.
    enum class Kind : uint32_t { none = 0u, data = 1u, storage = 2u, memory = 3u, pinned = 4u, slice = 5u };
    // GL 4.6 Table 6.3: the flags glBufferData's storage has, which a pin's has too (AMD_pinned_memory).
    enum : uint32_t { data_flags = 0x0103u };

    struct Store {
        Kind     kind_;
        uint32_t flags_;
        uint64_t size_;
    };

    explicit GlBufferStores(BlockSource &blocks);
    GlBufferStores(const GlBufferStores &) = delete;
    GlBufferStores &operator=(const GlBufferStores &) = delete;

    void enter();
    void leave();

    [[nodiscard]] Status room();
    Kind                 keep(uint32_t buffer, const Store &store);
    bool                 find(uint32_t buffer, Store &store);
    void                 forget(int32_t count, const uint32_t *buffers);
    uint32_t             count();

    bool invariants_hold();

private:
    friend struct GlBufferStoresProbe;

    void spare_locked();

    PosixLock                   lock_;
    KeyedSlots<uint32_t, Store> stores_;
    uint32_t                    members_;
    bool                        room_;
};

}

#endif
