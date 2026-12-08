#include "executor/opencl/host_svm_ranges.hpp"

#include "core/support/sorted_search.hpp"
#include "core/trace/function_scope.hpp"

namespace av {

namespace {

uint64_t number_of(const void *base)
{
    AV_SCOPE("number_of");
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(base));
}

}

HostSvmRanges::HostSvmRanges(BlockSource &blocks) : ranges_(blocks, Pool::paged), widest_(0u)
{
    AV_SCOPE("HostSvmRanges::HostSvmRanges");
}

uint32_t HostSvmRanges::above(uint64_t address) const
{
    AV_SCOPE("HostSvmRanges::above");
    return SortedSearch<Range, &Range::base_>(ranges_).above(address);
}

// Ranges are ordered by base and, at one base, by owner.
uint32_t HostSvmRanges::index_of(uint64_t address, uint64_t owner) const
{
    AV_SCOPE("HostSvmRanges::index_of");
    for (uint32_t index = above(address); index != 0u && ranges_.at(index - 1u).base_ == address; index--)
        if (ranges_.at(index - 1u).owner_ == owner) return index - 1u;
    return no_range;
}

Status HostSvmRanges::make_room()
{
    AV_SCOPE("HostSvmRanges::make_room");
    return ranges_.reserve(ranges_.size() + 1u);
}

Status HostSvmRanges::remember(void *base, uint64_t bytes, uint64_t owner)
{
    AV_SCOPE("HostSvmRanges::remember");
    const uint64_t address = number_of(base);
    if (address == 0u || bytes == 0u) return Status::invalid_parameter;
    if (bytes > ~uint64_t{0} - address) return Status::invalid_parameter;
    const uint32_t known = index_of(address, owner);
    if (known != no_range) {
        ranges_.at(known) = Range{address, bytes, owner, 1u};
    } else {
        uint32_t at = above(address);
        while (at != 0u && ranges_.at(at - 1u).base_ == address && ranges_.at(at - 1u).owner_ > owner) at--;
        const Status inserted = ranges_.insert_at(at, Range{address, bytes, owner, 1u});
        if (inserted != Status::ok) return inserted;
    }
    if (bytes > widest_) widest_ = bytes;
    return Status::ok;
}

Status HostSvmRanges::share(void *base, uint64_t bytes, uint64_t owner)
{
    AV_SCOPE("HostSvmRanges::share");
    const uint32_t known = bytes != 0u ? index_of(number_of(base), owner) : no_range;
    if (known == no_range || number_of(base) == 0u || ranges_.at(known).holds_ == ~uint32_t{0})
        return remember(base, bytes, owner);
    Range &held = ranges_.at(known);
    ++held.holds_;
    if (bytes > held.size_) held.size_ = bytes;
    if (bytes > widest_) widest_ = bytes;
    return Status::ok;
}

uint32_t HostSvmRanges::forget_owned(uint64_t owner)
{
    AV_SCOPE("HostSvmRanges::forget_owned");
    if (owner == 0u) return 0u;
    uint32_t kept = 0u;
    for (uint32_t index = 0u; index < ranges_.size(); index++)
        if (ranges_.at(index).owner_ != owner) ranges_.at(kept++) = ranges_.at(index);
    const uint32_t forgotten = ranges_.size() - kept;
    ranges_.truncate(kept);
    if (kept == 0u) widest_ = 0u;
    return forgotten;
}

bool HostSvmRanges::forget(void *base, uint64_t owner)
{
    AV_SCOPE("HostSvmRanges::forget");
    const uint64_t address = number_of(base);
    if (address == 0u) return false;
    const uint32_t known = index_of(address, owner);
    if (known == no_range) return false;
    if (ranges_.at(known).holds_ > 1u) {
        --ranges_.at(known).holds_;
        return true;
    }
    ranges_.remove_at(known);
    if (ranges_.size() == 0u) widest_ = 0u;
    return true;
}

void HostSvmRanges::forget_all()
{
    AV_SCOPE("HostSvmRanges::forget_all");
    ranges_.clear();
    widest_ = 0u;
}

void *HostSvmRanges::resolve(uint64_t address, uint64_t bytes) const
{
    AV_SCOPE("HostSvmRanges::resolve");
    return holding(address, bytes) != nullptr ? reinterpret_cast<void *>(static_cast<uintptr_t>(address)) : nullptr;
}

void *HostSvmRanges::base_of(uint64_t address) const
{
    AV_SCOPE("HostSvmRanges::base_of");
    const Range *const range = holding(address, 0u);
    return range != nullptr ? reinterpret_cast<void *>(static_cast<uintptr_t>(range->base_)) : nullptr;
}

// Whether `owner` has a range that starts at `base` - what an answer handed to the guest, and only that, does.
bool HostSvmRanges::starts(const void *base, uint64_t owner) const
{
    AV_SCOPE("HostSvmRanges::starts");
    return number_of(base) != 0u && index_of(number_of(base), owner) != no_range;
}

bool HostSvmRanges::Range::holds(uint64_t address, uint64_t bytes) const
{
    AV_SCOPE("HostSvmRanges::Range::holds");
    return address - base_ < size_ && address + bytes - base_ <= size_;
}

const HostSvmRanges::Range *HostSvmRanges::holding(uint64_t address, uint64_t bytes) const
{
    AV_SCOPE("HostSvmRanges::holding");
    if (address == 0u) return nullptr;
    if (bytes > ~uint64_t{0} - address) return nullptr;
    for (uint32_t index = above(address); index != 0u; index--) {
        const Range &range = ranges_.at(index - 1u);
        if (address - range.base_ >= widest_) break;
        if (range.holds(address, bytes)) return &range;
    }
    return nullptr;
}

uint32_t HostSvmRanges::count() const
{
    AV_SCOPE("HostSvmRanges::count");
    return ranges_.size();
}

bool HostSvmRanges::invariants_hold() const
{
    AV_SCOPE("HostSvmRanges::invariants_hold");
    if (!ranges_.invariants_hold()) return false;
    const Range *below = nullptr;
    for (const Range &range : ranges_) {
        if (range.base_ == 0u || range.size_ == 0u || range.holds_ == 0u || range.size_ > widest_) return false;
        if (range.size_ > ~uint64_t{0} - range.base_) return false;
        const bool ordered = below == nullptr || range.base_ > below->base_ ||
                             (range.base_ == below->base_ && range.owner_ > below->owner_);
        if (!ordered) return false;
        below = &range;
    }
    return true;
}

}
