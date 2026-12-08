#include "executor/vulkan/recorded_passes.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

const VkRenderPassMultiviewCreateInfo *multiview_chained(const void *next)
{
    AV_SCOPE("multiview_chained");
    for (const auto *link = static_cast<const VkBaseInStructure *>(next); link != nullptr; link = link->pNext)
        if (link->sType == VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO)
            return reinterpret_cast<const VkRenderPassMultiviewCreateInfo *>(link);
    return nullptr;
}

const VkCommandBufferInheritanceRenderingInfo *rendering_chained(const void *next)
{
    AV_SCOPE("rendering_chained");
    for (const auto *link = static_cast<const VkBaseInStructure *>(next); link != nullptr; link = link->pNext)
        if (link->sType == VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO)
            return reinterpret_cast<const VkCommandBufferInheritanceRenderingInfo *>(link);
    return nullptr;
}

}

RecordedPasses::RecordedPasses(BlockSource &blocks)
    : blocks_(blocks), pool_(blocks), passes_(blocks, Pool::paged), recordings_(blocks, Pool::paged)
{
    AV_SCOPE("RecordedPasses::RecordedPasses");
}

RecordedPasses::Pass::Pass(BlockSource &blocks, uint64_t device) : masks_(blocks, Pool::paged), device_(device)
{
    AV_SCOPE("RecordedPasses::Pass::Pass");
}

// A pass made without VkRenderPassMultiviewCreateInfo, or with one naming no subpass, renders one view everywhere.
Status RecordedPasses::take(uint64_t pass, uint64_t device, const VkRenderPassCreateInfo &create)
{
    AV_SCOPE("RecordedPasses::take");
    const VkRenderPassMultiviewCreateInfo *const views = multiview_chained(create.pNext);
    if (views == nullptr || views->subpassCount == 0u || views->pViewMasks == nullptr)
        return keep(pass, device, nullptr, 0u, create.subpassCount);
    if (views->subpassCount != create.subpassCount) return Status::invalid_parameter;
    return keep(pass, device, views->pViewMasks, sizeof(uint32_t), create.subpassCount);
}

Status RecordedPasses::take(uint64_t pass, uint64_t device, const VkRenderPassCreateInfo2 &create)
{
    AV_SCOPE("RecordedPasses::take");
    if (create.subpassCount != 0u && create.pSubpasses == nullptr) return Status::invalid_parameter;
    const uint32_t *const masks = create.subpassCount != 0u ? &create.pSubpasses[0].viewMask : nullptr;
    return keep(pass, device, masks, sizeof(VkSubpassDescription2), create.subpassCount);
}

Status RecordedPasses::keep(uint64_t pass, uint64_t device, const uint32_t *masks, uint32_t stride, uint32_t count)
{
    AV_SCOPE("RecordedPasses::keep");
    if (pass == 0u) return Status::invalid_parameter;
    forget_pass(pass);
    Pass *kept = nullptr;
    if (pool_.create(kept, blocks_, device) != Status::ok) return Status::no_memory;
    Status held = kept->masks_.reserve(count);
    for (uint32_t at = 0u; at < count && held == Status::ok; at++) {
        uint32_t mask = 0u;
        if (masks != nullptr)
            __builtin_memcpy(&mask, reinterpret_cast<const uint8_t *>(masks) + uint64_t{stride} * at, sizeof mask);
        held = kept->masks_.append(mask);
    }
    uint32_t slot = 0u;
    if (held == Status::ok) held = passes_.insert(pass, kept, slot);
    if (held != Status::ok) static_cast<void>(pool_.destroy(kept));
    return held;
}

void RecordedPasses::forget_pass(uint64_t pass)
{
    AV_SCOPE("RecordedPasses::forget_pass");
    Pass *kept = nullptr;
    if (passes_.take(pass, kept)) static_cast<void>(pool_.destroy(kept));
}

void RecordedPasses::forget_device(uint64_t device)
{
    AV_SCOPE("RecordedPasses::forget_device");
    passes_.erase_if([&](uint64_t, Pass *&kept) {
        if (kept->device_ != device) return false;
        static_cast<void>(pool_.destroy(kept));
        return true;
    });
}

