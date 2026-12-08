#include "executor/opencl/cl_kernel_arguments.hpp"

#include "core/support/untestable.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/opencl/cl_pointer_uses.hpp"

namespace av {

namespace {

constexpr uint32_t index_bits = 16u;

uint64_t number_of(const void *object)
{
    AV_SCOPE("number_of");
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(object));
}

uint64_t argument_key(cl_kernel kernel, uint32_t index)
{
    AV_SCOPE("argument_key");
    return (number_of(kernel) << index_bits) | index;
}

}

ClKernelArguments::ClKernelArguments(BlockSource &blocks)
    : named_(blocks, Pool::paged), widths_(blocks, Pool::paged), blocks_named_(blocks, Pool::paged)
{
    AV_SCOPE("ClKernelArguments::ClKernelArguments");
}

bool ClKernelArguments::room_for(cl_kernel kernel, cl_uint index)
{
    AV_SCOPE("ClKernelArguments::room_for");
    return index < most_arguments && reserve(kernel, index);
}

bool ClKernelArguments::room_for_pointers(cl_kernel kernel, uint32_t count)
{
    AV_SCOPE("ClKernelArguments::room_for_pointers");
    if (count > most_pointers) return false;
    for (uint32_t pointer = 0u; pointer < count; pointer++)
        if (!reserve(kernel, most_arguments + pointer)) return false;
    return true;
}

// The key holds the kernel's address above the index, so a kernel past the address bits it leaves, or an index
// past its bits, cannot be told apart from another and is kept nothing for. No kernel names nothing, and the host
// refuses it, so it needs no room. No more blocks are named than there are arguments, so a count for each block
// an argument may come to name is made room for here, where a refusal can still be answered.
bool ClKernelArguments::reserve(cl_kernel kernel, uint32_t index)
{
    AV_SCOPE("ClKernelArguments::reserve");
    if (kernel == nullptr) return true;
    if (index >= (uint32_t{1} << index_bits) || (number_of(kernel) >> (64u - index_bits)) != 0u) return false;
    uint32_t       slot = 0u;
    const uint64_t key = argument_key(kernel, index);
    if (widths_.find(number_of(kernel)) == nullptr &&
        widths_.insert(number_of(kernel), Reach{0u, no_slot}, slot) != Status::ok)
        return false;
    Reach *const reach = widths_.find(number_of(kernel));
    if (named_.find(key) == nullptr &&
        named_.insert(key, Named{nullptr, nullptr, clproto::HandleKind::mem, no_slot, no_slot}, slot) != Status::ok)
        return false;
    if (reach->width_ <= index) reach->width_ = index + 1u;
    return blocks_named_.reserve(named_.count()) == Status::ok;
}

void ClKernelArguments::name(cl_kernel kernel, cl_uint index, clproto::HandleKind kind, void *object)
{
    AV_SCOPE("ClKernelArguments::name");
    if (object != nullptr && kind == clproto::HandleKind::mem &&
        ::clRetainMemObject(static_cast<cl_mem>(object)) != CL_SUCCESS)
        object = nullptr;
    if (object != nullptr && kind == clproto::HandleKind::sampler &&
        ::clRetainSampler(static_cast<cl_sampler>(object)) != CL_SUCCESS)
        object = nullptr;
    if (kind != clproto::HandleKind::mem && kind != clproto::HandleKind::sampler) object = nullptr;
    replace(kernel, index, Named{object, nullptr, kind, no_slot, no_slot});
}

void ClKernelArguments::name_block(cl_kernel kernel, cl_uint index, void *block)
{
    AV_SCOPE("ClKernelArguments::name_block");
    replace(kernel, index, Named{nullptr, block, clproto::HandleKind::mem, no_slot, no_slot});
}

void ClKernelArguments::name_pointer(cl_kernel kernel, uint32_t pointer, void *block)
{
    AV_SCOPE("ClKernelArguments::name_pointer");
    if (pointer < most_pointers)
        replace(kernel, most_arguments + pointer, Named{nullptr, block, clproto::HandleKind::mem, no_slot, no_slot});
}

