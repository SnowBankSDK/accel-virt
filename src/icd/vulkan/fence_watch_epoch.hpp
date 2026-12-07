#ifndef AV_ICD_FENCE_WATCH_EPOCH_HPP
#define AV_ICD_FENCE_WATCH_EPOCH_HPP

#include <stdint.h>

namespace av::icd {

// The host cancels every fence watch of a connection when a fence of it is reset or destroyed, or its device is.
// A wait that armed a watch compares the epoch it armed at with the current one to know its watch may be gone.
class FenceWatchEpoch {
public:
    FenceWatchEpoch();
    FenceWatchEpoch(const FenceWatchEpoch &) = delete;
    FenceWatchEpoch &operator=(const FenceWatchEpoch &) = delete;

    void               enter();
    void               leave();
    uint64_t           current() const;
    [[nodiscard]] bool cancel();

    bool invariants_hold() const;

private:
    uint64_t epoch_;
    uint32_t waiters_;
};

}

#endif
