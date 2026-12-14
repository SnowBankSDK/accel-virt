#include "executor/vulkan/vulkan_backend.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/import_table.hpp"

namespace av {

namespace {

// Parents after what is made from them: pools with what they hand out first, views before what they view, memory last.
constexpr vkproto::HandleKind teardown_order[] = {
    vkproto::HandleKind::command_pool,
    vkproto::HandleKind::descriptor_pool,
    vkproto::HandleKind::framebuffer,
    vkproto::HandleKind::pipeline,
    vkproto::HandleKind::pipeline_binary_khr,
    vkproto::HandleKind::shader_ext,
    vkproto::HandleKind::indirect_execution_set_ext,
    vkproto::HandleKind::indirect_commands_layout_ext,
    vkproto::HandleKind::acceleration_structure_khr,
    vkproto::HandleKind::image_view,
    vkproto::HandleKind::buffer_view,
    vkproto::HandleKind::image,
    vkproto::HandleKind::buffer,
    vkproto::HandleKind::render_pass,
    vkproto::HandleKind::pipeline_layout,
    vkproto::HandleKind::descriptor_update_template,
    vkproto::HandleKind::descriptor_set_layout,
    vkproto::HandleKind::sampler,
    vkproto::HandleKind::sampler_ycbcr_conversion,
    vkproto::HandleKind::query_pool,
    vkproto::HandleKind::event,
    vkproto::HandleKind::fence,
    vkproto::HandleKind::semaphore,
    vkproto::HandleKind::shader_module,
    vkproto::HandleKind::pipeline_cache,
    vkproto::HandleKind::deferred_operation_khr,
    vkproto::HandleKind::private_data_slot,
    vkproto::HandleKind::device_memory,
};

}

// A guest process that exits destroys nothing, and the driver is not required to free what a device still owns when
// the device is destroyed: NVIDIA keeps every VkDeviceMemory allocated until the process ends. So a device ends as a
// guest that destroyed each object it made would end it. The device's work has ended by now, so nothing is deferred.
void VulkanBackend::end_children(uint64_t device)
{
    AV_SCOPE("VulkanBackend::end_children");
    for (const vkproto::HandleKind kind : teardown_order) {
        handles_.for_each_child(device, [this, device, kind](uint64_t child) {
            if (!holds_as(child, kind)) return;
            end_child(device, kind, child);
            children_ended(child);
            ended(child);
        });
    }
}

void VulkanBackend::end_child(uint64_t device, vkproto::HandleKind kind, uint64_t child)
{
    AV_SCOPE("VulkanBackend::end_child");
    const VkDevice made_by = reinterpret_cast<VkDevice>(device);
    switch (kind) {
    case vkproto::HandleKind::command_pool:
        on_vkDestroyCommandPool(made_by, reinterpret_cast<VkCommandPool>(child), nullptr);
        return;
    case vkproto::HandleKind::descriptor_pool:
        on_vkDestroyDescriptorPool(made_by, reinterpret_cast<VkDescriptorPool>(child), nullptr);
        return;
    case vkproto::HandleKind::framebuffer:
        on_vkDestroyFramebuffer(made_by, reinterpret_cast<VkFramebuffer>(child), nullptr);
        return;
    case vkproto::HandleKind::pipeline:
        on_vkDestroyPipeline(made_by, reinterpret_cast<VkPipeline>(child), nullptr);
        return;
    case vkproto::HandleKind::pipeline_binary_khr:
        on_vkDestroyPipelineBinaryKHR(made_by, reinterpret_cast<VkPipelineBinaryKHR>(child), nullptr);
        return;
    case vkproto::HandleKind::shader_ext:
        on_vkDestroyShaderEXT(made_by, reinterpret_cast<VkShaderEXT>(child), nullptr);
        return;
    case vkproto::HandleKind::indirect_execution_set_ext:
        on_vkDestroyIndirectExecutionSetEXT(made_by, reinterpret_cast<VkIndirectExecutionSetEXT>(child), nullptr);
        return;
    case vkproto::HandleKind::indirect_commands_layout_ext:
        on_vkDestroyIndirectCommandsLayoutEXT(made_by, reinterpret_cast<VkIndirectCommandsLayoutEXT>(child), nullptr);
        return;
    case vkproto::HandleKind::acceleration_structure_khr:
        on_vkDestroyAccelerationStructureKHR(made_by, reinterpret_cast<VkAccelerationStructureKHR>(child), nullptr);
        return;
    case vkproto::HandleKind::image_view:
        on_vkDestroyImageView(made_by, reinterpret_cast<VkImageView>(child), nullptr);
        return;
    case vkproto::HandleKind::buffer_view:
        on_vkDestroyBufferView(made_by, reinterpret_cast<VkBufferView>(child), nullptr);
        return;
    case vkproto::HandleKind::image:
        on_vkDestroyImage(made_by, reinterpret_cast<VkImage>(child), nullptr);
        return;
    case vkproto::HandleKind::buffer:
        on_vkDestroyBuffer(made_by, reinterpret_cast<VkBuffer>(child), nullptr);
        return;
    case vkproto::HandleKind::render_pass:
        on_vkDestroyRenderPass(made_by, reinterpret_cast<VkRenderPass>(child), nullptr);
        return;
    case vkproto::HandleKind::pipeline_layout:
        on_vkDestroyPipelineLayout(made_by, reinterpret_cast<VkPipelineLayout>(child), nullptr);
        return;
    case vkproto::HandleKind::descriptor_update_template:
        on_vkDestroyDescriptorUpdateTemplate(made_by, reinterpret_cast<VkDescriptorUpdateTemplate>(child), nullptr);
        return;
    case vkproto::HandleKind::descriptor_set_layout:
        on_vkDestroyDescriptorSetLayout(made_by, reinterpret_cast<VkDescriptorSetLayout>(child), nullptr);
        return;
    case vkproto::HandleKind::sampler:
        on_vkDestroySampler(made_by, reinterpret_cast<VkSampler>(child), nullptr);
        return;
    case vkproto::HandleKind::sampler_ycbcr_conversion:
        on_vkDestroySamplerYcbcrConversion(made_by, reinterpret_cast<VkSamplerYcbcrConversion>(child), nullptr);
        return;
    case vkproto::HandleKind::query_pool:
        on_vkDestroyQueryPool(made_by, reinterpret_cast<VkQueryPool>(child), nullptr);
        return;
    case vkproto::HandleKind::event:
        on_vkDestroyEvent(made_by, reinterpret_cast<VkEvent>(child), nullptr);
        return;
    case vkproto::HandleKind::fence:
        on_vkDestroyFence(made_by, reinterpret_cast<VkFence>(child), nullptr);
        return;
    case vkproto::HandleKind::semaphore:
        on_vkDestroySemaphore(made_by, reinterpret_cast<VkSemaphore>(child), nullptr);
        return;
    case vkproto::HandleKind::shader_module:
        on_vkDestroyShaderModule(made_by, reinterpret_cast<VkShaderModule>(child), nullptr);
        return;
    case vkproto::HandleKind::pipeline_cache:
        on_vkDestroyPipelineCache(made_by, reinterpret_cast<VkPipelineCache>(child), nullptr);
        return;
    case vkproto::HandleKind::deferred_operation_khr:
        on_vkDestroyDeferredOperationKHR(made_by, reinterpret_cast<VkDeferredOperationKHR>(child), nullptr);
        return;
    case vkproto::HandleKind::private_data_slot:
        on_vkDestroyPrivateDataSlot(made_by, reinterpret_cast<VkPrivateDataSlot>(child), nullptr);
        return;
    case vkproto::HandleKind::device_memory:
        // An import belongs to the memory it was imported from: its device gives it up as it ends, and the import
        // table names it until the guest drops the blob.
        if (imports_ != nullptr && imports_->named(child) != nullptr) return;
        on_vkFreeMemory(made_by, reinterpret_cast<VkDeviceMemory>(child), nullptr);
        return;
    default:
        return;
    }
}

// The memory of a device that could only be leaked is still allocated: its bytes stay charged, so the ledger keeps
// counting what the driver keeps.
void VulkanBackend::close_books()
{
    AV_SCOPE("VulkanBackend::close_books");
    if (devices_leaked_) vram_.write_off();
    else vram_.close();
}

}
