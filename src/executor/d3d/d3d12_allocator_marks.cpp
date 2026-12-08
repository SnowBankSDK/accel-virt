#include "executor/d3d/d3d12_allocator_marks.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

D3d12AllocatorMarks::D3d12AllocatorMarks(BlockSource &blocks) : lists_(blocks, Pool::paged), marks_(blocks, Pool::paged)
{
    AV_SCOPE("D3d12AllocatorMarks::D3d12AllocatorMarks");
}

Status D3d12AllocatorMarks::bind(uint32_t list, uint32_t allocator)
{
    AV_SCOPE("D3d12AllocatorMarks::bind");
    Recording *const found = lists_.find(list);
    if (found != nullptr) {
        *found = Recording{allocator, false};
        return Status::ok;
    }
    uint32_t slot = 0u;
    return lists_.insert(list, Recording{allocator, false}, slot);
}

Status D3d12AllocatorMarks::submitted(uint32_t list, uint64_t mark)
{
    AV_SCOPE("D3d12AllocatorMarks::submitted");
    const Recording *const recording = lists_.find(list);
    if (recording == nullptr || recording->allocator_ == no_allocator) return Status::ok;
    uint64_t *const found = marks_.find(recording->allocator_);
    if (found != nullptr) {
        if (mark > *found) *found = mark;
        return Status::ok;
    }
    uint32_t slot = 0u;
    return marks_.insert(recording->allocator_, mark, slot);
}

void D3d12AllocatorMarks::reset(uint32_t allocator)
{
    AV_SCOPE("D3d12AllocatorMarks::reset");
    // A reset takes back the storage every list recorded from the allocator: vkd3d-proton recycles or frees their
    // command buffers and frees a bundle's command chunks, so such a list neither runs nor records until it is reset.
    lists_.for_each([allocator](uint32_t, Recording &recording) {
        if (recording.allocator_ == allocator) recording.stale_ = true;
    });
}

void D3d12AllocatorMarks::forget_list(uint32_t list)
{
    AV_SCOPE("D3d12AllocatorMarks::forget_list");
    static_cast<void>(lists_.erase(list));
}

void D3d12AllocatorMarks::forget_allocator(uint32_t allocator)
{
    AV_SCOPE("D3d12AllocatorMarks::forget_allocator");
    static_cast<void>(marks_.erase(allocator));
    lists_.for_each([allocator](uint32_t, Recording &recording) {
        if (recording.allocator_ == allocator) recording.allocator_ = no_allocator;
    });
}

void D3d12AllocatorMarks::clear()
{
    AV_SCOPE("D3d12AllocatorMarks::clear");
    lists_.clear();
    marks_.clear();
}

uint64_t D3d12AllocatorMarks::mark_of(uint32_t allocator) const
{
    AV_SCOPE("D3d12AllocatorMarks::mark_of");
    const uint64_t *const found = marks_.find(allocator);
    return found != nullptr ? *found : 0u;
}

bool D3d12AllocatorMarks::stale(uint32_t list) const
{
    AV_SCOPE("D3d12AllocatorMarks::stale");
    const Recording *const found = lists_.find(list);
    return found != nullptr && found->stale_;
}

uint32_t D3d12AllocatorMarks::lists() const
{
    AV_SCOPE("D3d12AllocatorMarks::lists");
    return lists_.count();
}

bool D3d12AllocatorMarks::invariants_hold() const
{
    AV_SCOPE("D3d12AllocatorMarks::invariants_hold");
    return lists_.invariants_hold() && marks_.invariants_hold() && marks_.find(no_allocator) == nullptr;
}

}