Status RecordedPasses::begin(uint64_t recording, uint64_t pass)
{
    AV_SCOPE("RecordedPasses::begin");
    return enter(recording, pass, 0u);
}

Status RecordedPasses::enter(uint64_t recording, uint64_t pass, uint32_t subpass)
{
    AV_SCOPE("RecordedPasses::enter");
    Pass *const *const kept = passes_.find(pass);
    if (kept == nullptr || subpass >= (*kept)->masks_.size()) {
        forget_recording(recording);
        return Status::invalid_parameter;
    }
    return stand(recording, Recording{pass, subpass, (*kept)->masks_.at(subpass)});
}

Status RecordedPasses::render(uint64_t recording, uint32_t view_mask)
{
    AV_SCOPE("RecordedPasses::render");
    return stand(recording, Recording{0u, 0u, view_mask});
}

// A secondary recording continues the subpass or rendering its inheritance names; any other begin starts outside a
// render pass.
Status RecordedPasses::inherit(uint64_t recording, const VkCommandBufferBeginInfo &begin)
{
    AV_SCOPE("RecordedPasses::inherit");
    forget_recording(recording);
    const VkCommandBufferInheritanceInfo *const inherited = begin.pInheritanceInfo;
    if ((begin.flags & VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT) == 0u || inherited == nullptr) return Status::ok;
    if (inherited->renderPass != VK_NULL_HANDLE)
        return enter(recording, reinterpret_cast<uint64_t>(inherited->renderPass), inherited->subpass);
    const VkCommandBufferInheritanceRenderingInfo *const rendering = rendering_chained(inherited->pNext);
    return rendering != nullptr ? render(recording, rendering->viewMask) : Status::ok;
}

Status RecordedPasses::stand(uint64_t recording, const Recording &at)
{
    AV_SCOPE("RecordedPasses::stand");
    Recording *const known = recordings_.find(recording);
    if (known != nullptr) {
        *known = at;
        return Status::ok;
    }
    uint32_t slot = 0u;
    return recordings_.insert(recording, at, slot);
}

bool RecordedPasses::next(uint64_t recording)
{
    AV_SCOPE("RecordedPasses::next");
    Recording *const known = recordings_.find(recording);
    if (known == nullptr || known->pass_ == 0u) return false;
    Pass *const *const kept = passes_.find(known->pass_);
    if (kept == nullptr || known->subpass_ + 1u >= (*kept)->masks_.size()) return false;
    known->subpass_++;
    known->mask_ = (*kept)->masks_.at(known->subpass_);
    return true;
}

void RecordedPasses::end(uint64_t recording)
{
    AV_SCOPE("RecordedPasses::end");
    forget_recording(recording);
}

void RecordedPasses::forget_recording(uint64_t recording)
{
    AV_SCOPE("RecordedPasses::forget_recording");
    static_cast<void>(recordings_.erase(recording));
}

void RecordedPasses::clear()
{
    AV_SCOPE("RecordedPasses::clear");
    recordings_.clear();
    passes_.clear();
    pool_.destroy_all();
}

uint32_t RecordedPasses::views(uint64_t recording) const
{
    AV_SCOPE("RecordedPasses::views");
    const Recording *const known = recordings_.find(recording);
    if (known == nullptr || known->mask_ == 0u) return 1u;
    return static_cast<uint32_t>(__builtin_popcount(known->mask_));
}

uint32_t RecordedPasses::passes() const
{
    AV_SCOPE("RecordedPasses::passes");
    return passes_.count();
}

uint32_t RecordedPasses::recordings() const
{
    AV_SCOPE("RecordedPasses::recordings");
    return recordings_.count();
}

bool RecordedPasses::invariants_hold() const
{
    AV_SCOPE("RecordedPasses::invariants_hold");
    bool sound = passes_.invariants_hold() && recordings_.invariants_hold() && pool_.live() == passes_.count();
    passes_.for_each([&sound](uint64_t, Pass *const &kept) { sound = sound && kept->masks_.invariants_hold(); });
    return sound;
}

}
