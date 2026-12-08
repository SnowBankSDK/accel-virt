#include "executor/vulkan/vulkan_backend.hpp"
#include "core/log/driver_log.hpp"
#include "core/log/log_line.hpp"
#include "core/trace/function_scope.hpp"
#include "proto/generated/vulkan/vk_serialize.h"

namespace av {

namespace {

constexpr const char *view_refused = "a view names levels, layers or bytes outside what it views; refused";
constexpr const char *described_refused = "a buffer descriptor names bytes outside its buffer; refused";

uint64_t number(const void *handle)
{
    AV_SCOPE("number");
    return reinterpret_cast<uint64_t>(handle);
}

}

void VulkanBackend::destroy(VulkanDestroyKind kind, uint64_t device, uint64_t parent, uint64_t handle)
{
    AV_SCOPE("VulkanBackend::destroy");
    const VkDevice made_by = reinterpret_cast<VkDevice>(device);
    switch (kind) {
    case VulkanDestroyKind::none: return;
    case VulkanDestroyKind::buffer:
        RealVulkanDispatch::on_vkDestroyBuffer(made_by, reinterpret_cast<VkBuffer>(handle), nullptr);
        return;
    case VulkanDestroyKind::image:
        RealVulkanDispatch::on_vkDestroyImage(made_by, reinterpret_cast<VkImage>(handle), nullptr);
        return;
    case VulkanDestroyKind::image_view:
        RealVulkanDispatch::on_vkDestroyImageView(made_by, reinterpret_cast<VkImageView>(handle), nullptr);
        return;
    case VulkanDestroyKind::buffer_view:
        RealVulkanDispatch::on_vkDestroyBufferView(made_by, reinterpret_cast<VkBufferView>(handle), nullptr);
        return;
    case VulkanDestroyKind::sampler:
        RealVulkanDispatch::on_vkDestroySampler(made_by, reinterpret_cast<VkSampler>(handle), nullptr);
        return;
    case VulkanDestroyKind::pipeline:
        RealVulkanDispatch::on_vkDestroyPipeline(made_by, reinterpret_cast<VkPipeline>(handle), nullptr);
        return;
    case VulkanDestroyKind::pipeline_layout:
        RealVulkanDispatch::on_vkDestroyPipelineLayout(made_by, reinterpret_cast<VkPipelineLayout>(handle), nullptr);
        return;
    case VulkanDestroyKind::render_pass:
        RealVulkanDispatch::on_vkDestroyRenderPass(made_by, reinterpret_cast<VkRenderPass>(handle), nullptr);
        return;
    case VulkanDestroyKind::framebuffer:
        RealVulkanDispatch::on_vkDestroyFramebuffer(made_by, reinterpret_cast<VkFramebuffer>(handle), nullptr);
        return;
    case VulkanDestroyKind::query_pool:
        RealVulkanDispatch::on_vkDestroyQueryPool(made_by, reinterpret_cast<VkQueryPool>(handle), nullptr);
        return;
    case VulkanDestroyKind::event:
        RealVulkanDispatch::on_vkDestroyEvent(made_by, reinterpret_cast<VkEvent>(handle), nullptr);
        return;
    case VulkanDestroyKind::descriptor_set_layout:
        RealVulkanDispatch::on_vkDestroyDescriptorSetLayout(made_by, reinterpret_cast<VkDescriptorSetLayout>(handle),
                                                            nullptr);
        return;
    case VulkanDestroyKind::descriptor_pool:
        RealVulkanDispatch::on_vkDestroyDescriptorPool(made_by, reinterpret_cast<VkDescriptorPool>(handle), nullptr);
        return;
    case VulkanDestroyKind::descriptor_pool_reset:
        static_cast<void>(RealVulkanDispatch::on_vkResetDescriptorPool(made_by, reinterpret_cast<VkDescriptorPool>(handle), 0u));
        return;
    case VulkanDestroyKind::command_pool:
        RealVulkanDispatch::on_vkDestroyCommandPool(made_by, reinterpret_cast<VkCommandPool>(handle), nullptr);
        return;
    case VulkanDestroyKind::memory:
        RealVulkanDispatch::on_vkFreeMemory(made_by, reinterpret_cast<VkDeviceMemory>(handle), nullptr);
        vram_.release(handle);
        return;
    case VulkanDestroyKind::acceleration_structure:
        RealVulkanDispatch::on_vkDestroyAccelerationStructureKHR(made_by, reinterpret_cast<VkAccelerationStructureKHR>(handle),
                                                                nullptr);
        return;
    case VulkanDestroyKind::shader:
        RealVulkanDispatch::on_vkDestroyShaderEXT(made_by, reinterpret_cast<VkShaderEXT>(handle), nullptr);
        return;
    case VulkanDestroyKind::indirect_commands_layout:
        RealVulkanDispatch::on_vkDestroyIndirectCommandsLayoutEXT(
            made_by, reinterpret_cast<VkIndirectCommandsLayoutEXT>(handle), nullptr);
        return;
    case VulkanDestroyKind::indirect_execution_set:
        RealVulkanDispatch::on_vkDestroyIndirectExecutionSetEXT(
            made_by, reinterpret_cast<VkIndirectExecutionSetEXT>(handle), nullptr);
        return;
    case VulkanDestroyKind::fence:
        RealVulkanDispatch::on_vkDestroyFence(made_by, reinterpret_cast<VkFence>(handle), nullptr);
        return;
    case VulkanDestroyKind::semaphore:
        timeline_waits_.forget(handle);
        RealVulkanDispatch::on_vkDestroySemaphore(made_by, reinterpret_cast<VkSemaphore>(handle), nullptr);
        return;
    case VulkanDestroyKind::imported_memory: {
        GuestDevice *const owner = device_of(device);
        if (owner != nullptr) owner->memory().release(handle);
        return;
    }
    case VulkanDestroyKind::imported_semaphore: {
        GuestDevice *const owner = device_of(device);
        if (owner != nullptr) owner->memory().destroy_semaphore(handle);
        return;
    }
    case VulkanDestroyKind::descriptor_set: {
        const VkDescriptorSet set = reinterpret_cast<VkDescriptorSet>(handle);
        static_cast<void>(RealVulkanDispatch::on_vkFreeDescriptorSets(
            made_by, reinterpret_cast<VkDescriptorPool>(parent), 1u, &set));
        return;
    }
    case VulkanDestroyKind::command_buffer: {
        const VkCommandBuffer buffer = reinterpret_cast<VkCommandBuffer>(handle);
        RealVulkanDispatch::on_vkFreeCommandBuffers(made_by, reinterpret_cast<VkCommandPool>(parent), 1u, &buffer);
        return;
    }
    }
}

void VulkanBackend::release_children(uint64_t parent, uint64_t device)
{
    AV_SCOPE("VulkanBackend::release_children");
    handles_.for_each_child(parent, [this, device](uint64_t child) { static_cast<void>(guard_.release(child, device)); });
}

bool VulkanBackend::children_marks(uint64_t parent, uint64_t device, uint64_t *marks, uint32_t &count)
{
    AV_SCOPE("VulkanBackend::children_marks");
    count = 0u;
    bool   fits = true;
    const uint64_t reached = guard_.reached(device);
    handles_.for_each_child(parent, [&](uint64_t child) {
        const uint64_t mark = guard_.mark_of(child, device);
        if (mark <= reached) return;
        for (uint32_t index = 0u; index < count; index++)
            if (marks[index] == mark) return;
        if (count == max_child_marks) fits = false;
        else marks[count++] = mark;
    });
    return fits;
}

uint64_t VulkanBackend::device_of_buffer(uint64_t handle) const
{
    AV_SCOPE("VulkanBackend::device_of_buffer");
    if (buffer_device_.buffer_ == handle) return buffer_device_.device_;
    const uint64_t device = owning_device(handle);
    buffer_device_ = BufferDevice{handle, device};
    return device;
}

uint64_t VulkanBackend::owning(uint64_t handle, VulkanObjectKind kind) const
{
    AV_SCOPE("VulkanBackend::owning");
    for (uint64_t at = handle; at != 0u; at = handles_.parent_of(at))
        if (handles_.find(at, kind) != nullptr) return at;
    return 0u;
}

uint64_t VulkanBackend::owning_device(uint64_t handle) const
{
    AV_SCOPE("VulkanBackend::owning_device");
    return owning(handle, VulkanObjectKind::device);
}

void VulkanBackend::on_vkDestroyBuffer(VkDevice device, VkBuffer buffer, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyBuffer");
    guard_.destroy(VulkanDestroyKind::buffer, number(device), 0u, number(buffer));
}

void VulkanBackend::on_vkDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyImage");
    const uint64_t dedicated = dedicated_.take_dedicated(number(image));
    guard_.destroy(VulkanDestroyKind::image, number(device), 0u, number(image));
    if (dedicated != 0u) guard_.destroy(VulkanDestroyKind::imported_memory, number(device), 0u, dedicated);
}