void ClKernelArguments::end_pointers(cl_kernel kernel, uint32_t count)
{
    AV_SCOPE("ClKernelArguments::end_pointers");
    Reach *const reach = widths_.find(number_of(kernel));
    if (reach == nullptr) return;
    for (uint32_t index = most_arguments + count; index < reach->width_; index++) {
        const uint32_t slot = named_.slot_of(argument_key(kernel, index));
        if (slot == no_slot) continue;
        const Named gone = *named_.at(slot);
        if (gone.block_ != nullptr) unchain(*reach, slot);
        uncount_block(gone.block_);
        named_.erase_slot(slot);
        let_go(gone);
    }
}

// A slot room_for kept is replaced in place: what the argument named before is let go only once the new one is held,
// so naming the same object again never drops its last reference.
void ClKernelArguments::replace(cl_kernel kernel, uint32_t index, const Named &next)
{
    AV_SCOPE("ClKernelArguments::replace");
    const uint32_t slot = named_.slot_of(argument_key(kernel, index));
    if (slot == no_slot) {
        let_go(next);
        return;
    }
    Named *const entry = named_.at(slot);
    const Named  before = *entry;
    entry->object_ = next.object_;
    entry->block_ = next.block_;
    entry->kind_ = next.kind_;
    Reach *const reach = widths_.find(number_of(kernel));
    if (before.block_ == nullptr && next.block_ != nullptr) chain(*reach, slot);
    if (before.block_ != nullptr && next.block_ == nullptr) unchain(*reach, slot);
    count_block(next.block_);
    uncount_block(before.block_);
    let_go(before);
}

void ClKernelArguments::chain(Reach &reach, uint32_t slot)
{
    AV_SCOPE("ClKernelArguments::chain");
    Named *const entry = named_.at(slot);
    entry->older_ = reach.newest_;
    entry->newer_ = no_slot;
    if (reach.newest_ != no_slot) named_.at(reach.newest_)->newer_ = slot;
    reach.newest_ = slot;
}

void ClKernelArguments::unchain(Reach &reach, uint32_t slot)
{
    AV_SCOPE("ClKernelArguments::unchain");
    const Named &entry = *named_.at(slot);
    if (entry.older_ != no_slot) named_.at(entry.older_)->newer_ = entry.newer_;
    if (entry.newer_ != no_slot) named_.at(entry.newer_)->older_ = entry.older_;
    else reach.newest_ = entry.older_;
}

// reserve made room for a count of every block an argument names, so a new one always fits.
void ClKernelArguments::count_block(const void *block)
{
    AV_SCOPE("ClKernelArguments::count_block");
    if (block == nullptr) return;
    uint32_t *const times = blocks_named_.find(number_of(block));
    if (times != nullptr) {
        ++*times;
        return;
    }
    uint32_t slot = 0u;
    if (blocks_named_.insert(number_of(block), 1u, slot) != Status::ok) {
        AV_UNTESTABLE("reserve made room for a count of every block an argument names");
    }
}

void ClKernelArguments::uncount_block(const void *block)
{
    AV_SCOPE("ClKernelArguments::uncount_block");
    uint32_t *const times = block != nullptr ? blocks_named_.find(number_of(block)) : nullptr;
    if (times != nullptr && --*times == 0u) static_cast<void>(blocks_named_.erase(number_of(block)));
}

bool ClKernelArguments::copy(cl_kernel from, cl_kernel to)
{
    AV_SCOPE("ClKernelArguments::copy");
    const Reach *const reach = widths_.find(number_of(from));
    const uint32_t     across = reach != nullptr ? reach->width_ : 0u;
    for (uint32_t index = 0u; index < across; index++) {
        const Named *const named = named_.find(argument_key(from, index));
        if (named == nullptr || (named->object_ == nullptr && named->block_ == nullptr)) continue;
        const Named kept = *named;
        if (!reserve(to, index)) return false;
        if (kept.block_ != nullptr) name_block(to, index, kept.block_);
        else name(to, index, kept.kind_, kept.object_);
    }
    return true;
}

bool ClKernelArguments::stage_launch(cl_kernel kernel, ClPointerUses &uses) const
{
    AV_SCOPE("ClKernelArguments::stage_launch");
    const Reach *const reach = widths_.find(number_of(kernel));
    if (reach == nullptr) return true;
    for (uint32_t slot = reach->newest_; slot != no_slot; slot = named_.at(slot)->older_)
        if (!uses.stage(number_of(named_.at(slot)->block_), nullptr)) return false;
    return true;
}

