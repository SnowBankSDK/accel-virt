#ifndef AV_CL_DEVICE_MEMORY_HPP
#define AV_CL_DEVICE_MEMORY_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/object_storage.hpp"
#include "executor/opencl/cl_memory_claim.hpp"
#include "executor/vram_account.hpp"

#include <CL/cl.h>

#include <stdint.h>

namespace av {

class BlockSource;
class ByteLedger;
class ClFreedMemory;
class SessionLease;

// What the guest's memory objects hold against the card's and the VM's host RAM budgets. A memory object's claim is
// given back when the host driver frees it (its destructor callback), not when the guest lets go of it: the driver
// may keep it alive for queued commands, sub-buffers or kernel arguments, and how many references it reports is
// its own business. SVM has no such callback and is given back at clSVMFree. A staging buffer the executor makes to
// carry a guest's bytes behind the guest's waits is the guest's memory too: it is claimed the same way, and given back
// when the driver frees it after the copy has run. The driver may run a destructor callback on a thread of its own after
// this object is gone, so its end takes every claim away, waits out a callback already giving one back, and keeps the
// records the driver still holds for good; what it still holds then stays charged, as no one is left to give it back.

class ClDeviceMemory {
public:
    explicit ClDeviceMemory(BlockSource &blocks);
    ~ClDeviceMemory();
    ClDeviceMemory(const ClDeviceMemory &) = delete;
    ClDeviceMemory &operator=(const ClDeviceMemory &) = delete;

    static constexpr uint64_t host_bit = 1ull << 63;

    void bind(ByteLedger *vram, ByteLedger *host);
    void share(ClFreedMemory *freed);

    [[nodiscard]] cl_int claim(cl_mem_flags flags, uint64_t bytes, uint64_t &claimed);
    [[nodiscard]] bool   keep(cl_mem memory, uint64_t claimed);
    [[nodiscard]] cl_mem staged_copy(cl_context context, size_t bytes, const void *source, cl_int &status);
    [[nodiscard]] cl_mem staged_image(cl_context context, const cl_image_format &format, const cl_image_desc &desc,
                                      const void *source, cl_int &status);
    [[nodiscard]] bool   keep_svm(const void *address, uint64_t claimed);
    void                 unclaim(uint64_t claimed);
    uint64_t             forget_svm(const void *address);
    void                 destroyed(uint64_t claimed);
    uint64_t             clear();
    void                 abandon();

    uint64_t held() const;
    uint64_t host_held() const;
    uint64_t cap() const;
    uint64_t advertised() const;
    bool     bound() const;
    uint64_t free_bytes() const;
    uint32_t objects() const;

    bool invariants_hold() const;

private:
    cl_mem         staged(cl_mem made, uint64_t claimed, cl_int &status);
    ClMemoryClaim *lend(uint64_t claimed);
    void           retire_records();
    bool           lends() const;

    VramAccount                                        account_;
    VramAccount                                        host_;
    KeyedSlots<uint64_t, uint64_t>                     sizes_;
    ObjectStorage<KeyedSlots<uint32_t, ClMemoryClaim>> claims_;
    uint32_t                                           cursor_;
    ClFreedMemory                                     *freed_;
};

}

#endif