void VulkanBackend::on_vkDestroyImageView(VkDevice device, VkImageView imageView, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyImageView");
    guard_.destroy(VulkanDestroyKind::image_view, number(device), 0u, number(imageView));
}

void VulkanBackend::on_vkDestroyBufferView(VkDevice device, VkBufferView bufferView, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyBufferView");
    guard_.destroy(VulkanDestroyKind::buffer_view, number(device), 0u, number(bufferView));
}

void VulkanBackend::on_vkDestroySampler(VkDevice device, VkSampler sampler, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroySampler");
    guard_.destroy(VulkanDestroyKind::sampler, number(device), 0u, number(sampler));
}

void VulkanBackend::on_vkDestroyPipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyPipeline");
    guard_.destroy(VulkanDestroyKind::pipeline, number(device), 0u, number(pipeline));
}

void VulkanBackend::on_vkDestroyPipelineLayout(VkDevice device, VkPipelineLayout pipelineLayout,
                                               const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyPipelineLayout");
    guard_.destroy(VulkanDestroyKind::pipeline_layout, number(device), 0u, number(pipelineLayout));
}

void VulkanBackend::on_vkDestroyRenderPass(VkDevice device, VkRenderPass renderPass, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyRenderPass");
    guard_.destroy(VulkanDestroyKind::render_pass, number(device), 0u, number(renderPass));
}

void VulkanBackend::on_vkDestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyFramebuffer");
    guard_.destroy(VulkanDestroyKind::framebuffer, number(device), 0u, number(framebuffer));
}

void VulkanBackend::on_vkDestroyQueryPool(VkDevice device, VkQueryPool queryPool, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyQueryPool");
    guard_.destroy(VulkanDestroyKind::query_pool, number(device), 0u, number(queryPool));
}

