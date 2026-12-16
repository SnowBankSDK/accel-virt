#include "icd/vulkan/spare_memory.hpp"

#include "core/trace/function_scope.hpp"

namespace av::icd {

SpareMemory::SpareMemory() : plain_{}, next_plain_(0u), spares_{}, count_(0u), bytes_(0u)
{
    AV_SCOPE("SpareMemory::SpareMemory");
}

const SpareMemory::Plain *SpareMemory::plain_of(uint64_t handle) const
{
    AV_SCOPE("SpareMemory::plain_of");
    for (const Plain &plain : plain_)
        if (plain.handle_ == handle) return &plain;
    return nullptr;
}

void SpareMemory::handed_out(uint64_t handle, uint32_t type)
{
    AV_SCOPE("SpareMemory::handed_out");
    if (handle == 0u || plain_of(handle) != nullptr) return;
    plain_[next_plain_] = Plain{handle, type};
    next_plain_ = (next_plain_ + 1u) % remembered;
}

void SpareMemory::forget(uint64_t handle)
{
    AV_SCOPE("SpareMemory::forget");
    for (Plain &plain : plain_)
        if (handle != 0u && plain.handle_ == handle) plain = Plain{};
}

bool SpareMemory::keeps(uint64_t handle, uint64_t bytes) const
{
    AV_SCOPE("SpareMemory::keeps");
    return handle != 0u && bytes != 0u && bytes <= most_of_one && plain_of(handle) != nullptr;
}

bool SpareMemory::fits(uint64_t bytes) const
{
    AV_SCOPE("SpareMemory::fits");
    return count_ < most && bytes_ + bytes <= most_bytes;
}

bool SpareMemory::holds(const HostAllocation &block) const
{
    AV_SCOPE("SpareMemory::holds");
    for (const Spare &spare : spares_)
        if (spare.block_ == &block) return true;
    return false;
}

void SpareMemory::keep(HostAllocation &block, uint64_t handle, uint64_t bytes)
{
    AV_SCOPE("SpareMemory::keep");
    const Plain *const plain = plain_of(handle);
    spares_[count_++] = Spare{&block, bytes, plain->type_};
    bytes_ += bytes;
}

HostAllocation *SpareMemory::remove(uint32_t at)
{
    AV_SCOPE("SpareMemory::remove");
    HostAllocation *const block = spares_[at].block_;
    bytes_ -= spares_[at].bytes_;
    for (uint32_t later = at + 1u; later < count_; later++) spares_[later - 1u] = spares_[later];
    spares_[--count_] = Spare{};
    return block;
}

HostAllocation *SpareMemory::take(uint64_t bytes, uint32_t type)
{
    AV_SCOPE("SpareMemory::take");
    for (uint32_t at = count_; at != 0u; at--)
        if (spares_[at - 1u].bytes_ == bytes && spares_[at - 1u].type_ == type) return remove(at - 1u);
    return nullptr;
}

HostAllocation *SpareMemory::oldest()
{
    AV_SCOPE("SpareMemory::oldest");
    return count_ != 0u ? remove(0u) : nullptr;
}

void SpareMemory::clear()
{
    AV_SCOPE("SpareMemory::clear");
    while (oldest() != nullptr) {}
    for (Plain &plain : plain_) plain = Plain{};
}

uint32_t SpareMemory::count() const
{
    AV_SCOPE("SpareMemory::count");
    return count_;
}

uint64_t SpareMemory::bytes() const
{
    AV_SCOPE("SpareMemory::bytes");
    return bytes_;
}

bool SpareMemory::invariants_hold() const
{
    AV_SCOPE("SpareMemory::invariants_hold");
    if (count_ > most || bytes_ > most_bytes || next_plain_ >= remembered) return false;
    uint64_t total = 0u;
    for (uint32_t at = 0u; at < most; at++) {
        const bool used = at < count_;
        if (used != (spares_[at].block_ != nullptr) || used != (spares_[at].bytes_ != 0u)) return false;
        total += spares_[at].bytes_;
    }
    return total == bytes_;
}

}
