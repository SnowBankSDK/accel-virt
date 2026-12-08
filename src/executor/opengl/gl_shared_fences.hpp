#ifndef AV_GL_SHARED_FENCES_HPP
#define AV_GL_SHARED_FENCES_HPP

#include "device/shim/posix_lock.hpp"

#include <stdint.h>

namespace av {

// The GLsyncs of a share group that sibling contexts may wait on. A sibling borrows a sync for the one command that
// waits on it; the owner that withdraws a borrowed sync leaves its deletion to the last borrower, so no thread hands
// the driver a sync another thread already deleted.
class GlSharedFences {
public:
    static constexpr uint32_t most_fences = 512u;
    static constexpr uint64_t await_nanoseconds = 50000000u;

    GlSharedFences();
    GlSharedFences(const GlSharedFences &) = delete;
    GlSharedFences &operator=(const GlSharedFences &) = delete;

    void               publish(uint64_t token, void *fence);
    [[nodiscard]] bool withdraw(void *fence);
    void              *borrow(uint64_t token, uint64_t nanoseconds);
    [[nodiscard]] bool give_back(void *fence);

    uint32_t count();

    bool invariants_hold();

private:
    struct Entry {
        uint64_t token_;
        void    *fence_;
        uint32_t borrowers_;
    };

    void *lend(uint64_t token);
    void  empty(Entry &entry);

    PosixLock lock_;
    Entry     entries_[most_fences];
    uint32_t  next_;
    uint32_t  count_;
};

}

#endif
