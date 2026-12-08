#include "executor/opencl/cl_svm_blocks.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opencl/cl_kernel_arguments.hpp"

namespace av {

namespace {

uint64_t key_of(const void *block)
{
    AV_SCOPE("key_of");
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(block));
}

void *block_at(uint64_t key)
{
    AV_SCOPE("block_at");
    return reinterpret_cast<void *>(static_cast<uintptr_t>(key));
}

}

ClSvmBlocks::ClSvmBlocks(BlockSource &blocks, const ClKernelArguments &arguments)
    : arguments_(arguments), blocks_(blocks, Pool::paged)
{
    AV_SCOPE("ClSvmBlocks::ClSvmBlocks");
}

Status ClSvmBlocks::make_room()
{
    AV_SCOPE("ClSvmBlocks::make_room");
    return blocks_.reserve(blocks_.count() + 1u);
}

// A block with no context, or whose context cannot be held, could never be freed, so it is not kept: the caller frees
// it through the context it just allocated it in.
bool ClSvmBlocks::keep(cl_context context, void *block)
{
    AV_SCOPE("ClSvmBlocks::keep");
    if (context == nullptr || block == nullptr || blocks_.find(key_of(block)) != nullptr) return false;
    if (::clRetainContext(context) != CL_SUCCESS) return false;
    uint32_t slot = 0u;
    if (blocks_.insert(key_of(block), Block{context, false}, slot) == Status::ok) return true;
    static_cast<void>(::clReleaseContext(context));
    return false;
}

bool ClSvmBlocks::freed_by_guest(void *block)
{
    AV_SCOPE("ClSvmBlocks::freed_by_guest");
    Block *const kept = blocks_.find(key_of(block));
    if (kept == nullptr) return false;
    kept->freed_by_guest_ = true;
    return !arguments_.names_block(block);
}

void *ClSvmBlocks::unnamed() const
{
    AV_SCOPE("ClSvmBlocks::unnamed");
    uint64_t found = 0u;
    blocks_.for_each([this, &found](uint64_t key, const Block &kept) {
        if (found == 0u && kept.freed_by_guest_ && !arguments_.names_block(block_at(key))) found = key;
    });
    return block_at(found);
}

void *ClSvmBlocks::any() const
{
    AV_SCOPE("ClSvmBlocks::any");
    const uint32_t slot = blocks_.next_live(0u);
    return slot != KeyedSlots<uint64_t, Block>::no_slot ? block_at(blocks_.key_at(slot)) : nullptr;
}

void ClSvmBlocks::free(void *block)
{
    AV_SCOPE("ClSvmBlocks::free");
    Block kept = {};
    if (!blocks_.take(key_of(block), kept)) return;
    ::clSVMFree(kept.context_, block);
    static_cast<void>(::clReleaseContext(kept.context_));
}

uint32_t ClSvmBlocks::count() const
{
    AV_SCOPE("ClSvmBlocks::count");
    return blocks_.count();
}

uint32_t ClSvmBlocks::held_back() const
{
    AV_SCOPE("ClSvmBlocks::held_back");
    uint32_t held = 0u;
    blocks_.for_each([&held](uint64_t, const Block &kept) {
        if (kept.freed_by_guest_) held++;
    });
    return held;
}

bool ClSvmBlocks::invariants_hold() const
{
    AV_SCOPE("ClSvmBlocks::invariants_hold");
    bool owned = true;
    blocks_.for_each([&owned](uint64_t key, const Block &kept) { owned = owned && key != 0u && kept.context_ != nullptr; });
    return owned && blocks_.invariants_hold();
}

}
