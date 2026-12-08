#ifndef AV_CL_MEMORY_CLAIM_HPP
#define AV_CL_MEMORY_CLAIM_HPP

#include <stdint.h>

namespace av {

class ClDeviceMemory;

// The ledger claim of one memory object, lent to the host driver as the user data of the object's destructor
// callback: the claim goes back when the driver really frees the memory, however long it keeps the object past the
// guest's last release, and the record serves another object only once that callback has run. A session that ends
// takes the claim away (0 gives back nothing) while the driver still holds the record.
class ClMemoryClaim {
public:
    ClMemoryClaim();

    void                   bind(ClDeviceMemory &owner);
    void                   lend(uint64_t claimed);
    [[nodiscard]] uint64_t retire();
    [[nodiscard]] uint64_t take_back();
    bool                   lent() const;
    uint64_t               claimed() const;

    void destroyed();

    bool invariants_hold() const;

private:
    ClDeviceMemory *owner_;
    uint64_t        claimed_;
    bool            lent_;
};

}

#endif
