#include "executor/vulkan/pipeline_state_bounds.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr VkSampleCountFlags every_sample_count = 0x7Fu;
constexpr VkGraphicsPipelineLibraryFlagsEXT every_part =
    VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT | VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT |
    VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT | VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT;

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

bool dynamic(const VkPipelineDynamicStateCreateInfo *dynamics, VkDynamicState wanted)
{
    AV_SCOPE("dynamic");
    if (dynamics == nullptr || dynamics->pDynamicStates == nullptr) return false;
    for (uint32_t at = 0u; at < dynamics->dynamicStateCount; at++)
        if (dynamics->pDynamicStates[at] == wanted) return true;
    return false;
}

VkGraphicsPipelineLibraryFlagsEXT parts_of(const VkGraphicsPipelineCreateInfo &create)
{
    AV_SCOPE("parts_of");
    const auto *const library = reinterpret_cast<const VkGraphicsPipelineLibraryCreateInfoEXT *>(
        chained(create.pNext, VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT));
    return library != nullptr ? library->flags : every_part;
}

// Rasterization is statically disabled only by pre-rasterization state this create info carries. A library without
// that part has its rasterization state ignored, so whatever that state says, the library's fragment state is the
// state the driver builds from and is bounded like any other.
bool discards(const VkGraphicsPipelineCreateInfo &create, VkGraphicsPipelineLibraryFlagsEXT parts)
{
    AV_SCOPE("discards");
    if ((parts & VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT) == 0u) return false;
    const VkPipelineRasterizationStateCreateInfo *const raster = create.pRasterizationState;
    return raster != nullptr && raster->rasterizerDiscardEnable != VK_FALSE &&
           !dynamic(create.pDynamicState, VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE);
}

}

