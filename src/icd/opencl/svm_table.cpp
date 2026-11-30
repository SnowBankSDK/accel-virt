#include "icd/opencl/svm_table.hpp"

#include "core/platform/block_source.hpp"
#include "core/platform/thread_lock_hold.hpp"
#include "core/support/sorted_search.hpp"
#include "core/trace/function_scope.hpp"
#include "core/trace/state_writer.hpp"

namespace av::clicd {

SvmTable::SvmTable(BlockSource &memory, ThreadLock &lock)
    : memory_(memory), lock_(lock), allocations_(memory, Pool::paged), bases_(memory, Pool::paged)
{
    AV_SCOPE("SvmTable::SvmTable");
}

SvmTable::~SvmTable()
{
    AV_SCOPE("SvmTable::~SvmTable");
    give_back_all_locked();
}

uint64_t SvmTable::key_of(const void *address) const
{
    AV_SCOPE("SvmTable::key_of");
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(address));
}

uint32_t SvmTable::row_below(uint64_t key) const
{
    AV_SCOPE("SvmTable::row_below");
    return SortedSearch<uint64_t>(bases_).at_or_below(key);
}

void *SvmTable::take(uint64_t host_base, size_t bytes, size_t alignment)
{
    AV_SCOPE("SvmTable::take");
    if (host_base == 0u || bytes == 0u) return nullptr;
    if (static_cast<uint64_t>(bytes) > ~uint64_t{0} - host_base) return nullptr;
    const size_t aligned = alignment > minimum_alignment ? alignment : minimum_alignment;
    if (bytes > ~size_t{0} - aligned) return nullptr;
    const ThreadLockHold hold(lock_);
    if (allocations_.reserve(allocations_.count() + 1u) != Status::ok || bases_.reserve(bases_.size() + 1u) != Status::ok)
        return nullptr;
    uint8_t *const raw = static_cast<uint8_t *>(memory_.allocate(bytes + aligned, Pool::paged));
    if (raw == nullptr) return nullptr;
    const uintptr_t start = (reinterpret_cast<uintptr_t>(raw) + aligned - 1u) & ~(static_cast<uintptr_t>(aligned) - 1u);
    uint8_t *const  mirror = reinterpret_cast<uint8_t *>(start);
    __builtin_memset(mirror, 0, bytes);
    SvmAllocation allocation;
    allocation.take(host_base, mirror, bytes, raw);
    uint32_t slot = 0u;
    static_cast<void>(allocations_.insert(key_of(mirror), allocation, slot));
    const uint32_t below = row_below(key_of(mirror));
    static_cast<void>(bases_.insert_at(below == bases_.size() ? 0u : below + 1u, key_of(mirror)));
    return mirror;
}

uint64_t SvmTable::give_back(const void *mirror)
{
    AV_SCOPE("SvmTable::give_back");
    SvmAllocation        allocation;
    const ThreadLockHold hold(lock_);
    if (mirror == nullptr || !allocations_.take(key_of(mirror), allocation)) return 0u;
    bases_.remove_at(row_below(key_of(mirror)));
    memory_.release(allocation.raw());
    return allocation.host_base();
}

void SvmTable::give_back_all()
{
    AV_SCOPE("SvmTable::give_back_all");
    const ThreadLockHold hold(lock_);
    give_back_all_locked();
}

void SvmTable::give_back_all_locked()
{
    AV_SCOPE("SvmTable::give_back_all_locked");
    allocations_.for_each([this](uint64_t, SvmAllocation &allocation) { memory_.release(allocation.raw()); });
    allocations_.clear();
    bases_.clear();
}

uint64_t SvmTable::host_address_of(const void *address) const
{
    AV_SCOPE("SvmTable::host_address_of");
    const ThreadLockHold       hold(lock_);
    const SvmAllocation *const holding = covering(address);
    return holding != nullptr ? holding->host_address_of(address) : 0u;
}

uint64_t SvmTable::offset_in(const SvmAllocation &allocation, const void *address) const
{
    AV_SCOPE("SvmTable::offset_in");
    return key_of(address) - key_of(allocation.mirror());
}

