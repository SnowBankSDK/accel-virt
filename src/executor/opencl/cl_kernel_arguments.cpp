#include "executor/opencl/cl_kernel_arguments.hpp"

#include "core/trace/function_scope.hpp"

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
    : named_(blocks, Pool::paged), widths_(blocks, Pool::paged), held_(blocks, Pool::paged)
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
// refuses it, so it needs no room.
bool ClKernelArguments::reserve(cl_kernel kernel, uint32_t index)
{
    AV_SCOPE("ClKernelArguments::reserve");
    if (kernel == nullptr) return true;
    if (index >= (uint32_t{1} << index_bits) || (number_of(kernel) >> (64u - index_bits)) != 0u) return false;
    uint32_t       slot = 0u;
    const uint64_t key = argument_key(kernel, index);
    uint32_t *const width = widths_.find(number_of(kernel));
    if (width == nullptr && widths_.insert(number_of(kernel), 0u, slot) != Status::ok) return false;
    uint32_t *const reach = widths_.find(number_of(kernel));
    if (named_.find(key) == nullptr && named_.insert(key, Named{nullptr, nullptr, clproto::HandleKind::mem}, slot) != Status::ok)
        return false;
    if (*reach <= index) *reach = index + 1u;
    return true;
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
    replace(kernel, index, Named{object, nullptr, kind});
}

void ClKernelArguments::name_block(cl_kernel kernel, cl_uint index, void *block)
{
    AV_SCOPE("ClKernelArguments::name_block");
    replace(kernel, index, Named{nullptr, block, clproto::HandleKind::mem});
}

void ClKernelArguments::name_pointer(cl_kernel kernel, uint32_t pointer, void *block)
{
    AV_SCOPE("ClKernelArguments::name_pointer");
    if (pointer < most_pointers) replace(kernel, most_arguments + pointer, Named{nullptr, block, clproto::HandleKind::mem});
}

void ClKernelArguments::end_pointers(cl_kernel kernel, uint32_t count)
{
    AV_SCOPE("ClKernelArguments::end_pointers");
    const uint32_t *const width = widths_.find(number_of(kernel));
    if (width == nullptr) return;
    for (uint32_t index = most_arguments + count; index < *width; index++) {
        Named gone{};
        if (named_.take(argument_key(kernel, index), gone)) let_go(gone);
    }
}

// A slot room_for kept is replaced in place: what the argument named before is let go only once the new one is held,
// so naming the same object again never drops its last reference.
void ClKernelArguments::replace(cl_kernel kernel, uint32_t index, const Named &next)
{
    AV_SCOPE("ClKernelArguments::replace");
    Named *const entry = named_.find(argument_key(kernel, index));
    if (entry == nullptr) {
        let_go(next);
        return;
    }
    const Named before = *entry;
    *entry = next;
    let_go(before);
}

bool ClKernelArguments::copy(cl_kernel from, cl_kernel to)
{
    AV_SCOPE("ClKernelArguments::copy");
    const uint32_t *const width = widths_.find(number_of(from));
    const uint32_t        across = width != nullptr ? *width : 0u;
    for (uint32_t index = 0u; index < across; index++) {
        const Named *const named = named_.find(argument_key(from, index));
        if (named == nullptr || (named->object_ == nullptr && named->block_ == nullptr)) continue;
        const Named kept = *named;
        if (!reserve(to, index)) return false;
        if (kept.block_ != nullptr) replace(to, index, kept);
        else name(to, index, kept.kind_, kept.object_);
    }
    return true;
}

void ClKernelArguments::forget(cl_kernel kernel)
{
    AV_SCOPE("ClKernelArguments::forget");
    uint32_t width = 0u;
    if (!widths_.take(number_of(kernel), width)) return;
    for (uint32_t index = 0u; index < width; index++) {
        Named gone{};
        if (named_.take(argument_key(kernel, index), gone)) let_go(gone);
    }
}

void ClKernelArguments::forget_all()
{
    AV_SCOPE("ClKernelArguments::forget_all");
    named_.for_each([this](uint64_t, Named &named) { let_go(named); });
    named_.clear();
    widths_.clear();
}

void ClKernelArguments::let_go(const Named &named)
{
    AV_SCOPE("ClKernelArguments::let_go");
    if (named.object_ == nullptr) return;
    if (named.kind_ == clproto::HandleKind::sampler) static_cast<void>(::clReleaseSampler(static_cast<cl_sampler>(named.object_)));
    else static_cast<void>(::clReleaseMemObject(static_cast<cl_mem>(named.object_)));
}

// A block that cannot be remembered is never freed rather than freed under the kernel that names it.
bool ClKernelArguments::hold_free(cl_context context, void *block)
{
    AV_SCOPE("ClKernelArguments::hold_free");
    if (block == nullptr || !names_block(block)) return false;
    uint32_t slot = 0u;
    if (held_.find(number_of(block)) == nullptr) static_cast<void>(held_.insert(number_of(block), context, slot));
    return true;
}

void *ClKernelArguments::released_block(cl_context &context)
{
    AV_SCOPE("ClKernelArguments::released_block");
    uint64_t free = 0u;
    held_.for_each([this, &free](uint64_t block, const cl_context &) {
        if (free == 0u && !names_block(reinterpret_cast<const void *>(static_cast<uintptr_t>(block)))) free = block;
    });
    if (free == 0u || !held_.take(free, context)) return nullptr;
    return reinterpret_cast<void *>(static_cast<uintptr_t>(free));
}

bool ClKernelArguments::names_block(const void *block) const
{
    AV_SCOPE("ClKernelArguments::names_block");
    bool named = false;
    named_.for_each([block, &named](uint64_t, const Named &entry) { named = named || entry.block_ == block; });
    return named;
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

uint32_t ClKernelArguments::held_blocks() const
{
    AV_SCOPE("ClKernelArguments::held_blocks");
    return held_.count();
}

bool ClKernelArguments::invariants_hold() const
{
    AV_SCOPE("ClKernelArguments::invariants_hold");
    bool covered = true;
    named_.for_each([this, &covered](uint64_t key, const Named &) {
        const uint32_t *const width = widths_.find(key >> index_bits);
        covered = covered && width != nullptr && *width > static_cast<uint32_t>(key & ((uint64_t{1} << index_bits) - 1u));
    });
    return covered && named_.invariants_hold() && widths_.invariants_hold() && held_.invariants_hold();
}

}
