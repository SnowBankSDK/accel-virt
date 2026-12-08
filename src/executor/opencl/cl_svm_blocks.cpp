#include "executor/opencl/cl_svm_blocks.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/opencl/cl_kernel_arguments.hpp"
#include "executor/opencl/cl_pointer_uses.hpp"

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

ClSvmBlocks::ClSvmBlocks(BlockSource &blocks, const ClKernelArguments &arguments, const ClPointerUses &uses)
    : arguments_(arguments), uses_(uses), blocks_(blocks, Pool::paged)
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

// The guest's clSVMFree, or an allocation the executor gave up before answering it: true when nothing holds the block
// any more, so it is freed now.
bool ClSvmBlocks::let_go(void *block)
{
    AV_SCOPE("ClSvmBlocks::let_go");
    Block *const kept = blocks_.find(key_of(block));
    if (kept == nullptr) return false;
    kept->let_go_ = true;
    return !held(key_of(block));
}

bool ClSvmBlocks::held(uint64_t key) const
{
    AV_SCOPE("ClSvmBlocks::held");
    return arguments_.names_block(block_at(key)) || uses_.in_use(key);
}

void *ClSvmBlocks::unheld() const
{
    AV_SCOPE("ClSvmBlocks::unheld");
    uint64_t found = 0u;
    blocks_.for_each([this, &found](uint64_t key, const Block &kept) {
        if (found == 0u && kept.let_go_ && !held(key)) found = key;
    });
    return block_at(found);
}

// A block let go of that no argument names waits only for the commands that reached it to run, which nothing the guest
// sends need come before.
bool ClSvmBlocks::awaits_work() const
{
    AV_SCOPE("ClSvmBlocks::awaits_work");
    bool waiting = false;
    blocks_.for_each([this, &waiting](uint64_t key, const Block &kept) {
        waiting = waiting || (kept.let_go_ && !arguments_.names_block(block_at(key)) && uses_.in_use(key));
    });
    return waiting;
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
        if (kept.let_go_) held++;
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
