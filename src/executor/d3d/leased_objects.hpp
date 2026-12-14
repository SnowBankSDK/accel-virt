#ifndef AV_EXECUTOR_D3D_LEASED_OBJECTS_HPP
#define AV_EXECUTOR_D3D_LEASED_OBJECTS_HPP

#include "core/support/keyed_slots.hpp"
#include "proto/submission/lease_record.hpp"

#include <stdint.h>

namespace av {

class BlockSource;
class SessionLease;

class LeasedObjects {
public:
    explicit LeasedObjects(BlockSource &blocks);
    LeasedObjects(BlockSource &blocks, LeaseRecord::Kind kind);
    LeasedObjects(const LeasedObjects &) = delete;
    LeasedObjects &operator=(const LeasedObjects &) = delete;

    void     draw_from(SessionLease *lease);
    void     charge(uint64_t bytes);
    void     assign(uint32_t id);
    void     recharge(uint32_t id, uint64_t bytes);
    void     settle();
    void     release(uint32_t id);
    uint64_t charged(uint32_t id) const;
    uint32_t count() const;

    bool invariants_hold() const;

private:
    uint64_t covered(uint64_t wanted) const;
    void     restore(uint64_t bytes);

    KeyedSlots<uint32_t, uint64_t> charges_;
    SessionLease                  *lease_;
    LeaseRecord::Kind              kind_;
    uint64_t                       drawn_;
    uint64_t                       owed_;
    uint64_t                       pending_;
};

}

#endif
