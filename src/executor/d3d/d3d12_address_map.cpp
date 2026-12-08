#include "executor/d3d/d3d12_address_map.hpp"

#include "core/support/sorted_search.hpp"
#include "core/trace/function_scope.hpp"

namespace av {

D3d12AddressMap::D3d12AddressMap(BlockSource &blocks)
    : ranges_(blocks, Pool::paged), starts_(blocks, Pool::paged), version_(0u)
{
    AV_SCOPE("D3d12AddressMap::D3d12AddressMap");
}

uint32_t D3d12AddressMap::below(uint64_t guest) const
{
    AV_SCOPE("D3d12AddressMap::below");
    return SortedSearch<Range, &Range::guest_>(ranges_).at_or_below(guest);
}

// An owner has one range, kept by its id, so removing the owner leaves none of its addresses behind.
Status D3d12AddressMap::insert(uint64_t guest, uint64_t size, uint64_t host, uint32_t id)
{
    AV_SCOPE("D3d12AddressMap::insert");
    if (size == 0u || guest + size < guest || id == 0u) return Status::invalid_parameter;
    if (starts_.find(id) != nullptr) return Status::conflict;
    const uint32_t count = ranges_.size();
    const uint32_t before = below(guest);
    if (before != count && guest - ranges_.at(before).guest_ < ranges_.at(before).size_) return Status::conflict;
    const uint32_t at = before == count ? 0u : before + 1u;
    if (at < count && ranges_.at(at).guest_ - guest < size) return Status::conflict;
    const Status inserted = ranges_.insert_at(at, Range{guest, size, host, id});
    if (inserted != Status::ok) return inserted;
    uint32_t     slot = 0u;
    const Status named = starts_.insert(id, guest, slot);
    if (named != Status::ok) {
        ranges_.remove_at(at);
        return named;
    }
    version_++;
    return Status::ok;
}

void D3d12AddressMap::remove(uint32_t id)
{
    AV_SCOPE("D3d12AddressMap::remove");
    uint64_t guest = 0u;
    if (!starts_.take(id, guest)) return;
    ranges_.remove_at(below(guest));
    version_++;
}

uint64_t D3d12AddressMap::translate(uint64_t guest, uint64_t bytes) const
{
    AV_SCOPE("D3d12AddressMap::translate");
    uint64_t offset = 0u;
    const uint32_t id = owner(guest, offset);
    if (id == 0u) return 0u;
    const Range &range = ranges_.at(below(guest));
    if (bytes > range.size_ - offset) return 0u;
    return range.host_ + offset;
}

uint32_t D3d12AddressMap::owner(uint64_t guest, uint64_t &offset) const
{
    AV_SCOPE("D3d12AddressMap::owner");
    offset = 0u;
    const uint32_t at = below(guest);
    if (at == ranges_.size() || guest - ranges_.at(at).guest_ >= ranges_.at(at).size_) return 0u;
    offset = guest - ranges_.at(at).guest_;
    return ranges_.at(at).id_;
}

void D3d12AddressMap::clear()
{
    AV_SCOPE("D3d12AddressMap::clear");
    ranges_.clear();
    starts_.clear();
    version_++;
}

uint32_t D3d12AddressMap::count() const
{
    AV_SCOPE("D3d12AddressMap::count");
    return ranges_.size();
}

uint32_t D3d12AddressMap::version() const
{
    AV_SCOPE("D3d12AddressMap::version");
    return version_;
}

uint32_t D3d12AddressMap::rows(GpuRangeTable::Row *out, uint32_t capacity) const
{
    AV_SCOPE("D3d12AddressMap::rows");
    const uint32_t taken = ranges_.size() < capacity ? ranges_.size() : capacity;
    for (uint32_t index = 0u; index < taken; index++) {
        const Range &range = ranges_.at(index);
        out[index] = GpuRangeTable::Row{range.guest_, range.size_, range.host_};
    }
    return taken;
}

bool D3d12AddressMap::invariants_hold() const
{
    AV_SCOPE("D3d12AddressMap::invariants_hold");
    if (!ranges_.invariants_hold() || !starts_.invariants_hold() || starts_.count() != ranges_.size()) return false;
    for (uint32_t index = 0u; index < ranges_.size(); index++) {
        const Range    &range = ranges_.at(index);
        const uint64_t *start = starts_.find(range.id_);
        if (range.size_ == 0u || range.id_ == 0u || start == nullptr || *start != range.guest_) return false;
        if (index + 1u == ranges_.size()) continue;
        const Range &next = ranges_.at(index + 1u);
        if (next.guest_ <= range.guest_ || next.guest_ - range.guest_ < range.size_) return false;
    }
    return true;
}

}
