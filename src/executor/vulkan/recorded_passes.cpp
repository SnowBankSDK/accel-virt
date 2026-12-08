#include "executor/vulkan/recorded_passes.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/generated/vulkan/vk_format_layout.h"

namespace av {

namespace {

const VkBaseInStructure *chained(const void *next, VkStructureType wanted)
{
    AV_SCOPE("chained");
    for (const auto *link = static_cast<const VkBaseInStructure *>(next); link != nullptr; link = link->pNext)
        if (link->sType == wanted) return link;
    return nullptr;
}

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

bool stenciled(VkFormat format)
{
    AV_SCOPE("stenciled");
    vkproto::FormatLayout layout = {};
    return vkproto::format_layout(format, VK_IMAGE_ASPECT_STENCIL_BIT, layout);
}

// A begin gives a clear value for every attachment up to the last one whose load op, or whose stencil load op on a
// format with stencil, clears it (VUID-VkRenderPassBeginInfo-clearValueCount-00902).
template <typename Attachment>
bool clears_needed(const Attachment *attachments, uint32_t count, uint32_t &needed)
{
    AV_SCOPE("clears_needed");
    needed = 0u;
    if (count != 0u && attachments == nullptr) return false;
    for (uint32_t at = 0u; at < count; at++) {
        const Attachment &attachment = attachments[at];
        if (attachment.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR ||
            (attachment.stencilLoadOp == VK_ATTACHMENT_LOAD_OP_CLEAR && stenciled(attachment.format)))
            needed = at + 1u;
    }
    return true;
}

bool views_named(const VkImageView *views, uint32_t count)
{
    AV_SCOPE("views_named");
    if (count != 0u && views == nullptr) return false;
    for (uint32_t at = 0u; at < count; at++)
        if (views[at] == VK_NULL_HANDLE) return false;
    return true;
}

}

RecordedPasses::RecordedPasses(BlockSource &blocks)
    : blocks_(blocks), pool_(blocks), passes_(blocks, Pool::paged), framebuffers_(blocks, Pool::paged),
      recordings_(blocks, Pool::paged)
{
    AV_SCOPE("RecordedPasses::RecordedPasses");
}

RecordedPasses::Pass::Pass(BlockSource &blocks, const Shape &shape) : masks_(blocks, Pool::paged), shape_(shape)
{
    AV_SCOPE("RecordedPasses::Pass::Pass");
}

// A pass made without VkRenderPassMultiviewCreateInfo, or with one naming no subpass, renders one view everywhere.
Status RecordedPasses::take(uint64_t pass, uint64_t device, const VkRenderPassCreateInfo &create)
{
    AV_SCOPE("RecordedPasses::take");
    Shape shape = {device, create.attachmentCount, 0u};
    if (!clears_needed(create.pAttachments, create.attachmentCount, shape.cleared_)) return Status::invalid_parameter;
    const auto *const views = reinterpret_cast<const VkRenderPassMultiviewCreateInfo *>(
        chained(create.pNext, VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO));
    if (views == nullptr || views->subpassCount == 0u || views->pViewMasks == nullptr)
        return keep(pass, shape, nullptr, 0u, create.subpassCount);
    if (views->subpassCount != create.subpassCount) return Status::invalid_parameter;
    return keep(pass, shape, views->pViewMasks, sizeof(uint32_t), create.subpassCount);
}

Status RecordedPasses::take(uint64_t pass, uint64_t device, const VkRenderPassCreateInfo2 &create)
{
    AV_SCOPE("RecordedPasses::take");
    Shape shape = {device, create.attachmentCount, 0u};
    if (!clears_needed(create.pAttachments, create.attachmentCount, shape.cleared_) ||
        (create.subpassCount != 0u && create.pSubpasses == nullptr))
        return Status::invalid_parameter;
    const uint32_t *const masks = create.subpassCount != 0u ? &create.pSubpasses[0].viewMask : nullptr;
    return keep(pass, shape, masks, sizeof(VkSubpassDescription2), create.subpassCount);
}

Status RecordedPasses::keep(uint64_t pass, const Shape &shape, const uint32_t *masks, uint32_t stride, uint32_t count)
{
    AV_SCOPE("RecordedPasses::keep");
    if (pass == 0u) return Status::invalid_parameter;
    forget(pass);
    Pass *kept = nullptr;
    if (pool_.create(kept, blocks_, shape) != Status::ok) return Status::no_memory;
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

// A framebuffer holds as many attachments as its pass (VUID-VkFramebufferCreateInfo-attachmentCount-00876); an
// imageless one describes all of them or none (VUID-VkFramebufferCreateInfo-flags-03191) and any other names a view
// for each (VUID-VkFramebufferCreateInfo-flags-02778).
bool RecordedPasses::frames(const VkFramebufferCreateInfo &create) const
{
    AV_SCOPE("RecordedPasses::frames");
    Pass *const *const kept = passes_.find(number(create.renderPass));
    if (kept == nullptr || create.attachmentCount != (*kept)->shape_.attachments_) return false;
    if ((create.flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) == 0u)
        return views_named(create.pAttachments, create.attachmentCount);
    const auto *const described = reinterpret_cast<const VkFramebufferAttachmentsCreateInfo *>(
        chained(create.pNext, VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENTS_CREATE_INFO));
    return described != nullptr &&
           (described->attachmentImageInfoCount == 0u || described->attachmentImageInfoCount == create.attachmentCount);
}

Status RecordedPasses::take(uint64_t framebuffer, uint64_t device, const VkFramebufferCreateInfo &create)
{
    AV_SCOPE("RecordedPasses::take");
    if (framebuffer == 0u) return Status::invalid_parameter;
    forget(framebuffer);
    const Framebuffer kept = {device, create.attachmentCount, (create.flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) != 0u};
    uint32_t          slot = 0u;
    return framebuffers_.insert(framebuffer, kept, slot);
}

bool RecordedPasses::has_subpass(uint64_t pass, uint32_t subpass) const
{
    AV_SCOPE("RecordedPasses::has_subpass");
    Pass *const *const kept = passes_.find(pass);
    return kept != nullptr && subpass < (*kept)->masks_.size();
}

void RecordedPasses::forget(uint64_t made)
{
    AV_SCOPE("RecordedPasses::forget");
    Pass *kept = nullptr;
    if (passes_.take(made, kept)) static_cast<void>(pool_.destroy(kept));
    static_cast<void>(framebuffers_.erase(made));
}

void RecordedPasses::forget_device(uint64_t device)
{
    AV_SCOPE("RecordedPasses::forget_device");
    passes_.erase_if([&](uint64_t, Pass *&kept) {
        if (kept->shape_.device_ != device) return false;
        static_cast<void>(pool_.destroy(kept));
        return true;
    });
    framebuffers_.erase_if([device](uint64_t, Framebuffer &kept) { return kept.device_ == device; });
}

Status RecordedPasses::begin(uint64_t recording, const VkRenderPassBeginInfo &begin)
{
    AV_SCOPE("RecordedPasses::begin");
    const uint64_t           pass = number(begin.renderPass);
    Pass *const *const       kept = passes_.find(pass);
    const Framebuffer *const framebuffer = framebuffers_.find(number(begin.framebuffer));
    if (kept == nullptr || framebuffer == nullptr || !(*kept)->begun_by(begin, *framebuffer)) {
        forget_recording(recording);
        return Status::invalid_parameter;
    }
    return enter(recording, pass, 0u);
}

bool RecordedPasses::Pass::frames(const Framebuffer &framebuffer) const
{
    AV_SCOPE("RecordedPasses::Pass::frames");
    return framebuffer.attachments_ == shape_.attachments_;
}

// The driver takes a view and, where a load op clears, a clear value for each of the pass's attachments, the views of an
// imageless framebuffer from the begin, and indexes the pass's attachments and subpasses by the begin's sample
// locations (VUID-VkAttachmentSampleLocationsEXT-attachmentIndex-01531, VUID-VkSubpassSampleLocationsEXT-subpassIndex-01532).
bool RecordedPasses::Pass::begun_by(const VkRenderPassBeginInfo &begin, const Framebuffer &framebuffer) const
{
    AV_SCOPE("RecordedPasses::Pass::begun_by");
    if (!frames(framebuffer) || begin.clearValueCount < shape_.cleared_ ||
        (shape_.cleared_ != 0u && begin.pClearValues == nullptr))
        return false;
    const auto *const locations = reinterpret_cast<const VkRenderPassSampleLocationsBeginInfoEXT *>(
        chained(begin.pNext, VK_STRUCTURE_TYPE_RENDER_PASS_SAMPLE_LOCATIONS_BEGIN_INFO_EXT));
    if (locations != nullptr && !located(*locations)) return false;
    if (!framebuffer.imageless_ || shape_.attachments_ == 0u) return true;
    const auto *const views = reinterpret_cast<const VkRenderPassAttachmentBeginInfo *>(
        chained(begin.pNext, VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO));
    return views != nullptr && views->attachmentCount == shape_.attachments_ &&
           views_named(views->pAttachments, views->attachmentCount);
}

bool RecordedPasses::Pass::located(const VkRenderPassSampleLocationsBeginInfoEXT &locations) const
{
    AV_SCOPE("RecordedPasses::Pass::located");
    const uint32_t initial = locations.attachmentInitialSampleLocationsCount;
    const uint32_t after = locations.postSubpassSampleLocationsCount;
    if ((initial != 0u && locations.pAttachmentInitialSampleLocations == nullptr) ||
        (after != 0u && locations.pPostSubpassSampleLocations == nullptr))
        return false;
    for (uint32_t at = 0u; at < initial; at++)
        if (locations.pAttachmentInitialSampleLocations[at].attachmentIndex >= shape_.attachments_) return false;
    for (uint32_t at = 0u; at < after; at++)
        if (locations.pPostSubpassSampleLocations[at].subpassIndex >= masks_.size()) return false;
    return true;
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
    if (inherited->renderPass != VK_NULL_HANDLE) {
        if (!continues(*inherited)) return Status::invalid_parameter;
        return enter(recording, number(inherited->renderPass), inherited->subpass);
    }
    const auto *const rendering = reinterpret_cast<const VkCommandBufferInheritanceRenderingInfo *>(
        chained(inherited->pNext, VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO));
    return rendering != nullptr ? render(recording, rendering->viewMask) : Status::ok;
}

// A secondary may name the framebuffer it runs in, which a driver then reads the subpass's views from.
bool RecordedPasses::continues(const VkCommandBufferInheritanceInfo &inherited) const
{
    AV_SCOPE("RecordedPasses::continues");
    if (inherited.framebuffer == VK_NULL_HANDLE) return true;
    Pass *const *const       kept = passes_.find(number(inherited.renderPass));
    const Framebuffer *const framebuffer = framebuffers_.find(number(inherited.framebuffer));
    return kept != nullptr && framebuffer != nullptr && (*kept)->frames(*framebuffer);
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
    framebuffers_.clear();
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

uint32_t RecordedPasses::framebuffers() const
{
    AV_SCOPE("RecordedPasses::framebuffers");
    return framebuffers_.count();
}

uint32_t RecordedPasses::recordings() const
{
    AV_SCOPE("RecordedPasses::recordings");
    return recordings_.count();
}

bool RecordedPasses::invariants_hold() const
{
    AV_SCOPE("RecordedPasses::invariants_hold");
    bool sound = passes_.invariants_hold() && framebuffers_.invariants_hold() && recordings_.invariants_hold() &&
                 pool_.live() == passes_.count();
    passes_.for_each([&sound](uint64_t, Pass *const &kept) {
        sound = sound && kept->masks_.invariants_hold() && kept->shape_.cleared_ <= kept->shape_.attachments_;
    });
    return sound;
}

}
