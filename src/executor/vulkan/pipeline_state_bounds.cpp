#include "executor/vulkan/pipeline_state_bounds.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr VkSampleCountFlags every_sample_count = 0x7Fu;

bool fits(uint32_t first, uint32_t count, uint32_t most)
{
    AV_SCOPE("fits");
    return first <= most && count <= most - first;
}

uint32_t capped(uint32_t learnt, uint32_t most)
{
    AV_SCOPE("capped");
    return learnt < most ? learnt : most;
}

bool names_attachment(uint32_t attachment, uint32_t attachments)
{
    AV_SCOPE("names_attachment");
    return attachment == VK_ATTACHMENT_UNUSED || attachment < attachments;
}

bool names_subpass(uint32_t subpass, uint32_t subpasses)
{
    AV_SCOPE("names_subpass");
    return subpass == VK_SUBPASS_EXTERNAL || subpass < subpasses;
}

const VkBaseInStructure *chained(const void *next, VkStructureType wanted)
{
    AV_SCOPE("chained");
    for (const auto *link = static_cast<const VkBaseInStructure *>(next); link != nullptr; link = link->pNext)
        if (link->sType == wanted) return link;
    return nullptr;
}

template <typename Reference>
bool references(const Reference *named, uint32_t count, uint32_t attachments)
{
    AV_SCOPE("references");
    if (count != 0u && named == nullptr) return false;
    for (uint32_t at = 0u; at < count; at++)
        if (!names_attachment(named[at].attachment, attachments)) return false;
    return true;
}

template <typename Subpass>
bool subpass_references(const Subpass &described, uint32_t attachments)
{
    AV_SCOPE("subpass_references");
    if (!references(described.pInputAttachments, described.inputAttachmentCount, attachments) ||
        !references(described.pColorAttachments, described.colorAttachmentCount, attachments))
        return false;
    if (described.pResolveAttachments != nullptr &&
        !references(described.pResolveAttachments, described.colorAttachmentCount, attachments))
        return false;
    if (described.pDepthStencilAttachment != nullptr &&
        !names_attachment(described.pDepthStencilAttachment->attachment, attachments))
        return false;
    if (described.preserveAttachmentCount != 0u && described.pPreserveAttachments == nullptr) return false;
    for (uint32_t at = 0u; at < described.preserveAttachmentCount; at++)
        if (described.pPreserveAttachments[at] >= attachments) return false;
    return true;
}

template <typename Create>
bool dependencies(const Create &create)
{
    AV_SCOPE("dependencies");
    if (create.dependencyCount != 0u && create.pDependencies == nullptr) return false;
    for (uint32_t at = 0u; at < create.dependencyCount; at++) {
        const auto &dependency = create.pDependencies[at];
        if (!names_subpass(dependency.srcSubpass, create.subpassCount) ||
            !names_subpass(dependency.dstSubpass, create.subpassCount))
            return false;
    }
    return true;
}

}

PipelineStateBounds::PipelineStateBounds()
    : viewports_(0u), vertex_bindings_(0u), vertex_attributes_(0u), color_attachments_(0u), location_grid_{0u, 0u},
      location_counts_(0u)
{
    AV_SCOPE("PipelineStateBounds::PipelineStateBounds");
}

void PipelineStateBounds::learn(const VkPhysicalDeviceProperties2 &properties)
{
    AV_SCOPE("PipelineStateBounds::learn");
    const VkPhysicalDeviceLimits &limits = properties.properties.limits;
    viewports_ = capped(limits.maxViewports, most_viewports);
    vertex_bindings_ = capped(limits.maxVertexInputBindings, most_vertex_bindings);
    vertex_attributes_ = capped(limits.maxVertexInputAttributes, most_vertex_attributes);
    color_attachments_ = capped(limits.maxColorAttachments, most_color_attachments);
    for (const auto *link = static_cast<const VkBaseInStructure *>(properties.pNext); link != nullptr; link = link->pNext) {
        if (link->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT) continue;
        const auto *const locations = reinterpret_cast<const VkPhysicalDeviceSampleLocationsPropertiesEXT *>(link);
        location_grid_ = locations->maxSampleLocationGridSize;
        location_counts_ = locations->sampleLocationSampleCounts & every_sample_count;
    }
}

