#ifndef AV_GL_RESERVED_BUFFERS_HPP
#define AV_GL_RESERVED_BUFFERS_HPP

#include "core/support/status.hpp"
#include "device/shim/posix_lock.hpp"

#include <stdint.h>

namespace av {

// The buffer names the executor made in one share group. Its own buffers share the guest's name space, so a guest
// delete must pass through here and leave these alone, and a name is made and reserved under the same hold, so no
// guest delete on another thread lands between the two.
class GlReservedBuffers {
public:
    static constexpr uint32_t capacity = 512u;

    class Hold {
    public:
        explicit Hold(GlReservedBuffers &table);
        ~Hold();
        Hold(const Hold &) = delete;
        Hold &operator=(const Hold &) = delete;

        [[nodiscard]] Status reserve(const void *owner, uint32_t name);
        bool                 release(const void *owner, uint32_t name);
        bool                 reserved(uint32_t name) const;

    private:
        GlReservedBuffers &table_;
    };

    GlReservedBuffers();
    GlReservedBuffers(const GlReservedBuffers &) = delete;
    GlReservedBuffers &operator=(const GlReservedBuffers &) = delete;

    void     release_all(const void *owner);
    uint32_t count();

    bool invariants_hold();

private:
    struct Entry {
        const void *owner_;
        uint32_t    name_;
    };

    uint32_t find(uint32_t name) const;
    void     remove(uint32_t at);

    PosixLock lock_;
    Entry     entries_[capacity];
    uint32_t  count_;
};

}

#endif
