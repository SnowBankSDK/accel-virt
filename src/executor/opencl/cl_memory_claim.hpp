#ifndef AV_CL_MEMORY_CLAIM_HPP
#define AV_CL_MEMORY_CLAIM_HPP

#include <stdint.h>

namespace av {

class ClDeviceMemory;

// The ledger claim of one memory object, lent to the host driver as the user data of the object's destructor
// callback: the claim goes back when the driver really frees the memory, however long it keeps the object past the
// guest's last release, and the record serves another object only once that callback has run. A session that ends
// takes the claim away (0 gives back nothing) while the driver still holds the record. The driver may run the callback
// on a thread of its own at any time, so the callback is inside its owner only from before it takes the claim until it
// has given the claim back, and an owner that takes every claim away and settles each record is never reached again.
class ClMemoryClaim {
public:
    ClMemoryClaim();

    void                   bind(ClDeviceMemory &owner);
    void                   lend(uint64_t claimed);
    [[nodiscard]] uint64_t retire();
    [[nodiscard]] uint64_t take_back();
    void                   settle() const;
    bool                   lent() const;
    uint64_t               claimed() const;

    void destroyed();

    bool invariants_hold() const;

private:
    static constexpr uint32_t lent_to_driver = 1u;
    static constexpr uint32_t giving_back = 2u;

    ClDeviceMemory *owner_;
    uint64_t        claimed_;
    uint32_t        state_;
};

}

#endif