VkResult VulkanBackend::on_vkCreateAccelerationStructureKHR(VkDevice device,
                                                            const VkAccelerationStructureCreateInfoKHR *pCreateInfo,
                                                            const VkAllocationCallbacks *,
                                                            VkAccelerationStructureKHR *pAccelerationStructure)
{
    AV_SCOPE("VulkanBackend::on_vkCreateAccelerationStructureKHR");
    if ((pCreateInfo->createFlags & VK_ACCELERATION_STRUCTURE_CREATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT_KHR) != 0u ||
        pCreateInfo->deviceAddress != 0u) {
        lines_.write("an acceleration structure asked to be placed at a captured address; refused");
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    uint64_t held = 0u;
    uint64_t end = 0u;
    if (!addresses_.buffer_bytes(number(device), number(pCreateInfo->buffer), held) ||
        __builtin_add_overflow(pCreateInfo->offset, pCreateInfo->size, &end) || end > held) {
        lines_.write("an acceleration structure does not fit inside the buffer it names; refused");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const VkResult made =
        RealVulkanDispatch::on_vkCreateAccelerationStructureKHR(device, pCreateInfo, nullptr, pAccelerationStructure);
    if (made != VK_SUCCESS) return made;
    if (addresses_.note_structure(number(device), number(*pAccelerationStructure), pCreateInfo->size) &&
        guard_.depends(number(*pAccelerationStructure), number(pCreateInfo->buffer), number(device)))
        return made;
    RealVulkanDispatch::on_vkDestroyAccelerationStructureKHR(device, *pAccelerationStructure, nullptr);
    *pAccelerationStructure = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

void VulkanBackend::on_vkDestroyAccelerationStructureKHR(VkDevice device, VkAccelerationStructureKHR accelerationStructure,
                                                         const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyAccelerationStructureKHR");
    guard_.destroy(VulkanDestroyKind::acceleration_structure, number(device), 0u, number(accelerationStructure));
}

void VulkanBackend::on_vkDestroyEvent(VkDevice device, VkEvent event, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyEvent");
    parked_.drop_event(number(event));
    host_waits_.forget_event(number(event));
    guard_.destroy(VulkanDestroyKind::event, number(device), 0u, number(event));
}

void VulkanBackend::on_vkDestroyDescriptorSetLayout(VkDevice device, VkDescriptorSetLayout descriptorSetLayout,
                                                    const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyDescriptorSetLayout");
    guard_.destroy(VulkanDestroyKind::descriptor_set_layout, number(device), 0u, number(descriptorSetLayout));
}

void VulkanBackend::on_vkDestroyDescriptorPool(VkDevice device, VkDescriptorPool descriptorPool,
                                               const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyDescriptorPool");
    release_children(number(descriptorPool), number(device));
    guard_.orphan_children(number(descriptorPool), number(device));
    guard_.destroy(VulkanDestroyKind::descriptor_pool, number(device), 0u, number(descriptorPool));
}

void VulkanBackend::on_vkDestroyCommandPool(VkDevice device, VkCommandPool commandPool, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyCommandPool");
    forget_recordings_under(number(commandPool));
    release_children(number(commandPool), number(device));
    guard_.orphan_children(number(commandPool), number(device));
    families_.forget(number(commandPool));
    guard_.destroy(VulkanDestroyKind::command_pool, number(device), 0u, number(commandPool));
}

// The registry holds each command buffer as the level it was allocated at: a submit, an execute and a begin judge it by
// that, since the driver builds a secondary only to be chained into a primary.
VkResult VulkanBackend::on_vkAllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo *pAllocateInfo,
                                                    VkCommandBuffer *pCommandBuffers)
{
    AV_SCOPE("VulkanBackend::on_vkAllocateCommandBuffers");
    const VkResult made = RealVulkanDispatch::on_vkAllocateCommandBuffers(device, pAllocateInfo, pCommandBuffers);
    if (made != VK_SUCCESS) return made;
    const VulkanObjectKind level = vkproto::as_number(pAllocateInfo->level) == VK_COMMAND_BUFFER_LEVEL_SECONDARY
                                       ? VulkanObjectKind::secondary_command_buffer
                                       : VulkanObjectKind::command_buffer;
    made_through(number(pAllocateInfo->commandPool));
    for (uint32_t at = 0u; at < pAllocateInfo->commandBufferCount; at++)
        keep(number(pCommandBuffers[at]), level, families_.flags_of(parent_));
    return made;
}

void VulkanBackend::on_vkFreeCommandBuffers(VkDevice device, VkCommandPool commandPool, uint32_t commandBufferCount,
                                            const VkCommandBuffer *pCommandBuffers)
{
    AV_SCOPE("VulkanBackend::on_vkFreeCommandBuffers");
    for (uint32_t index = 0u; index < commandBufferCount; index++) {
        const uint64_t buffer = number(pCommandBuffers[index]);
        if (!take_pooled(number(commandPool), buffer)) continue;
        forget_recording(buffer);
        static_cast<void>(guard_.release(buffer, number(device)));
        guard_.destroy(VulkanDestroyKind::command_buffer, number(device), number(commandPool), buffer);
    }
}

VkResult VulkanBackend::on_vkFreeDescriptorSets(VkDevice device, VkDescriptorPool descriptorPool,
                                                uint32_t descriptorSetCount, const VkDescriptorSet *pDescriptorSets)
{
    AV_SCOPE("VulkanBackend::on_vkFreeDescriptorSets");
    for (uint32_t index = 0u; index < descriptorSetCount; index++) {
        const uint64_t set = number(pDescriptorSets[index]);
        if (!take_pooled(number(descriptorPool), set)) continue;
        static_cast<void>(guard_.release(set, number(device)));
        guard_.destroy(VulkanDestroyKind::descriptor_set, number(device), number(descriptorPool), set);
    }
    return VK_SUCCESS;
}

// The driver frees whatever child it is handed through whatever pool it is named with, so a child reaches it only
// while the registry holds it as a child of that pool, and it leaves the registry here rather than after the whole
// call: a repeat in the same list, or a child of another pool, is then never freed a second time.
bool VulkanBackend::take_pooled(uint64_t pool, uint64_t child)
{
    AV_SCOPE("VulkanBackend::take_pooled");
    if (child == 0u) return false;
    if (handles_.parent_of(child) != pool) {
        LogLine(lines_)
            .text("a free names ")
            .hex(child, 16u)
            .text(", which pool ")
            .hex(pool, 16u)
            .text(" does not hold or which the same free already named; it is not freed")
            .write();
        return false;
    }
    handles_.forget(child);
    buffer_device_ = BufferDevice{};
    return true;
}

bool VulkanBackend::variable_count(const VkDescriptorSetAllocateInfo &allocate, uint32_t index,
                                   uint32_t &variable) const
{
    AV_SCOPE("VulkanBackend::variable_count");
    variable = 0u;
    const VulkanSetLayout *const layout = layouts_.layout(number(allocate.pSetLayouts[index]));
    if (layout == nullptr || layout->pushed()) return false;
    const auto *link = static_cast<const VkBaseInStructure *>(allocate.pNext);
    for (; link != nullptr; link = link->pNext) {
        if (link->sType != VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO) continue;
        const auto *const counts = reinterpret_cast<const VkDescriptorSetVariableDescriptorCountAllocateInfo *>(link);
        if (counts->descriptorSetCount == 0u) return true;
        if (counts->descriptorSetCount != allocate.descriptorSetCount || counts->pDescriptorCounts == nullptr)
            return false;
        variable = layout->varies() ? counts->pDescriptorCounts[index] : 0u;
        return variable <= layout->most_variable();
    }
    return true;
}

VkResult VulkanBackend::on_vkAllocateDescriptorSets(VkDevice device, const VkDescriptorSetAllocateInfo *pAllocateInfo,
                                                    VkDescriptorSet *pDescriptorSets)
{
    AV_SCOPE("VulkanBackend::on_vkAllocateDescriptorSets");
    if (guard_.reset_pending(number(pAllocateInfo->descriptorPool), number(device))) return VK_ERROR_OUT_OF_POOL_MEMORY;
    uint32_t variable = 0u;
    for (uint32_t index = 0u; index < pAllocateInfo->descriptorSetCount; index++) {
        if (variable_count(*pAllocateInfo, index, variable)) continue;
        lines_.note("descriptor sets refused, a layout is unknown, pushed or given too many variable descriptors, set",
                    index);
        return VK_ERROR_OUT_OF_POOL_MEMORY;
    }
    if (layouts_.make_room(pAllocateInfo->descriptorSetCount) != Status::ok) return VK_ERROR_OUT_OF_HOST_MEMORY;
    const VkResult made = RealVulkanDispatch::on_vkAllocateDescriptorSets(device, pAllocateInfo, pDescriptorSets);
    for (uint32_t index = 0u; made == VK_SUCCESS && index < pAllocateInfo->descriptorSetCount; index++) {
        static_cast<void>(variable_count(*pAllocateInfo, index, variable));
        if (layouts_.take_set(number(pDescriptorSets[index]),
                              *layouts_.layout(number(pAllocateInfo->pSetLayouts[index])), variable) != Status::ok)
            lines_.note("a descriptor set's layout was not kept; its updates will be refused, set",
                        number(pDescriptorSets[index]));
        else if (dynamic_ranges_.take(number(pDescriptorSets[index]), number(device)) != Status::ok)
            lines_.note("a descriptor set's dynamic buffers were not kept; binding it will be refused, set",
                        number(pDescriptorSets[index]));
    }
    return made;
}

VkResult VulkanBackend::on_vkResetDescriptorPool(VkDevice device, VkDescriptorPool descriptorPool,
                                                 VkDescriptorPoolResetFlags flags)
{
    AV_SCOPE("VulkanBackend::on_vkResetDescriptorPool");
    const uint64_t pool = number(descriptorPool);
    const uint64_t owner = number(device);
    guard_.reap();
    if (guard_.reset_pending(pool, owner)) return VK_SUCCESS;
    uint64_t marks[max_child_marks];
    uint32_t count = 0u;
    const bool counted = children_marks(pool, owner, marks, count);
    if (!(counted ? guard_.quiesce_marks(marks, count, owner) : guard_.quiesce(owner))) {
        uint64_t newest = counted ? 0u : guard_.marked();
        for (uint32_t index = 0u; index < count && counted; index++)
            if (marks[index] > newest) newest = marks[index];
        guard_.defer_pool_reset(pool, owner, newest);
        release_children(pool, owner);
        guard_.orphan_children(pool, owner);
        return VK_SUCCESS;
    }
    release_children(pool, owner);
    const VkResult reset = RealVulkanDispatch::on_vkResetDescriptorPool(device, descriptorPool, flags);
    if (reset == VK_SUCCESS) guard_.orphan_children(pool, owner);
    return reset;
}

VkResult VulkanBackend::on_vkResetCommandPool(VkDevice device, VkCommandPool commandPool,
                                              VkCommandPoolResetFlags flags)
{
    AV_SCOPE("VulkanBackend::on_vkResetCommandPool");
    const uint64_t owner = number(device);
    uint64_t       marks[max_child_marks];
    uint32_t       count = 0u;
    const bool     counted = children_marks(number(commandPool), owner, marks, count);
    if (!(counted ? guard_.quiesce_marks(marks, count, owner) : guard_.quiesce(owner))) {
        refuse_reuse();
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    forget_recordings_under(number(commandPool));
    release_children(number(commandPool), owner);
    return RealVulkanDispatch::on_vkResetCommandPool(device, commandPool, flags);
}

VkResult VulkanBackend::on_vkBeginCommandBuffer(VkCommandBuffer commandBuffer, const VkCommandBufferBeginInfo *pBeginInfo)
{
    AV_SCOPE("VulkanBackend::on_vkBeginCommandBuffer");
    // The driver reads a secondary's inheritance unconditionally (VUID-vkBeginCommandBuffer-commandBuffer-00051).
    if (handles_.find(number(commandBuffer), VulkanObjectKind::secondary_command_buffer) != nullptr &&
        pBeginInfo->pInheritanceInfo == nullptr) {
        lines_.write("a secondary command buffer was begun with nothing to inherit; the device is lost");
        lost_ = true;
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (!reusable(commandBuffer)) {
        refuse_reuse();
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    // Begin is sent without waiting for its result, so a secondary that continues a subpass its render pass does
    // not have can only lose the device.
    bound_.forget(number(commandBuffer));
    if (passes_.inherit(number(commandBuffer), *pBeginInfo) != Status::ok) {
        lines_.write("a command buffer continues a subpass its render pass does not have; the device is lost");
        lost_ = true;
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    return RealVulkanDispatch::on_vkBeginCommandBuffer(commandBuffer, pBeginInfo);
}

VkResult VulkanBackend::on_vkResetCommandBuffer(VkCommandBuffer commandBuffer, VkCommandBufferResetFlags flags)
{
    AV_SCOPE("VulkanBackend::on_vkResetCommandBuffer");
    if (!reusable(commandBuffer)) {
        refuse_reuse();
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    return RealVulkanDispatch::on_vkResetCommandBuffer(commandBuffer, flags);
}

void VulkanBackend::refuse_reuse()
{
    AV_SCOPE("VulkanBackend::refuse_reuse");
    // Begin and both resets are sent without waiting for their result, so the guest never sees this refusal and
    // goes on recording into a command buffer the GPU may still be reading; losing the device stops that.
    lines_.write("a command buffer or pool the GPU had not finished with was begun or reset again; the device is lost");
    lost_ = true;
}

bool VulkanBackend::reusable(VkCommandBuffer commandBuffer)
{
    AV_SCOPE("VulkanBackend::reusable");
    const uint64_t buffer = number(commandBuffer);
    const uint64_t device = owning_device(buffer);
    if (!guard_.await_reset(buffer, device) || !guard_.release(buffer, device)) return false;
    forget_recording(buffer);
    return true;
}

bool VulkanBackend::bind_fits(const char *what, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize bytes)
{
    AV_SCOPE("VulkanBackend::bind_fits");
    if (bindable_.fits(number(memory), offset, bytes)) return true;
    LogLine(lines_)
        .text(what)
        .text(" of ")
        .number(bytes)
        .text(" bytes at offset ")
        .number(offset)
        .text(" does not fit its memory; the bind is refused")
        .write();
    return false;
}

bool VulkanBackend::buffer_fits(VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize offset)
{
    AV_SCOPE("VulkanBackend::buffer_fits");
    VkMemoryRequirements needs = {};
    RealVulkanDispatch::on_vkGetBufferMemoryRequirements(device, buffer, &needs);
    return bind_fits("a buffer", memory, offset, needs.size);
}

bool VulkanBackend::image_fits(VkDevice device, const VkBindImageMemoryInfo &bind)
{
    AV_SCOPE("VulkanBackend::image_fits");
    if (bind.memory == VK_NULL_HANDLE) return true;
    VkImagePlaneMemoryRequirementsInfo plane = {VK_STRUCTURE_TYPE_IMAGE_PLANE_MEMORY_REQUIREMENTS_INFO, nullptr,
                                                VK_IMAGE_ASPECT_COLOR_BIT};
    bool planar = false;
    for (const auto *node = static_cast<const VkBaseInStructure *>(bind.pNext); node != nullptr; node = node->pNext) {
        if (node->sType != VK_STRUCTURE_TYPE_BIND_IMAGE_PLANE_MEMORY_INFO) continue;
        plane.planeAspect = reinterpret_cast<const VkBindImagePlaneMemoryInfo *>(node)->planeAspect;
        planar = true;
    }
    VkMemoryRequirements2 needs = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, nullptr, {}};
    if (planar) {
        const VkImageMemoryRequirementsInfo2 asked = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, &plane,
                                                      bind.image};
        RealVulkanDispatch::on_vkGetImageMemoryRequirements2(device, &asked, &needs);
    } else {
        RealVulkanDispatch::on_vkGetImageMemoryRequirements(device, bind.image, &needs.memoryRequirements);
    }
    return bind_fits("an image", bind.memory, bind.memoryOffset, needs.memoryRequirements.size);
}

bool VulkanBackend::dedicates(const VkBindImageMemoryInfo &bind) const
{
    AV_SCOPE("VulkanBackend::dedicates");
    return bind.pNext == nullptr && bind.memoryOffset == 0u && dedicated_.payload(number(bind.memory)) >= 0;
}

bool VulkanBackend::dedicate_bind(VkDevice device, const VkBindImageMemoryInfo &bind, uint64_t &used)
{
    AV_SCOPE("VulkanBackend::dedicate_bind");
    GuestDevice *const owner = device_of(number(device));
    if (!dedicates(bind) || owner == nullptr) return false;
    const int      fd = dedicated_.payload(number(bind.memory));
    VkMemoryRequirements needs = {};
    RealVulkanDispatch::on_vkGetImageMemoryRequirements(device, bind.image, &needs);
    const uint32_t types = needs.memoryTypeBits & owner->memory().dmabuf_types(fd);
    uint64_t       made = 0u;
    if (types == 0u || !owner->memory().import_dedicated(fd, dedicated_.payload_bytes(number(bind.memory)),
                                                         owner->memory().import_type(owner->memory().admitted(fd, types)),
                                                         number(bind.image), made))
        return false;
    if (dedicated_.dedicate(number(bind.image), made) != Status::ok) {
        owner->memory().release(made);
        return false;
    }
    if (RealVulkanDispatch::on_vkBindImageMemory(device, bind.image, reinterpret_cast<VkDeviceMemory>(made), 0u) ==
        VK_SUCCESS) {
        used = made;
        return true;
    }
    static_cast<void>(dedicated_.take_dedicated(number(bind.image)));
    owner->memory().release(made);
    return false;
}

VkResult VulkanBackend::on_vkBindBufferMemory(VkDevice device, VkBuffer buffer, VkDeviceMemory memory,
                                              VkDeviceSize memoryOffset)
{
    AV_SCOPE("VulkanBackend::on_vkBindBufferMemory");
    if (!buffer_fits(device, buffer, memory, memoryOffset)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    const VkResult bound = RealVulkanDispatch::on_vkBindBufferMemory(device, buffer, memory, memoryOffset);
    if (bound != VK_SUCCESS || guard_.depends(number(buffer), number(memory), number(device))) return bound;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

VkResult VulkanBackend::on_vkBindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory,
                                             VkDeviceSize memoryOffset)
{
    AV_SCOPE("VulkanBackend::on_vkBindImageMemory");
    const VkBindImageMemoryInfo bind = {VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO, nullptr, image, memory, memoryOffset};
    if (!image_fits(device, bind)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    uint64_t       used = number(memory);
    const VkResult bound = dedicate_bind(device, bind, used)
                               ? VK_SUCCESS
                               : RealVulkanDispatch::on_vkBindImageMemory(device, image, memory, memoryOffset);
    if (bound != VK_SUCCESS || guard_.depends(number(image), used, number(device))) return bound;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

VkResult VulkanBackend::on_vkBindBufferMemory2(VkDevice device, uint32_t bindInfoCount,
                                               const VkBindBufferMemoryInfo *pBindInfos)
{
    AV_SCOPE("VulkanBackend::on_vkBindBufferMemory2");
    for (uint32_t index = 0u; index < bindInfoCount; index++)
        if (!buffer_fits(device, pBindInfos[index].buffer, pBindInfos[index].memory, pBindInfos[index].memoryOffset))
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    const VkResult bound = RealVulkanDispatch::on_vkBindBufferMemory2(device, bindInfoCount, pBindInfos);
    if (bound != VK_SUCCESS) return bound;
    for (uint32_t index = 0u; index < bindInfoCount; index++)
        if (!guard_.depends(number(pBindInfos[index].buffer), number(pBindInfos[index].memory), number(device)))
            return VK_ERROR_OUT_OF_HOST_MEMORY;
    return bound;
}

VkResult VulkanBackend::on_vkBindBufferMemory2KHR(VkDevice device, uint32_t bindInfoCount,
                                                  const VkBindBufferMemoryInfo *pBindInfos)
{
    AV_SCOPE("VulkanBackend::on_vkBindBufferMemory2KHR");
    return on_vkBindBufferMemory2(device, bindInfoCount, pBindInfos);
}

VkResult VulkanBackend::on_vkBindImageMemory2(VkDevice device, uint32_t bindInfoCount,
                                              const VkBindImageMemoryInfo *pBindInfos)
{
    AV_SCOPE("VulkanBackend::on_vkBindImageMemory2");
    bool dedicated = false;
    for (uint32_t index = 0u; index < bindInfoCount; index++) {
        if (!image_fits(device, pBindInfos[index])) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        dedicated = dedicated || dedicates(pBindInfos[index]);
    }
    if (dedicated) {
        for (uint32_t index = 0u; index < bindInfoCount; index++) {
            uint64_t       used = number(pBindInfos[index].memory);
            const VkResult one = dedicate_bind(device, pBindInfos[index], used)
                                     ? VK_SUCCESS
                                     : RealVulkanDispatch::on_vkBindImageMemory2(device, 1u, &pBindInfos[index]);
            if (one != VK_SUCCESS) return one;
            if (!guard_.depends(number(pBindInfos[index].image), used, number(device))) return VK_ERROR_OUT_OF_HOST_MEMORY;
        }
        return VK_SUCCESS;
    }
    const VkResult bound = RealVulkanDispatch::on_vkBindImageMemory2(device, bindInfoCount, pBindInfos);
    if (bound != VK_SUCCESS) return bound;
    for (uint32_t index = 0u; index < bindInfoCount; index++)
        if (!guard_.depends(number(pBindInfos[index].image), number(pBindInfos[index].memory), number(device)))
            return VK_ERROR_OUT_OF_HOST_MEMORY;
    return bound;
}

VkResult VulkanBackend::on_vkBindImageMemory2KHR(VkDevice device, uint32_t bindInfoCount,
                                                 const VkBindImageMemoryInfo *pBindInfos)
{
    AV_SCOPE("VulkanBackend::on_vkBindImageMemory2KHR");
    return on_vkBindImageMemory2(device, bindInfoCount, pBindInfos);
}

VkResult VulkanBackend::on_vkCreateImageView(VkDevice device, const VkImageViewCreateInfo *pCreateInfo,
                                             const VkAllocationCallbacks *, VkImageView *pView)
{
    AV_SCOPE("VulkanBackend::on_vkCreateImageView");
    if (!ranges_.view(*pCreateInfo)) {
        lines_.write(view_refused);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const VkResult made = RealVulkanDispatch::on_vkCreateImageView(device, pCreateInfo, nullptr, pView);
    if (made != VK_SUCCESS || guard_.depends(number(*pView), number(pCreateInfo->image), number(device))) return made;
    RealVulkanDispatch::on_vkDestroyImageView(device, *pView, nullptr);
    *pView = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

VkResult VulkanBackend::on_vkCreateBufferView(VkDevice device, const VkBufferViewCreateInfo *pCreateInfo,
                                              const VkAllocationCallbacks *, VkBufferView *pView)
{
    AV_SCOPE("VulkanBackend::on_vkCreateBufferView");
    if (!ranges_.view(*pCreateInfo)) {
        lines_.write(view_refused);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const VkResult made = RealVulkanDispatch::on_vkCreateBufferView(device, pCreateInfo, nullptr, pView);
    if (made != VK_SUCCESS || guard_.depends(number(*pView), number(pCreateInfo->buffer), number(device))) return made;
    RealVulkanDispatch::on_vkDestroyBufferView(device, *pView, nullptr);
    *pView = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

VkResult VulkanBackend::on_vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo *pCreateInfo,
                                               const VkAllocationCallbacks *, VkFramebuffer *pFramebuffer)
{
    AV_SCOPE("VulkanBackend::on_vkCreateFramebuffer");
    if (!passes_.frames(*pCreateInfo)) {
        lines_.write("a framebuffer holds another number of attachments than its render pass, or leaves one without a "
                     "view; refused");
        *pFramebuffer = VK_NULL_HANDLE;
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const VkResult made = RealVulkanDispatch::on_vkCreateFramebuffer(device, pCreateInfo, nullptr, pFramebuffer);
    if (made != VK_SUCCESS) return made;
    const uint64_t framebuffer = number(*pFramebuffer);
    const uint32_t viewed = (pCreateInfo->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) != 0u ? 0u : pCreateInfo->attachmentCount;
    bool           held = passes_.take(framebuffer, number(device), *pCreateInfo) == Status::ok;
    for (uint32_t index = 0u; index < viewed && held; index++)
        held = guard_.depends(framebuffer, number(pCreateInfo->pAttachments[index]), number(device));
    if (held) return made;
    passes_.forget(framebuffer);
    RealVulkanDispatch::on_vkDestroyFramebuffer(device, *pFramebuffer, nullptr);
    *pFramebuffer = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

bool VulkanBackend::writes_admitted(const VkWriteDescriptorSet *writes, uint32_t count, const VulkanSetLayout *pushed)
{
    AV_SCOPE("VulkanBackend::writes_admitted");
    for (uint32_t index = 0u; index < count; index++) {
        uint32_t                     variable = pushed != nullptr ? pushed->most_variable() : 0u;
        const VulkanSetLayout *const layout =
            pushed != nullptr ? pushed : layouts_.of_set(number(writes[index].dstSet), variable);
        if (layout != nullptr && layout->admits(writes[index], variable)) {
            if (ranges_.writes(writes[index])) continue;
            lines_.write(described_refused);
            return false;
        }
        LogLine(lines_)
            .text("a descriptor write to binding ")
            .number(writes[index].dstBinding)
            .text(" element ")
            .number(writes[index].dstArrayElement)
            .text(" count ")
            .number(writes[index].descriptorCount)
            .text(" does not fit its set's layout; refused")
            .write();
        return false;
    }
    return true;
}

bool VulkanBackend::copies_admitted(const VkCopyDescriptorSet *copies, uint32_t count)
{
    AV_SCOPE("VulkanBackend::copies_admitted");
    for (uint32_t index = 0u; index < count; index++) {
        const VkCopyDescriptorSet   &copy = copies[index];
        uint32_t                     from_variable = 0u;
        uint32_t                     to_variable = 0u;
        const VulkanSetLayout *const from = layouts_.of_set(number(copy.srcSet), from_variable);
        const VulkanSetLayout *const to = layouts_.of_set(number(copy.dstSet), to_variable);
        if (from != nullptr && to != nullptr && to->admits(copy, to_variable, *from, from_variable)) continue;
        LogLine(lines_)
            .text("a descriptor copy of ")
            .number(copy.descriptorCount)
            .text(" from binding ")
            .number(copy.srcBinding)
            .text(" to binding ")
            .number(copy.dstBinding)
            .text(" does not fit its sets' layouts; refused")
            .write();
        return false;
    }
    return true;
}

void VulkanBackend::on_vkUpdateDescriptorSets(VkDevice device, uint32_t descriptorWriteCount,
                                              const VkWriteDescriptorSet *pDescriptorWrites,
                                              uint32_t descriptorCopyCount, const VkCopyDescriptorSet *pDescriptorCopies)
{
    AV_SCOPE("VulkanBackend::on_vkUpdateDescriptorSets");
    if (!writes_admitted(pDescriptorWrites, descriptorWriteCount, nullptr) ||
        !copies_admitted(pDescriptorCopies, descriptorCopyCount))
        return;
    const bool held = guard_.written(pDescriptorWrites, descriptorWriteCount, number(device), layouts_) &&
                      guard_.copied(pDescriptorCopies, descriptorCopyCount, number(device), layouts_);
    if (!held && !guard_.quiesce(number(device))) return;
    dynamic_ranges_.written(pDescriptorWrites, descriptorWriteCount);
    dynamic_ranges_.copied(pDescriptorCopies, descriptorCopyCount);
    RealVulkanDispatch::on_vkUpdateDescriptorSets(device, descriptorWriteCount, pDescriptorWrites,
                                                  descriptorCopyCount, pDescriptorCopies);
}

const VulkanSetLayout *VulkanBackend::push_layout(VkPipelineLayout layout, uint32_t set, const void *next) const
{
    AV_SCOPE("VulkanBackend::push_layout");
    const VulkanSetLayout *found = layouts_.of_pipeline(number(layout), set);
    for (const auto *link = static_cast<const VkBaseInStructure *>(next); layout == VK_NULL_HANDLE && link != nullptr;
         link = link->pNext) {
        if (link->sType != VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO) continue;
        const auto *const chained = reinterpret_cast<const VkPipelineLayoutCreateInfo *>(link);
        if (set < chained->setLayoutCount && chained->pSetLayouts != nullptr)
            found = layouts_.layout(number(chained->pSetLayouts[set]));
    }
    return found != nullptr && found->pushed() ? found : nullptr;
}

void VulkanBackend::on_vkCmdPushDescriptorSetKHR(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint,
                                                 VkPipelineLayout layout, uint32_t set, uint32_t descriptorWriteCount,
                                                 const VkWriteDescriptorSet *pDescriptorWrites)
{
    AV_SCOPE("VulkanBackend::on_vkCmdPushDescriptorSetKHR");
    const VulkanSetLayout *const pushed = push_layout(layout, set, nullptr);
    if (pushed == nullptr) {
        lines_.note("a push of descriptors refused, its set is not a push descriptor set of its layout, set", set);
        return;
    }
    if (!writes_admitted(pDescriptorWrites, descriptorWriteCount, pushed)) return;
    RealVulkanDispatch::on_vkCmdPushDescriptorSetKHR(commandBuffer, pipelineBindPoint, layout, set,
                                                     descriptorWriteCount, pDescriptorWrites);
}

void VulkanBackend::on_vkCmdPushDescriptorSet2KHR(VkCommandBuffer commandBuffer,
                                                  const VkPushDescriptorSetInfo *pPushDescriptorSetInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdPushDescriptorSet2KHR");
    const VkPushDescriptorSetInfo &info = *pPushDescriptorSetInfo;
    const VulkanSetLayout *const   pushed = push_layout(info.layout, info.set, info.pNext);
    if (pushed == nullptr) {
        lines_.note("a push of descriptors refused, its set is not a push descriptor set of its layout, set", info.set);
        return;
    }
    if (!writes_admitted(info.pDescriptorWrites, info.descriptorWriteCount, pushed)) return;
    RealVulkanDispatch::on_vkCmdPushDescriptorSet2KHR(commandBuffer, pPushDescriptorSetInfo);
}

void VulkanBackend::on_vkGetDescriptorSetLayoutBindingOffsetEXT(VkDevice device, VkDescriptorSetLayout layout,
                                                                uint32_t binding, VkDeviceSize *pOffset)
{
    AV_SCOPE("VulkanBackend::on_vkGetDescriptorSetLayoutBindingOffsetEXT");
    const VulkanSetLayout *const named = layouts_.layout(number(layout));
    if (named == nullptr || !named->holds(binding)) {
        *pOffset = 0u;
        lines_.note("a binding offset refused, the layout does not hold the binding, binding", binding);
        return;
    }
    RealVulkanDispatch::on_vkGetDescriptorSetLayoutBindingOffsetEXT(device, layout, binding, pOffset);
}

bool VulkanBackend::resolved(const VulkanTemplates::Reference &reference, uint64_t &handle) const
{
    AV_SCOPE("VulkanBackend::resolved");
    handle = 0u;
    return !reference.named_ || handle_for(reference.kind_, reference.handle_, handle);
}

const VulkanSetLayout *VulkanBackend::template_target(uint64_t made, uint64_t set, const VulkanSetLayout *pushed,
                                                      uint32_t &variable) const
{
    AV_SCOPE("VulkanBackend::template_target");
    variable = 0u;
    const VulkanSetLayout *const made_for = layouts_.of_template(made);
    if (made_for == nullptr) return nullptr;
    const VulkanSetLayout *const target = set != 0u ? layouts_.of_set(set, variable) : pushed;
    if (set == 0u && pushed != nullptr) variable = pushed->most_variable();
    if (target == nullptr || !target->matches(*made_for)) return nullptr;
    return !target->varies() || templates_.fits(made, *target, variable) ? target : nullptr;
}

bool VulkanBackend::template_named(VkDescriptorUpdateTemplate made, const void *data, uint64_t set, uint64_t device,
                                   const VulkanSetLayout *pushed)
{
    AV_SCOPE("VulkanBackend::template_named");
    const uint64_t number_of = number(made);
    if (handles_.find(number_of, VulkanObjectKind::descriptor_template) == nullptr) {
        lines_.note("a descriptor update refused, the template is not known, template", number_of);
        return false;
    }
    uint32_t                     variable = 0u;
    const VulkanSetLayout *const target = template_target(number_of, set, pushed, variable);
    if (target == nullptr) {
        lines_.note("a descriptor update refused, the set's layout is not the template's or too small, template",
                    number_of);
        return false;
    }
    bool held = true;
    dynamic_ranges_.drop();
    const bool named = templates_.each(number_of, *target, variable, data, template_bytes(made),
                                       [&](const VulkanTemplates::Descriptor &at) {
        uint64_t first = 0u;
        uint64_t second = 0u;
        if (!resolved(at.first_, first) || !resolved(at.second_, second)) return false;
        if (at.first_.kind_ == vkproto::HandleKind::buffer &&
            !ranges_.described(reinterpret_cast<VkBuffer>(first), at.offset_, at.range_)) {
            lines_.write(described_refused);
            return false;
        }
        if (set != 0u &&
            dynamic_ranges_.stage(set, at.binding_, at.element_, first, at.offset_, at.range_) != Status::ok)
            return false;
        if (set != 0u && !guard_.bound(set, at.binding_, at.element_, first, second, device)) held = false;
        return true;
    });
    if (!named) lines_.note("a descriptor update refused, a handle in its data is not known, template", number_of);
    if (!named || !(held || guard_.quiesce(device))) {
        dynamic_ranges_.drop();
        return false;
    }
    dynamic_ranges_.commit();
    return true;
}

void VulkanBackend::on_vkUpdateDescriptorSetWithTemplate(VkDevice device, VkDescriptorSet descriptorSet,
                                                         VkDescriptorUpdateTemplate descriptorUpdateTemplate,
                                                         const void *pData)
{
    AV_SCOPE("VulkanBackend::on_vkUpdateDescriptorSetWithTemplate");
    if (descriptorSet == VK_NULL_HANDLE ||
        !template_named(descriptorUpdateTemplate, pData, number(descriptorSet), number(device), nullptr))
        return;
    RealVulkanDispatch::on_vkUpdateDescriptorSetWithTemplate(device, descriptorSet, descriptorUpdateTemplate, pData);
}

void VulkanBackend::on_vkUpdateDescriptorSetWithTemplateKHR(VkDevice device, VkDescriptorSet descriptorSet,
                                                            VkDescriptorUpdateTemplate descriptorUpdateTemplate,
                                                            const void *pData)
{
    AV_SCOPE("VulkanBackend::on_vkUpdateDescriptorSetWithTemplateKHR");
    on_vkUpdateDescriptorSetWithTemplate(device, descriptorSet, descriptorUpdateTemplate, pData);
}

void VulkanBackend::on_vkCmdPushDescriptorSetWithTemplateKHR(VkCommandBuffer commandBuffer,
                                                             VkDescriptorUpdateTemplate descriptorUpdateTemplate,
                                                             VkPipelineLayout layout, uint32_t set, const void *pData)
{
    AV_SCOPE("VulkanBackend::on_vkCmdPushDescriptorSetWithTemplateKHR");
    const VulkanSetLayout *const pushed = push_layout(layout, set, nullptr);
    if (pushed == nullptr || !template_named(descriptorUpdateTemplate, pData, 0u, 0u, pushed)) return;
    RealVulkanDispatch::on_vkCmdPushDescriptorSetWithTemplateKHR(commandBuffer, descriptorUpdateTemplate, layout, set, pData);
}

void VulkanBackend::on_vkCmdPushDescriptorSetWithTemplate2KHR(
    VkCommandBuffer commandBuffer, const VkPushDescriptorSetWithTemplateInfo *pPushDescriptorSetWithTemplateInfo)
{
    AV_SCOPE("VulkanBackend::on_vkCmdPushDescriptorSetWithTemplate2KHR");
    const VkPushDescriptorSetWithTemplateInfo &info = *pPushDescriptorSetWithTemplateInfo;
    const VulkanSetLayout *const               pushed = push_layout(info.layout, info.set, info.pNext);
    if (pushed == nullptr || !template_named(info.descriptorUpdateTemplate, info.pData, 0u, 0u, pushed)) return;
    RealVulkanDispatch::on_vkCmdPushDescriptorSetWithTemplate2KHR(commandBuffer, pPushDescriptorSetWithTemplateInfo);
}

}