void ClKernelArguments::forget(cl_kernel kernel)
{
    AV_SCOPE("ClKernelArguments::forget");
    Reach reach{};
    if (!widths_.take(number_of(kernel), reach)) return;
    for (uint32_t index = 0u; index < reach.width_; index++) {
        Named gone{};
        if (!named_.take(argument_key(kernel, index), gone)) continue;
        uncount_block(gone.block_);
        let_go(gone);
    }
}

void ClKernelArguments::forget_all()
{
    AV_SCOPE("ClKernelArguments::forget_all");
    named_.for_each([this](uint64_t, Named &named) { let_go(named); });
    named_.clear();
    widths_.clear();
    blocks_named_.clear();
}

void ClKernelArguments::let_go(const Named &named)
{
    AV_SCOPE("ClKernelArguments::let_go");
    if (named.object_ == nullptr) return;
    if (named.kind_ == clproto::HandleKind::sampler) static_cast<void>(::clReleaseSampler(static_cast<cl_sampler>(named.object_)));
    else static_cast<void>(::clReleaseMemObject(static_cast<cl_mem>(named.object_)));
}

bool ClKernelArguments::names_block(const void *block) const
{
    AV_SCOPE("ClKernelArguments::names_block");
    return block != nullptr && blocks_named_.find(number_of(block)) != nullptr;
}

uint32_t ClKernelArguments::named() const
{
    AV_SCOPE("ClKernelArguments::named");
    uint32_t count = 0u;
    named_.for_each([&count](uint64_t, const Named &entry) {
        if (entry.object_ != nullptr || entry.block_ != nullptr) count++;
    });
    return count;
}

// A block's count is the number of arguments that name it.
bool ClKernelArguments::counted(uint64_t block, uint32_t times) const
{
    AV_SCOPE("ClKernelArguments::counted");
    uint32_t naming = 0u;
    named_.for_each([block, &naming](uint64_t, const Named &entry) {
        if (number_of(entry.block_) == block) naming++;
    });
    return times != 0u && naming == times;
}

// A kernel's chain runs, newest first, through exactly its arguments that name a block, each linked both ways.
bool ClKernelArguments::chained(uint64_t kernel, const Reach &reach) const
{
    AV_SCOPE("ClKernelArguments::chained");
    uint32_t naming = 0u;
    named_.for_each([kernel, &naming](uint64_t key, const Named &entry) {
        if ((key >> index_bits) == kernel && entry.block_ != nullptr) naming++;
    });
    uint32_t walked = 0u;
    uint32_t newer = no_slot;
    for (uint32_t slot = reach.newest_; slot != no_slot; slot = named_.at(slot)->older_) {
        const Named *const entry = named_.at(slot);
        if (walked == naming || entry == nullptr || entry->block_ == nullptr || entry->newer_ != newer ||
            (named_.key_at(slot) >> index_bits) != kernel)
            return false;
        newer = slot;
        walked++;
    }
    return walked == naming;
}

bool ClKernelArguments::invariants_hold() const
{
    AV_SCOPE("ClKernelArguments::invariants_hold");
    bool covered = true;
    named_.for_each([this, &covered](uint64_t key, const Named &) {
        const Reach *const reach = widths_.find(key >> index_bits);
        covered = covered && reach != nullptr && reach->width_ > static_cast<uint32_t>(key & ((uint64_t{1} << index_bits) - 1u));
    });
    widths_.for_each([this, &covered](uint64_t kernel, const Reach &reach) { covered = covered && chained(kernel, reach); });
    blocks_named_.for_each([this, &covered](uint64_t block, uint32_t times) { covered = covered && counted(block, times); });
    named_.for_each([this, &covered](uint64_t, const Named &entry) {
        covered = covered && (entry.block_ == nullptr || blocks_named_.find(number_of(entry.block_)) != nullptr);
    });
    return covered && named_.invariants_hold() && widths_.invariants_hold() && blocks_named_.invariants_hold();
}

}