bool PipelineStateBounds::viewports(uint32_t first, uint32_t count) const
{
    AV_SCOPE("PipelineStateBounds::viewports");
    return fits(first, count, viewports_);
}

bool PipelineStateBounds::vertex_input(const VkVertexInputBindingDescription2EXT *bindings, uint32_t binding_count,
                                       const VkVertexInputAttributeDescription2EXT *attributes,
                                       uint32_t attribute_count) const
{
    AV_SCOPE("PipelineStateBounds::vertex_input");
    if (binding_count > vertex_bindings_ || attribute_count > vertex_attributes_) return false;
    if ((binding_count != 0u && bindings == nullptr) || (attribute_count != 0u && attributes == nullptr)) return false;
    for (uint32_t at = 0u; at < binding_count; at++)
        if (bindings[at].binding >= vertex_bindings_) return false;
    for (uint32_t at = 0u; at < attribute_count; at++)
        if (attributes[at].location >= vertex_attributes_ || attributes[at].binding >= vertex_bindings_) return false;
    return true;
}

bool PipelineStateBounds::attachments(uint32_t first, uint32_t count) const
{
    AV_SCOPE("PipelineStateBounds::attachments");
    return fits(first, count, color_attachments_);
}

bool PipelineStateBounds::sample_locations(const VkSampleLocationsInfoEXT &locations) const
{
    AV_SCOPE("PipelineStateBounds::sample_locations");
    const VkSampleCountFlags per_pixel = locations.sampleLocationsPerPixel;
    if (per_pixel == 0u || (per_pixel & (per_pixel - 1u)) != 0u || (per_pixel & location_counts_) == 0u) return false;
    const VkExtent2D grid = locations.sampleLocationGridSize;
    if (grid.width > location_grid_.width || grid.height > location_grid_.height) return false;
    const uint64_t wanted = uint64_t{per_pixel} * grid.width * grid.height;
    return wanted <= most_sample_locations && locations.sampleLocationsCount == wanted &&
           (wanted == 0u || locations.pSampleLocations != nullptr);
}

bool PipelineStateBounds::attachment_locations(const VkRenderingAttachmentLocationInfo &locations) const
{
    AV_SCOPE("PipelineStateBounds::attachment_locations");
    if (locations.colorAttachmentCount > color_attachments_) return false;
    if (locations.pColorAttachmentLocations == nullptr) return true;
    for (uint32_t at = 0u; at < locations.colorAttachmentCount; at++) {
        const uint32_t location = locations.pColorAttachmentLocations[at];
        if (location != VK_ATTACHMENT_UNUSED && location >= color_attachments_) return false;
    }
    return true;
}

bool PipelineStateBounds::input_indices(const VkRenderingInputAttachmentIndexInfo &indices) const
{
    AV_SCOPE("PipelineStateBounds::input_indices");
    return indices.colorAttachmentCount <= color_attachments_;
}

bool PipelineStateBounds::rendering(const VkRenderingInfo &rendering) const
{
    AV_SCOPE("PipelineStateBounds::rendering");
    return rendering.colorAttachmentCount <= color_attachments_ &&
           (rendering.colorAttachmentCount == 0u || rendering.pColorAttachments != nullptr);
}

bool PipelineStateBounds::clears(const VkClearAttachment *clears, uint32_t count) const
{
    AV_SCOPE("PipelineStateBounds::clears");
    if (count != 0u && clears == nullptr) return false;
    for (uint32_t at = 0u; at < count; at++) {
        const VkClearAttachment &clear = clears[at];
        if ((clear.aspectMask & VK_IMAGE_ASPECT_COLOR_BIT) == 0u) continue;
        if (clear.colorAttachment != VK_ATTACHMENT_UNUSED && clear.colorAttachment >= color_attachments_) return false;
    }
    return true;
}

