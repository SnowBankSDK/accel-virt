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

bool PipelineStateBounds::invariants_hold() const
{
    AV_SCOPE("PipelineStateBounds::invariants_hold");
    return viewports_ <= most_viewports && vertex_bindings_ <= most_vertex_bindings &&
           vertex_attributes_ <= most_vertex_attributes && color_attachments_ <= most_color_attachments &&
           (location_counts_ & ~every_sample_count) == 0u;
}

}
