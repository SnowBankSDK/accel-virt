#ifndef AV_ICD_SPARE_MEMORY_HPP
#define AV_ICD_SPARE_MEMORY_HPP

#include <stdint.h>

namespace av {
class HostAllocation;
}

namespace av::icd {

// Host-visible memory an application freed, kept open for its next allocation of the same size and type. Opening such
// memory is a kernel call and five host driver calls, over a millisecond on some hosts, and applications that stream
// through a buffer a frame allocate and free one every frame. Only memory asked for with nothing chained is kept.
class SpareMemory {
public:
    static constexpr uint32_t most = 8u;
    static constexpr uint64_t most_of_one = uint64_t{32u} << 20u;
    static constexpr uint64_t most_bytes = uint64_t{64u} << 20u;
    static constexpr uint32_t remembered = 16u;

    SpareMemory();
    SpareMemory(const SpareMemory &) = delete;
    SpareMemory &operator=(const SpareMemory &) = delete;

    void            handed_out(uint64_t handle, uint32_t type);
    void            forget(uint64_t handle);
    bool            keeps(uint64_t handle, uint64_t bytes) const;
    bool            fits(uint64_t bytes) const;
    bool            holds(const HostAllocation &block) const;
    void            keep(HostAllocation &block, uint64_t handle, uint64_t bytes);
    HostAllocation *take(uint64_t bytes, uint32_t type);
    HostAllocation *oldest();
    void            clear();

    uint32_t count() const;
    uint64_t bytes() const;
    bool     invariants_hold() const;

private:
    struct Plain {
        uint64_t handle_;
        uint32_t type_;
    };

    struct Spare {
        HostAllocation *block_;
        uint64_t        bytes_;
        uint32_t        type_;
    };

    const Plain    *plain_of(uint64_t handle) const;
    HostAllocation *remove(uint32_t at);

    Plain    plain_[remembered];
    uint32_t next_plain_;
    Spare    spares_[most];
    uint32_t count_;
    uint64_t bytes_;
};

}

#endif
