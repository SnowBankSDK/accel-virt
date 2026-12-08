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
    : arguments_(arguments), uses_(uses), blocks_(blocks, Pool::paged), newest_(no_slot), let_go_(0u)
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
    if (blocks_.insert(key_of(block), Block{context, false, no_slot, no_slot}, slot) == Status::ok) return true;
    static_cast<void>(::clReleaseContext(context));
    return false;
}

// The guest's clSVMFree, or an allocation the executor gave up before answering it: true when nothing holds the block
// any more, so it is freed now.
bool ClSvmBlocks::let_go(void *block)
{
    AV_SCOPE("ClSvmBlocks::let_go");
    const uint32_t slot = blocks_.slot_of(key_of(block));
    if (slot == no_slot) return false;
    Block *const kept = blocks_.at(slot);
    if (!kept->let_go_) {
        kept->let_go_ = true;
        kept->older_ = newest_;
        kept->newer_ = no_slot;
        if (newest_ != no_slot) blocks_.at(newest_)->newer_ = slot;
        newest_ = slot;
        let_go_++;
    }
    return !held(block);
}

bool ClSvmBlocks::held(const void *block) const
{
    AV_SCOPE("ClSvmBlocks::held");
    return arguments_.names_block(block) || uses_.in_use(key_of(block));
}

// A block let go of that no argument names waits only for the commands that reached it to run, which nothing the guest
// sends need come before.
bool ClSvmBlocks::awaits_work() const
{
    AV_SCOPE("ClSvmBlocks::awaits_work");
    bool waiting = false;
    for_each_let_go([this, &waiting](void *block) {
        waiting = waiting || (!arguments_.names_block(block) && uses_.in_use(key_of(block)));
    });
    return waiting;
}

void *ClSvmBlocks::any() const
{
    AV_SCOPE("ClSvmBlocks::any");
    const uint32_t slot = blocks_.next_live(0u);
    return slot != no_slot ? block_at(blocks_.key_at(slot)) : nullptr;
}

void ClSvmBlocks::free(void *block)
{
    AV_SCOPE("ClSvmBlocks::free");
    const uint32_t slot = blocks_.slot_of(key_of(block));
    if (slot == no_slot) return;
    const Block kept = *blocks_.at(slot);
    if (kept.let_go_) {
        if (kept.older_ != no_slot) blocks_.at(kept.older_)->newer_ = kept.newer_;
        if (kept.newer_ != no_slot) blocks_.at(kept.newer_)->older_ = kept.older_;
        else newest_ = kept.older_;
        let_go_--;
    }
    blocks_.erase_slot(slot);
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
    return let_go_;
}

// The chain runs, newest first, through exactly the blocks let go of, each linked both ways.
bool ClSvmBlocks::invariants_hold() const
{
    AV_SCOPE("ClSvmBlocks::invariants_hold");
    bool     owned = true;
    uint32_t marked = 0u;
    blocks_.for_each([&owned, &marked](uint64_t key, const Block &kept) {
        owned = owned && key != 0u && kept.context_ != nullptr;
        if (kept.let_go_) marked++;
    });
    uint32_t walked = 0u;
    uint32_t newer = no_slot;
    for (uint32_t slot = newest_; slot != no_slot; slot = blocks_.at(slot)->older_) {
        const Block *const kept = blocks_.at(slot);
        if (walked == marked || kept == nullptr || !kept->let_go_ || kept->newer_ != newer) return false;
        newer = slot;
        walked++;
    }
    return owned && walked == marked && marked == let_go_ && blocks_.invariants_hold();
}

}