PipelineStateBounds::PipelineStateBounds()
    : viewports_(0u), vertex_bindings_(0u), vertex_attributes_(0u), color_attachments_(0u), sets_(0u),
      dynamic_uniforms_(0u), dynamic_storage_(0u), feedback_buffers_(0u), descriptor_buffers_(0u),
      descriptor_alignment_(0u), sampler_range_(0u), resource_range_(0u), location_grid_{0u, 0u}, location_counts_(0u)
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
    sets_ = capped(limits.maxBoundDescriptorSets, most_sets);
    dynamic_uniforms_ = limits.maxDescriptorSetUniformBuffersDynamic;
    dynamic_storage_ = limits.maxDescriptorSetStorageBuffersDynamic;
    for (const auto *link = static_cast<const VkBaseInStructure *>(properties.pNext); link != nullptr; link = link->pNext) {
        if (link->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT) {
            const auto *const locations = reinterpret_cast<const VkPhysicalDeviceSampleLocationsPropertiesEXT *>(link);
            location_grid_ = locations->maxSampleLocationGridSize;
            location_counts_ = locations->sampleLocationSampleCounts & every_sample_count;
        } else if (link->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_PROPERTIES_EXT) {
            const auto *const feedback = reinterpret_cast<const VkPhysicalDeviceTransformFeedbackPropertiesEXT *>(link);
            feedback_buffers_ = capped(feedback->maxTransformFeedbackBuffers, most_feedback_buffers);
        } else if (link->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_PROPERTIES_EXT) {
            const auto *const buffers = reinterpret_cast<const VkPhysicalDeviceDescriptorBufferPropertiesEXT *>(link);
            descriptor_buffers_ = capped(buffers->maxDescriptorBufferBindings, most_descriptor_buffers);
            descriptor_alignment_ = buffers->descriptorBufferOffsetAlignment;
            sampler_range_ = buffers->maxSamplerDescriptorBufferRange;
            resource_range_ = buffers->maxResourceDescriptorBufferRange;
        }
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

// A begin's sample locations are copied into the same fixed state a dynamic set of them fills.
bool PipelineStateBounds::pass_locations(const VkRenderPassBeginInfo &begin) const
{
    AV_SCOPE("PipelineStateBounds::pass_locations");
    const auto *const locations = reinterpret_cast<const VkRenderPassSampleLocationsBeginInfoEXT *>(
        chained(begin.pNext, VK_STRUCTURE_TYPE_RENDER_PASS_SAMPLE_LOCATIONS_BEGIN_INFO_EXT));
    if (locations == nullptr) return true;
    const uint32_t initial = locations->attachmentInitialSampleLocationsCount;
    const uint32_t after = locations->postSubpassSampleLocationsCount;
    if ((initial != 0u && locations->pAttachmentInitialSampleLocations == nullptr) ||
        (after != 0u && locations->pPostSubpassSampleLocations == nullptr))
        return false;
    for (uint32_t at = 0u; at < initial; at++)
        if (!sample_locations(locations->pAttachmentInitialSampleLocations[at].sampleLocationsInfo)) return false;
    for (uint32_t at = 0u; at < after; at++)
        if (!sample_locations(locations->pPostSubpassSampleLocations[at].sampleLocationsInfo)) return false;
    return true;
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
    if ((create.subpassCount != 0u && create.pSubpasses == nullptr) ||
        (create.attachmentCount != 0u && create.pAttachments == nullptr))
        return false;
    for (uint32_t at = 0u; at < create.subpassCount; at++)
        if (!subpass(create.pSubpasses[at], create.attachmentCount)) return false;
    return dependencies(create) && pass_chain(create);
}

bool PipelineStateBounds::render_pass(const VkRenderPassCreateInfo2 &create) const
{
    AV_SCOPE("PipelineStateBounds::render_pass");
    if ((create.subpassCount != 0u && create.pSubpasses == nullptr) ||
        (create.attachmentCount != 0u && create.pAttachments == nullptr))
        return false;
    for (uint32_t at = 0u; at < create.subpassCount; at++)
        if (!subpass(create.pSubpasses[at], create.attachmentCount)) return false;
    return dependencies(create);
}

bool PipelineStateBounds::vertex_state(const VkPipelineVertexInputStateCreateInfo &state) const
{
    AV_SCOPE("PipelineStateBounds::vertex_state");
    const uint32_t bindings = state.vertexBindingDescriptionCount;
    const uint32_t attributes = state.vertexAttributeDescriptionCount;
    if (bindings > vertex_bindings_ || attributes > vertex_attributes_) return false;
    if ((bindings != 0u && state.pVertexBindingDescriptions == nullptr) ||
        (attributes != 0u && state.pVertexAttributeDescriptions == nullptr))
        return false;
    for (uint32_t at = 0u; at < bindings; at++)
        if (state.pVertexBindingDescriptions[at].binding >= vertex_bindings_) return false;
    for (uint32_t at = 0u; at < attributes; at++) {
        const VkVertexInputAttributeDescription &attribute = state.pVertexAttributeDescriptions[at];
        if (attribute.location >= vertex_attributes_ || attribute.binding >= vertex_bindings_) return false;
    }
    const auto *const divisors = reinterpret_cast<const VkPipelineVertexInputDivisorStateCreateInfo *>(
        chained(state.pNext, VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO));
    if (divisors == nullptr) return true;
    if (divisors->vertexBindingDivisorCount > vertex_bindings_ ||
        (divisors->vertexBindingDivisorCount != 0u && divisors->pVertexBindingDivisors == nullptr))
        return false;
    for (uint32_t at = 0u; at < divisors->vertexBindingDivisorCount; at++)
        if (divisors->pVertexBindingDivisors[at].binding >= vertex_bindings_) return false;
    return true;
}

bool PipelineStateBounds::viewport_state(const VkPipelineViewportStateCreateInfo &state,
                                         const VkPipelineDynamicStateCreateInfo *dynamics) const
{
    AV_SCOPE("PipelineStateBounds::viewport_state");
    if (state.viewportCount > viewports_ || state.scissorCount > viewports_) return false;
    const bool viewports_dynamic = dynamic(dynamics, VK_DYNAMIC_STATE_VIEWPORT) ||
                                   dynamic(dynamics, VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT);
    const bool scissors_dynamic = dynamic(dynamics, VK_DYNAMIC_STATE_SCISSOR) ||
                                  dynamic(dynamics, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT);
    if (state.viewportCount != 0u && state.pViewports == nullptr && !viewports_dynamic) return false;
    return state.scissorCount == 0u || state.pScissors != nullptr || scissors_dynamic;
}

bool PipelineStateBounds::multisample_state(const VkPipelineMultisampleStateCreateInfo &state,
                                            const VkPipelineDynamicStateCreateInfo *dynamics) const
{
    AV_SCOPE("PipelineStateBounds::multisample_state");
    const auto *const placed = reinterpret_cast<const VkPipelineSampleLocationsStateCreateInfoEXT *>(
        chained(state.pNext, VK_STRUCTURE_TYPE_PIPELINE_SAMPLE_LOCATIONS_STATE_CREATE_INFO_EXT));
    if (placed == nullptr || placed->sampleLocationsEnable == VK_FALSE ||
        dynamic(dynamics, VK_DYNAMIC_STATE_SAMPLE_LOCATIONS_EXT))
        return true;
    return sample_locations(placed->sampleLocationsInfo);
}

bool PipelineStateBounds::blend_state(const VkPipelineColorBlendStateCreateInfo &state,
                                      const VkPipelineDynamicStateCreateInfo *dynamics) const
{
    AV_SCOPE("PipelineStateBounds::blend_state");
    if (state.attachmentCount > color_attachments_) return false;
    const bool attachments_dynamic = dynamic(dynamics, VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT) &&
                                     dynamic(dynamics, VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT) &&
                                     dynamic(dynamics, VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT);
    if (state.attachmentCount != 0u && state.pAttachments == nullptr && !attachments_dynamic) return false;
    const auto *const writes = reinterpret_cast<const VkPipelineColorWriteCreateInfoEXT *>(
        chained(state.pNext, VK_STRUCTURE_TYPE_PIPELINE_COLOR_WRITE_CREATE_INFO_EXT));
    if (writes == nullptr) return true;
    return writes->attachmentCount <= color_attachments_ &&
           (writes->attachmentCount == 0u || writes->pColorWriteEnables != nullptr ||
            dynamic(dynamics, VK_DYNAMIC_STATE_COLOR_WRITE_ENABLE_EXT));
}

bool PipelineStateBounds::rendering_state(const VkGraphicsPipelineCreateInfo &create) const
{
    AV_SCOPE("PipelineStateBounds::rendering_state");
    const auto *const located = reinterpret_cast<const VkRenderingAttachmentLocationInfo *>(
        chained(create.pNext, VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_LOCATION_INFO));
    const auto *const indexed = reinterpret_cast<const VkRenderingInputAttachmentIndexInfo *>(
        chained(create.pNext, VK_STRUCTURE_TYPE_RENDERING_INPUT_ATTACHMENT_INDEX_INFO));
    if ((located != nullptr && !attachment_locations(*located)) || (indexed != nullptr && !input_indices(*indexed)))
        return false;
    if (create.renderPass != VK_NULL_HANDLE) return true;
    const auto *const rendering = reinterpret_cast<const VkPipelineRenderingCreateInfo *>(
        chained(create.pNext, VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO));
    return rendering == nullptr || (rendering->colorAttachmentCount <= color_attachments_ &&
                                    (rendering->colorAttachmentCount == 0u || rendering->pColorAttachmentFormats != nullptr));
}

bool PipelineStateBounds::graphics(const VkGraphicsPipelineCreateInfo &create) const
{
    AV_SCOPE("PipelineStateBounds::graphics");
    const VkGraphicsPipelineLibraryFlagsEXT parts = parts_of(create);
    const VkPipelineDynamicStateCreateInfo *const dynamics = create.pDynamicState;
    if ((parts & VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT) != 0u && create.pVertexInputState != nullptr &&
        !dynamic(dynamics, VK_DYNAMIC_STATE_VERTEX_INPUT_EXT) && !vertex_state(*create.pVertexInputState))
        return false;
    if (!rendering_state(create)) return false;
    if (discards(create, parts)) return true;
    if ((parts & VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT) != 0u && create.pViewportState != nullptr &&
        !viewport_state(*create.pViewportState, dynamics))
        return false;
    const VkGraphicsPipelineLibraryFlagsEXT fragment =
        VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT | VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT;
    if ((parts & fragment) != 0u && create.pMultisampleState != nullptr &&
        !multisample_state(*create.pMultisampleState, dynamics))
        return false;
    return (parts & VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT) == 0u ||
           create.pColorBlendState == nullptr || blend_state(*create.pColorBlendState, dynamics);
}

bool PipelineStateBounds::vertex_buffers(uint32_t first, uint32_t count) const
{
    AV_SCOPE("PipelineStateBounds::vertex_buffers");
    return fits(first, count, vertex_bindings_);
}

bool PipelineStateBounds::feedback_buffers(uint32_t first, uint32_t count) const
{
    AV_SCOPE("PipelineStateBounds::feedback_buffers");
    return fits(first, count, feedback_buffers_);
}

bool PipelineStateBounds::pipeline_layout(uint32_t sets, uint64_t dynamic_uniforms, uint64_t dynamic_storage) const
{
    AV_SCOPE("PipelineStateBounds::pipeline_layout");
    return sets <= sets_ && dynamic_uniforms <= dynamic_uniforms_ && dynamic_storage <= dynamic_storage_;
}

bool PipelineStateBounds::descriptor_buffers(uint32_t count) const
{
    AV_SCOPE("PipelineStateBounds::descriptor_buffers");
    return count <= descriptor_buffers_;
}

// A set placed at offset in a bound descriptor buffer with room bytes from the binding's address to the buffer's end
// occupies footprint bytes from there; every one of them must lie inside that buffer and within the range the device
// addresses from a binding of the kind the buffer was bound as.
bool PipelineStateBounds::descriptor_placement(uint64_t offset, uint64_t footprint, uint64_t room,
                                               VkBufferUsageFlags2 usage) const
{
    AV_SCOPE("PipelineStateBounds::descriptor_placement");
    if (descriptor_alignment_ == 0u || offset % descriptor_alignment_ != 0u || offset > room || footprint > room - offset)
        return false;
    const uint64_t reach = offset + footprint;
    if ((usage & VK_BUFFER_USAGE_2_SAMPLER_DESCRIPTOR_BUFFER_BIT_EXT) != 0u && reach > sampler_range_) return false;
    return (usage & VK_BUFFER_USAGE_2_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT) == 0u || reach <= resource_range_;
}

bool PipelineStateBounds::invariants_hold() const
{
    AV_SCOPE("PipelineStateBounds::invariants_hold");
    return viewports_ <= most_viewports && vertex_bindings_ <= most_vertex_bindings &&
           vertex_attributes_ <= most_vertex_attributes && color_attachments_ <= most_color_attachments &&
           sets_ <= most_sets && feedback_buffers_ <= most_feedback_buffers &&
           descriptor_buffers_ <= most_descriptor_buffers &&
           (location_counts_ & ~every_sample_count) == 0u;
}

}
