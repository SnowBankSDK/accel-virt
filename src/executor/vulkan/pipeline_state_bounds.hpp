#ifndef AV_PIPELINE_STATE_BOUNDS_HPP
#define AV_PIPELINE_STATE_BOUNDS_HPP

#include <vulkan/vulkan.h>

#include <stdint.h>

namespace av {

// Drivers keep graphics state in fixed arrays sized by these limits and check guest indices with asserts only.
class PipelineStateBounds {
public:
    static constexpr uint32_t most_viewports = 16u;
    static constexpr uint32_t most_vertex_bindings = 32u;
    static constexpr uint32_t most_vertex_attributes = 32u;
    static constexpr uint32_t most_color_attachments = 8u;
    static constexpr uint32_t most_sample_locations = 32u;
    static constexpr uint32_t most_sets = 32u;
    static constexpr uint32_t most_feedback_buffers = 4u;
    static constexpr uint32_t most_descriptor_buffers = 32u;

    PipelineStateBounds();
    PipelineStateBounds(const PipelineStateBounds &) = delete;
    PipelineStateBounds &operator=(const PipelineStateBounds &) = delete;

    void learn(const VkPhysicalDeviceProperties2 &properties);
    bool viewports(uint32_t first, uint32_t count) const;
    bool vertex_input(const VkVertexInputBindingDescription2EXT *bindings, uint32_t binding_count,
                      const VkVertexInputAttributeDescription2EXT *attributes, uint32_t attribute_count) const;
    bool attachments(uint32_t first, uint32_t count) const;
    bool sample_locations(const VkSampleLocationsInfoEXT &locations) const;
    bool pass_locations(const VkRenderPassBeginInfo &begin) const;
    bool attachment_locations(const VkRenderingAttachmentLocationInfo &locations) const;
    bool input_indices(const VkRenderingInputAttachmentIndexInfo &indices) const;
    bool rendering(const VkRenderingInfo &rendering) const;
    bool clears(const VkClearAttachment *clears, uint32_t count) const;
    bool render_pass(const VkRenderPassCreateInfo &create) const;
    bool render_pass(const VkRenderPassCreateInfo2 &create) const;
    bool graphics(const VkGraphicsPipelineCreateInfo &create) const;
    bool vertex_buffers(uint32_t first, uint32_t count) const;
    bool feedback_buffers(uint32_t first, uint32_t count) const;
    bool pipeline_layout(uint32_t sets, uint64_t dynamic_uniforms, uint64_t dynamic_storage) const;
    bool descriptor_buffers(uint32_t count) const;
    bool descriptor_placement(uint64_t offset, uint64_t footprint, uint64_t room, VkBufferUsageFlags2 usage) const;

    bool invariants_hold() const;

private:
    bool subpass(const VkSubpassDescription &described, uint32_t attachments) const;
    bool subpass(const VkSubpassDescription2 &described, uint32_t attachments) const;
    bool pass_chain(const VkRenderPassCreateInfo &create) const;
    bool vertex_state(const VkPipelineVertexInputStateCreateInfo &state) const;
    bool viewport_state(const VkPipelineViewportStateCreateInfo &state,
                        const VkPipelineDynamicStateCreateInfo *dynamics) const;
    bool multisample_state(const VkPipelineMultisampleStateCreateInfo &state,
                           const VkPipelineDynamicStateCreateInfo *dynamics) const;
    bool blend_state(const VkPipelineColorBlendStateCreateInfo &state,
                     const VkPipelineDynamicStateCreateInfo *dynamics) const;
    bool rendering_state(const VkGraphicsPipelineCreateInfo &create) const;

    uint32_t           viewports_;
    uint32_t           vertex_bindings_;
    uint32_t           vertex_attributes_;
    uint32_t           color_attachments_;
    uint32_t           sets_;
    uint32_t           dynamic_uniforms_;
    uint32_t           dynamic_storage_;
    uint32_t           feedback_buffers_;
    uint32_t           descriptor_buffers_;
    VkDeviceSize       descriptor_alignment_;
    VkDeviceSize       sampler_range_;
    VkDeviceSize       resource_range_;
    VkExtent2D         location_grid_;
    VkSampleCountFlags location_counts_;
};

}

#endif
