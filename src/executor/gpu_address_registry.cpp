#include "executor/gpu_address_registry.hpp"

#include "core/support/sorted_search.hpp"
#include "core/trace/function_scope.hpp"

namespace av {

GpuAddressRegistry::GpuAddressRegistry(BlockSource &blocks) : rows_(blocks, Pool::paged)
{
    AV_SCOPE("GpuAddressRegistry::GpuAddressRegistry");
}

void GpuAddressRegistry::reach_from(uint32_t at)
{
    AV_SCOPE("GpuAddressRegistry::reach_from");
    for (; at < rows_.size(); at++) {
        Row           &row = rows_.at(at);
        const uint64_t end = row.base_ + row.bytes_;
        const uint64_t before = at > 0u ? rows_.at(at - 1u).reach_ : 0u;
        row.reach_ = end > before ? end : before;
    }
}

Status GpuAddressRegistry::learn(uint64_t device, uint64_t owner, uint64_t address, uint64_t bytes)
{
    AV_SCOPE("GpuAddressRegistry::learn");
    if (address == 0u || bytes == 0u || address + bytes < address) return Status::invalid_parameter;
    const SortedSearch<Row, &Row::base_> search(rows_);
    for (uint32_t at = search.at_or_after(address); at < rows_.size() && rows_.at(at).base_ == address; at++) {
        Row &known = rows_.at(at);
        if (known.owner_ != owner) continue;
        if (known.device_ != device) return Status::invalid_state;
        known.bytes_ = bytes;
        reach_from(at);
        return Status::ok;
    }
    const uint32_t at = search.above(address);
    const Status   inserted = rows_.insert_at(at, Row{address, bytes, owner, device, 0u});
    if (inserted == Status::ok) reach_from(at);
    return inserted;
}

void GpuAddressRegistry::forget_owner(uint64_t owner)
{
    AV_SCOPE("GpuAddressRegistry::forget_owner");
    uint32_t first = rows_.size();
    for (uint32_t at = 0u; at < rows_.size();) {
        if (rows_.at(at).owner_ != owner) {
            at++;
            continue;
        }
        rows_.remove_at(at);
        if (at < first) first = at;
    }
    reach_from(first);
}

void GpuAddressRegistry::forget_device(uint64_t device)
{
    AV_SCOPE("GpuAddressRegistry::forget_device");
    uint32_t first = rows_.size();
    for (uint32_t at = 0u; at < rows_.size();) {
        if (rows_.at(at).device_ != device) {
            at++;
            continue;
        }
        rows_.remove_at(at);
        if (at < first) first = at;
    }
    reach_from(first);
}

bool GpuAddressRegistry::covers(uint64_t device, uint64_t address, uint64_t bytes) const
{
    AV_SCOPE("GpuAddressRegistry::covers");
    uint64_t end = 0u;
    if (__builtin_add_overflow(address, bytes, &end)) return false;
    const SortedSearch<Row, &Row::base_> search(rows_);
    for (uint32_t at = search.above(address); at > 0u;) {
        const Row &row = rows_.at(--at);
        if (row.reach_ <= address || row.reach_ < end) return false;
        const uint64_t row_end = row.base_ + row.bytes_;
        if (row.device_ == device && row_end > address && row_end >= end) return true;
    }
    return false;
}

uint64_t GpuAddressRegistry::room_after(uint64_t device, uint64_t address) const
{
    AV_SCOPE("GpuAddressRegistry::room_after");
    uint64_t                             room = 0u;
    const SortedSearch<Row, &Row::base_> search(rows_);
    for (uint32_t at = search.above(address); at > 0u;) {
        const Row &row = rows_.at(--at);
        if (row.reach_ <= address + room) break;
        const uint64_t row_end = row.base_ + row.bytes_;
        if (row.device_ == device && row_end > address + room) room = row_end - address;
    }
    return room;
}

uint32_t GpuAddressRegistry::count() const
{
    AV_SCOPE("GpuAddressRegistry::count");
    return rows_.size();
}

bool GpuAddressRegistry::invariants_hold() const
{
    AV_SCOPE("GpuAddressRegistry::invariants_hold");
    const SortedSearch<Row, &Row::base_> search(rows_);
    if (!search.invariants_hold()) return false;
    uint64_t reach = 0u;
    for (uint32_t at = 0u; at < rows_.size(); at++) {
        const Row &row = rows_.at(at);
        if (row.base_ == 0u || row.bytes_ == 0u || row.base_ + row.bytes_ < row.base_) return false;
        if (row.base_ + row.bytes_ > reach) reach = row.base_ + row.bytes_;
        if (row.reach_ != reach) return false;
    }
    return true;
}

}
