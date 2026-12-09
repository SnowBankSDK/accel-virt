#ifndef AV_CL_SOURCE_HOLDS_HPP
#define AV_CL_SOURCE_HOLDS_HPP

#include "executor/opencl/cl_callback_owner.hpp"
#include "executor/opencl/cl_lent_records.hpp"

#include <CL/cl.h>

#include <stdint.h>

namespace av {

class BlockSource;
class SourceMemory;

// The guest memory host buffers made over it read: each buffer holds its memory until the host driver frees the buffer
// (its destructor callback), through a ClLentRecord. A buffer the driver still holds when this ends keeps its memory
// held for good, as no callback may let it go.
class ClSourceHolds final : public ClCallbackOwner {
public:
    explicit ClSourceHolds(BlockSource &blocks);
    ClSourceHolds(const ClSourceHolds &) = delete;
    ClSourceHolds &operator=(const ClSourceHolds &) = delete;

    [[nodiscard]] cl_int hold(cl_mem buffer, SourceMemory &memory);
    void                 returned(uint64_t held) override;

    uint32_t held() const;

    bool invariants_hold() const;

private:
    ClLentRecords holds_;
};

}

#endif
