#ifndef AV_CLICD_SVM_TABLE_HPP
#define AV_CLICD_SVM_TABLE_HPP

#include "core/support/growable_array.hpp"
#include "core/support/keyed_slots.hpp"
#include "icd/opencl/svm_allocation.hpp"

#include <stddef.h>
#include <stdint.h>

namespace av {
class BlockSource;
class StateWriter;
class ThreadLock;
}

namespace av::clicd {

struct SvmTableProbe;

class SvmTable {
public:
    enum class Reach : uint8_t { outside, inside, beyond };

    SvmTable(BlockSource &memory, ThreadLock &lock);
    ~SvmTable();
    SvmTable(const SvmTable &) = delete;
    SvmTable &operator=(const SvmTable &) = delete;

    static constexpr size_t minimum_alignment = 128u;

    void *take(uint64_t host_base, size_t bytes, size_t alignment = 0u);
    uint64_t give_back(const void *mirror);
    void     give_back_all();

    uint64_t host_address_of(const void *address) const;
    Reach    reach(const void *address, size_t bytes, uint64_t &host) const;
    void     note_device_write(const void *address);
    bool     take_device_write(const void *address);
    void     note_mapped(const void *address, uint64_t bytes, bool writes);
    bool     take_region(const void *address, uint64_t &bytes, bool &writes);
    bool     unmapped(const void *address);

    uint32_t live() const;
    void     report(StateWriter &writer) const;

    bool invariants_hold() const;

private:
    friend struct SvmTableProbe;

    uint64_t key_of(const void *address) const;
    uint32_t row_below(uint64_t key) const;
    SvmAllocation       *covering(const void *address);
    const SvmAllocation *covering(const void *address) const;
    uint64_t             offset_in(const SvmAllocation &allocation, const void *address) const;
    void                 give_back_all_locked();

    BlockSource                         &memory_;
    ThreadLock                          &lock_;
    KeyedSlots<uint64_t, SvmAllocation>  allocations_;
    GrowableArray<uint64_t>              bases_;
};

}

#endif