SvmTable::Reach SvmTable::reach(const void *address, size_t bytes, uint64_t &host) const
{
    AV_SCOPE("SvmTable::reach");
    host = 0u;
    const ThreadLockHold       hold(lock_);
    const SvmAllocation *const holding = covering(address);
    if (holding == nullptr) return Reach::outside;
    if (static_cast<uint64_t>(bytes) > holding->bytes() - offset_in(*holding, address)) return Reach::beyond;
    host = holding->host_address_of(address);
    return Reach::inside;
}

void SvmTable::note_device_write(const void *address)
{
    AV_SCOPE("SvmTable::note_device_write");
    const ThreadLockHold hold(lock_);
    SvmAllocation *const holding = covering(address);
    if (holding != nullptr) holding->note_device_write();
}

bool SvmTable::take_device_write(const void *address)
{
    AV_SCOPE("SvmTable::take_device_write");
    const ThreadLockHold hold(lock_);
    SvmAllocation *const holding = covering(address);
    return holding != nullptr && holding->take_device_write();
}

void SvmTable::note_mapped(const void *address, uint64_t bytes, bool writes)
{
    AV_SCOPE("SvmTable::note_mapped");
    const ThreadLockHold hold(lock_);
    SvmAllocation *const holding = covering(address);
    if (holding == nullptr) return;
    holding->note_region(offset_in(*holding, address), bytes, writes);
    holding->mapped();
}

bool SvmTable::take_region(const void *address, uint64_t &bytes, bool &writes)
{
    AV_SCOPE("SvmTable::take_region");
    const ThreadLockHold hold(lock_);
    SvmAllocation *const holding = covering(address);
    return holding != nullptr && holding->take_region(offset_in(*holding, address), bytes, writes);
}

bool SvmTable::unmapped(const void *address)
{
    AV_SCOPE("SvmTable::unmapped");
    const ThreadLockHold hold(lock_);
    SvmAllocation *const holding = covering(address);
    return holding != nullptr && holding->unmapped();
}

SvmAllocation *SvmTable::covering(const void *address)
{
    AV_SCOPE("SvmTable::covering");
    const uint32_t row = row_below(key_of(address));
    SvmAllocation *const allocation = row == bases_.size() ? nullptr : allocations_.find(bases_.at(row));
    return allocation != nullptr && allocation->covers(address) ? allocation : nullptr;
}

const SvmAllocation *SvmTable::covering(const void *address) const
{
    AV_SCOPE("SvmTable::covering");
    const uint32_t row = row_below(key_of(address));
    const SvmAllocation *const allocation = row == bases_.size() ? nullptr : allocations_.find(bases_.at(row));
    return allocation != nullptr && allocation->covers(address) ? allocation : nullptr;
}

uint32_t SvmTable::live() const
{
    AV_SCOPE("SvmTable::live");
    const ThreadLockHold hold(lock_);
    return allocations_.count();
}

void SvmTable::report(StateWriter &writer) const
{
    AV_SCOPE("SvmTable::report");
    const ThreadLockHold hold(lock_);
    writer.open("svm", 0u);
    writer.number("live", allocations_.count());
    uint32_t mapped = 0u;
    allocations_.for_each([&mapped](uint64_t, const SvmAllocation &allocation) {
        if (allocation.map_depth() != 0u) ++mapped;
    });
    writer.number("mapped", mapped);
    writer.close();
}

bool SvmTable::invariants_hold() const
{
    AV_SCOPE("SvmTable::invariants_hold");
    const ThreadLockHold hold(lock_);
    if (bases_.size() != allocations_.count() || !allocations_.invariants_hold() || !bases_.invariants_hold())
        return false;
    for (uint32_t row = 0u; row < bases_.size(); row++) {
        const SvmAllocation *const allocation = allocations_.find(bases_.at(row));
        if (allocation == nullptr || !allocation->invariants_hold() || !allocation->held()) return false;
        if (key_of(allocation->mirror()) != bases_.at(row)) return false;
        if (row == 0u) continue;
        const SvmAllocation *const before = allocations_.find(bases_.at(row - 1u));
        if (bases_.at(row - 1u) + before->bytes() > bases_.at(row)) return false;
    }
    return true;
}

}