bool PipelineStateBounds::subpass(const VkSubpassDescription &described, uint32_t attachments) const
{
    AV_SCOPE("PipelineStateBounds::subpass");
    return described.colorAttachmentCount <= color_attachments_ && subpass_references(described, attachments);
}

bool PipelineStateBounds::subpass(const VkSubpassDescription2 &described, uint32_t attachments) const
{
    AV_SCOPE("PipelineStateBounds::subpass");
    if (described.colorAttachmentCount > color_attachments_ || !subpass_references(described, attachments)) return false;
    const auto *const resolve = reinterpret_cast<const VkSubpassDescriptionDepthStencilResolve *>(
        chained(described.pNext, VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE));
    if (resolve != nullptr && resolve->pDepthStencilResolveAttachment != nullptr &&
        !names_attachment(resolve->pDepthStencilResolveAttachment->attachment, attachments))
        return false;
    const auto *const rate = reinterpret_cast<const VkFragmentShadingRateAttachmentInfoKHR *>(
        chained(described.pNext, VK_STRUCTURE_TYPE_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR));
    return rate == nullptr || rate->pFragmentShadingRateAttachment == nullptr ||
           names_attachment(rate->pFragmentShadingRateAttachment->attachment, attachments);
}

bool PipelineStateBounds::pass_chain(const VkRenderPassCreateInfo &create) const
{
    AV_SCOPE("PipelineStateBounds::pass_chain");
    const auto *const views = reinterpret_cast<const VkRenderPassMultiviewCreateInfo *>(
        chained(create.pNext, VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO));
    if (views != nullptr && ((views->subpassCount != 0u && views->subpassCount != create.subpassCount) ||
                             (views->dependencyCount != 0u && views->dependencyCount != create.dependencyCount)))
        return false;
    const auto *const aspects = reinterpret_cast<const VkRenderPassInputAttachmentAspectCreateInfo *>(
        chained(create.pNext, VK_STRUCTURE_TYPE_RENDER_PASS_INPUT_ATTACHMENT_ASPECT_CREATE_INFO));
    if (aspects == nullptr) return true;
    if (aspects->aspectReferenceCount != 0u && aspects->pAspectReferences == nullptr) return false;
    for (uint32_t at = 0u; at < aspects->aspectReferenceCount; at++) {
        const VkInputAttachmentAspectReference &named = aspects->pAspectReferences[at];
        if (named.subpass >= create.subpassCount ||
            named.inputAttachmentIndex >= create.pSubpasses[named.subpass].inputAttachmentCount)
            return false;
    }
    return true;
}

bool PipelineStateBounds::render_pass(const VkRenderPassCreateInfo &create) const
{
    AV_SCOPE("PipelineStateBounds::render_pass");
    if (create.subpassCount != 0u && create.pSubpasses == nullptr) return false;
    for (uint32_t at = 0u; at < create.subpassCount; at++)
        if (!subpass(create.pSubpasses[at], create.attachmentCount)) return false;
    return dependencies(create) && pass_chain(create);
}

bool PipelineStateBounds::render_pass(const VkRenderPassCreateInfo2 &create) const
{
    AV_SCOPE("PipelineStateBounds::render_pass");
    if (create.subpassCount != 0u && create.pSubpasses == nullptr) return false;
    for (uint32_t at = 0u; at < create.subpassCount; at++)
        if (!subpass(create.pSubpasses[at], create.attachmentCount)) return false;
    return dependencies(create);
}

bool PipelineStateBounds::invariants_hold() const
{
    AV_SCOPE("PipelineStateBounds::invariants_hold");
    return viewports_ <= most_viewports && vertex_bindings_ <= most_vertex_bindings &&
           vertex_attributes_ <= most_vertex_attributes && color_attachments_ <= most_color_attachments &&
           (location_counts_ & ~every_sample_count) == 0u;
}

}
