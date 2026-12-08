#ifndef AV_HOST_SVM_RANGES_HPP
#define AV_HOST_SVM_RANGES_HPP

#include "core/support/growable_array.hpp"
#include "core/support/status.hpp"
#include "core/trace/function_scope.hpp"

#include <stdint.h>

namespace av {

class BlockSource;
struct HostSvmRangesProbe;

// Host address ranges the executor answered, each with its owner and how many answers it holds. One address may
// start ranges of several owners - a buffer and a sub-buffer of it mapped at the same address, say - and each is
// kept and let go on its own, so an owner is named wherever a range is ended.
class HostSvmRanges {
public:
    explicit HostSvmRanges(BlockSource &blocks);
    HostSvmRanges(const HostSvmRanges &) = delete;
    HostSvmRanges &operator=(const HostSvmRanges &) = delete;

    [[nodiscard]] Status make_room();
    [[nodiscard]] Status remember(void *base, uint64_t bytes, uint64_t owner);
    [[nodiscard]] Status share(void *base, uint64_t bytes, uint64_t owner);
    uint32_t             forget_owned(uint64_t owner);
    bool                 forget(void *base, uint64_t owner);
    void                 forget_all();

    void *resolve(uint64_t address, uint64_t bytes) const;
    void *base_of(uint64_t address) const;
    bool  starts(const void *base, uint64_t owner) const;
    template <typename Visitor>
    void     for_each_owner(uint64_t address, uint64_t bytes, Visitor visit) const;
    uint32_t count() const;

    bool invariants_hold() const;

private:
    friend struct HostSvmRangesProbe;

    struct Range {
        bool holds(uint64_t address, uint64_t bytes) const;

        uint64_t base_;
        uint64_t size_;
        uint64_t owner_;
        uint32_t holds_;
    };

    static constexpr uint32_t no_range = 0xFFFFFFFFu;

    uint32_t     above(uint64_t address) const;
    uint32_t     index_of(uint64_t address, uint64_t owner) const;
    const Range *holding(uint64_t address, uint64_t bytes) const;

    GrowableArray<Range> ranges_;
    uint64_t             widest_;
};

// Every owner whose range holds [address, address + bytes), once each: ranges overlap where one owner's memory is
// inside another's, and a range never reaches further below an address than the widest one.
template <typename Visitor>
void HostSvmRanges::for_each_owner(uint64_t address, uint64_t bytes, Visitor visit) const
{
    AV_SCOPE("HostSvmRanges::for_each_owner");
    if (address == 0u || bytes > ~uint64_t{0} - address) return;
    for (uint32_t index = above(address); index != 0u; index--) {
        const Range &range = ranges_.at(index - 1u);
        if (address - range.base_ >= widest_) break;
        if (range.holds(address, bytes)) visit(range.owner_);
    }
}

}

#endif
