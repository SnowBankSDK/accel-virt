#ifndef AV_ICD_GUEST_PRIVATE_DATA_HPP
#define AV_ICD_GUEST_PRIVATE_DATA_HPP

#include "core/support/object_pool.hpp"
#include "core/support/status.hpp"

#include <stdint.h>

namespace av {
class BlockSource;
}

namespace av::icd {

struct GuestPrivateDataProbe;

struct PrivateDatum {
    uint64_t device_;
    uint64_t slot_;
    uint64_t object_;
    uint64_t value_;
};

// Private data of objects the host never sees, such as swapchains, kept by the guest: the host could not name them.
class GuestPrivateData {
public:
    explicit GuestPrivateData(BlockSource &memory);
    GuestPrivateData(const GuestPrivateData &) = delete;
    GuestPrivateData &operator=(const GuestPrivateData &) = delete;

    [[nodiscard]] Status set(uint64_t device, uint64_t slot, uint64_t object, uint64_t value);
    uint64_t             get(uint64_t device, uint64_t slot, uint64_t object);
    void                 forget_slot(uint64_t device, uint64_t slot);
    void                 forget_object(uint64_t device, uint64_t object);
    void                 forget_device(uint64_t device);
    uint32_t             live() const;

    bool invariants_hold() const;

private:
    PrivateDatum *find(uint64_t device, uint64_t slot, uint64_t object);

    ObjectPool<PrivateDatum> data_;

    friend struct GuestPrivateDataProbe;
};

}

#endif
