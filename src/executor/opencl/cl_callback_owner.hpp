#ifndef AV_CL_CALLBACK_OWNER_HPP
#define AV_CL_CALLBACK_OWNER_HPP

#include <stdint.h>

namespace av {

// What a record the host OpenCL driver holds for a later callback gives back to when the callback runs: a claim to
// its device memory, a generation to its event signals, a hold to the guest memory a buffer reads.
class ClCallbackOwner {
public:
    ClCallbackOwner(const ClCallbackOwner &) = delete;
    ClCallbackOwner &operator=(const ClCallbackOwner &) = delete;

    virtual void returned(uint64_t carried) = 0;

protected:
    ClCallbackOwner() = default;
    ~ClCallbackOwner() = default;
};

}

#endif
