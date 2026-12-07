#include "icd/vulkan/present_device.hpp"

#include "core/trace/function_scope.hpp"
#include "icd/vulkan/entry_lookup.hpp"

namespace av::icd {

namespace {
using CreateImage = VkResult(VKAPI_PTR *)(VkDevice, const VkImageCreateInfo *, const VkAllocationCallbacks *, VkImage *);
using DestroyImage = void(VKAPI_PTR *)(VkDevice, VkImage, const VkAllocationCallbacks *);
using ImageRequirements = void(VKAPI_PTR *)(VkDevice, VkImage, VkMemoryRequirements *);
using BufferRequirements = void(VKAPI_PTR *)(VkDevice, VkBuffer, VkMemoryRequirements *);
using MemoryProperties = void(VKAPI_PTR *)(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *);
using Allocate = VkResult(VKAPI_PTR *)(VkDevice, const VkMemoryAllocateInfo *, const VkAllocationCallbacks *,
                                       VkDeviceMemory *);
using Free = void(VKAPI_PTR *)(VkDevice, VkDeviceMemory, const VkAllocationCallbacks *);
using BindImage = VkResult(VKAPI_PTR *)(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize);
using BindBuffer = VkResult(VKAPI_PTR *)(VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize);
using CreateBuffer = VkResult(VKAPI_PTR *)(VkDevice, const VkBufferCreateInfo *, const VkAllocationCallbacks *,
                                           VkBuffer *);
using DestroyBuffer = void(VKAPI_PTR *)(VkDevice, VkBuffer, const VkAllocationCallbacks *);
using Map = VkResult(VKAPI_PTR *)(VkDevice, VkDeviceMemory, VkDeviceSize, VkDeviceSize, VkMemoryMapFlags, void **);
using Unmap = void(VKAPI_PTR *)(VkDevice, VkDeviceMemory);
using CreatePool = VkResult(VKAPI_PTR *)(VkDevice, const VkCommandPoolCreateInfo *, const VkAllocationCallbacks *,
                                         VkCommandPool *);
using DestroyPool = void(VKAPI_PTR *)(VkDevice, VkCommandPool, const VkAllocationCallbacks *);
using AllocateCommands = VkResult(VKAPI_PTR *)(VkDevice, const VkCommandBufferAllocateInfo *, VkCommandBuffer *);
using CreateFence = VkResult(VKAPI_PTR *)(VkDevice, const VkFenceCreateInfo *, const VkAllocationCallbacks *,
                                          VkFence *);
using DestroyFence = void(VKAPI_PTR *)(VkDevice, VkFence, const VkAllocationCallbacks *);
using ResetFences = VkResult(VKAPI_PTR *)(VkDevice, uint32_t, const VkFence *);
using WaitFences = VkResult(VKAPI_PTR *)(VkDevice, uint32_t, const VkFence *, VkBool32, uint64_t);
using Begin = VkResult(VKAPI_PTR *)(VkCommandBuffer, const VkCommandBufferBeginInfo *);
using End = VkResult(VKAPI_PTR *)(VkCommandBuffer);
using Barrier = void(VKAPI_PTR *)(VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags,
                                  uint32_t, const VkMemoryBarrier *, uint32_t, const VkBufferMemoryBarrier *, uint32_t,
                                  const VkImageMemoryBarrier *);
using CopyToBuffer = void(VKAPI_PTR *)(VkCommandBuffer, VkImage, VkImageLayout, VkBuffer, uint32_t,
                                       const VkBufferImageCopy *);
using CopyImage = void(VKAPI_PTR *)(VkCommandBuffer, VkImage, VkImageLayout, VkImage, VkImageLayout, uint32_t,
                                    const VkImageCopy *);
using Submit = VkResult(VKAPI_PTR *)(VkQueue, uint32_t, const VkSubmitInfo *, VkFence);

}

PresentDevice::PresentDevice(EntryLookup &entries, VkDevice device, VkPhysicalDevice physical)
    : entries_(entries), device_(device), physical_(physical), made_{}, image_count_(0u), buffer_(VK_NULL_HANDLE),
      buffer_memory_(VK_NULL_HANDLE), mapped_(nullptr), slot_bytes_(0u), pool_(VK_NULL_HANDLE), commands_{},
      fences_{}, doubted_{}
{
    AV_SCOPE("PresentDevice::PresentDevice");
}

PresentDevice::~PresentDevice()
{
    AV_SCOPE("PresentDevice::~PresentDevice");
    release();
}

template <typename Function>
Function PresentDevice::call(const char *name)
{
    AV_SCOPE("PresentDevice::call");
    return reinterpret_cast<Function>(entries_.entry(name));
}

VkResult PresentDevice::make_image(VkFormat format, const VkSwapchainCreateInfoKHR &swapchain, VkImage &image)
{
    AV_SCOPE("PresentDevice::make_image");
    image = VK_NULL_HANDLE;
    if (image_count_ == max_images) return VK_ERROR_OUT_OF_HOST_MEMORY;
    VkImageCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {swapchain.imageExtent.width, swapchain.imageExtent.height, 1u};
    info.mipLevels = 1u;
    info.arrayLayers = 1u;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = swapchain.imageUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.sharingMode = swapchain.imageSharingMode;
    if (info.sharingMode == VK_SHARING_MODE_CONCURRENT) {
        info.queueFamilyIndexCount = swapchain.queueFamilyIndexCount;
        info.pQueueFamilyIndices = swapchain.pQueueFamilyIndices;
    }
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    const VkResult made = call<CreateImage>("vkCreateImage")(device_, &info, nullptr, &image);
    if (made != VK_SUCCESS) {
        image = VK_NULL_HANDLE;
        return made;
    }
    PresentImage &slot = made_[image_count_];
    const VkResult bound = bind_image_memory(image, slot);
    if (bound != VK_SUCCESS) {
        call<DestroyImage>("vkDestroyImage")(device_, image, nullptr);
        image = VK_NULL_HANDLE;
        return bound;
    }
    slot.image_ = image;
    image_count_++;
    return VK_SUCCESS;
}

VkResult PresentDevice::bind_image_memory(VkImage image, PresentImage &made)
{
    AV_SCOPE("PresentDevice::bind_image_memory");
    VkMemoryRequirements needs = {};
    call<ImageRequirements>("vkGetImageMemoryRequirements")(device_, image, &needs);
    uint32_t type = 0u;
    if (!memory_type(needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, type) &&
        !memory_type(needs.memoryTypeBits, 0u, type))
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    VkMemoryAllocateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    info.allocationSize = needs.size;
    info.memoryTypeIndex = type;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    const VkResult allocated = call<Allocate>("vkAllocateMemory")(device_, &info, nullptr, &memory);
    if (allocated != VK_SUCCESS) return allocated;
    const VkResult bound = call<BindImage>("vkBindImageMemory")(device_, image, memory, 0u);
    if (bound != VK_SUCCESS) {
        call<Free>("vkFreeMemory")(device_, memory, nullptr);
        return bound;
    }
    made.memory_ = memory;
    return VK_SUCCESS;
}

bool PresentDevice::memory_type(uint32_t mask, VkMemoryPropertyFlags wanted, uint32_t &type)
{
    AV_SCOPE("PresentDevice::memory_type");
    VkPhysicalDeviceMemoryProperties properties = {};
    call<MemoryProperties>("vkGetPhysicalDeviceMemoryProperties")(physical_, &properties);
    const uint32_t types =
        properties.memoryTypeCount < VK_MAX_MEMORY_TYPES ? properties.memoryTypeCount : VK_MAX_MEMORY_TYPES;
    for (uint32_t index = 0u; index < types; index++) {
        if ((mask & (1u << index)) == 0u) continue;
        if ((properties.memoryTypes[index].propertyFlags & wanted) != wanted) continue;
        type = index;
        return true;
    }
    return false;
}

VkResult PresentDevice::make_readback(VkDeviceSize bytes)
{
    AV_SCOPE("PresentDevice::make_readback");
    if (buffer_ != VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;
    VkBufferCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = bytes * slots;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    const VkResult made = call<CreateBuffer>("vkCreateBuffer")(device_, &info, nullptr, &buffer_);
    if (made != VK_SUCCESS) {
        buffer_ = VK_NULL_HANDLE;
        return made;
    }
    VkMemoryRequirements needs = {};
    call<BufferRequirements>("vkGetBufferMemoryRequirements")(device_, buffer_, &needs);
    uint32_t type = 0u;
    if (!memory_type(needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, type))
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    VkMemoryAllocateInfo memory = {};
    memory.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    memory.allocationSize = needs.size;
    memory.memoryTypeIndex = type;
    VkResult step = call<Allocate>("vkAllocateMemory")(device_, &memory, nullptr, &buffer_memory_);
    if (step != VK_SUCCESS) {
        buffer_memory_ = VK_NULL_HANDLE;
        return step;
    }
    step = call<BindBuffer>("vkBindBufferMemory")(device_, buffer_, buffer_memory_, 0u);
    if (step != VK_SUCCESS) return step;
    void *view = nullptr;
    step = call<Map>("vkMapMemory")(device_, buffer_memory_, 0u, VK_WHOLE_SIZE, 0u, &view);
    if (step != VK_SUCCESS) return step;
    mapped_ = static_cast<uint8_t *>(view);
    slot_bytes_ = bytes;
    return make_commands();
}

VkResult PresentDevice::make_commands()
{
    AV_SCOPE("PresentDevice::make_commands");
    if (pool_ != VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;
    VkCommandPoolCreateInfo pool = {};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = present_family;
    VkResult step = call<CreatePool>("vkCreateCommandPool")(device_, &pool, nullptr, &pool_);
    if (step != VK_SUCCESS) {
        pool_ = VK_NULL_HANDLE;
        return step;
    }
    VkCommandBufferAllocateInfo commands = {};
    commands.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commands.commandPool = pool_;
    commands.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commands.commandBufferCount = slots;
    step = call<AllocateCommands>("vkAllocateCommandBuffers")(device_, &commands, commands_);
    if (step != VK_SUCCESS) {
        for (VkCommandBuffer &buffer : commands_) buffer = VK_NULL_HANDLE;
        return step;
    }
    VkFenceCreateInfo fence = {};
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    for (VkFence &made : fences_) {
        step = call<CreateFence>("vkCreateFence")(device_, &fence, nullptr, &made);
        if (step == VK_SUCCESS) continue;
        made = VK_NULL_HANDLE;
        return step;
    }
    return VK_SUCCESS;
}

const uint8_t *PresentDevice::readback(uint32_t slot) const
{
    AV_SCOPE("PresentDevice::readback");
    return mapped_ != nullptr && slot < slots ? mapped_ + slot * slot_bytes_ : nullptr;
}

VkResult PresentDevice::copy(VkQueue queue, VkImage image, VkExtent2D extent, uint32_t slot)
{
    AV_SCOPE("PresentDevice::copy");
    const VkResult claimed = claim(slot);
    if (claimed != VK_SUCCESS) return claimed;
    const VkResult recorded = record_copy(image, extent, slot);
    if (recorded != VK_SUCCESS) return recorded;
    return run(queue, slot);
}

VkResult PresentDevice::copy_into(VkQueue queue, VkImage image, VkImage target, VkExtent2D extent, uint32_t slot)
{
    AV_SCOPE("PresentDevice::copy_into");
    const VkResult claimed = claim(slot);
    if (claimed != VK_SUCCESS) return claimed;
    const VkResult recorded = record_copy_into(image, target, extent, slot);
    if (recorded != VK_SUCCESS) return recorded;
    return run(queue, slot);
}

VkResult PresentDevice::claim(uint32_t slot)
{
    AV_SCOPE("PresentDevice::claim");
    if (slot >= slots || fences_[slot] == VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;
    return doubted_[slot] ? finish(slot) : VK_SUCCESS;
}

VkResult PresentDevice::finish(uint32_t slot)
{
    AV_SCOPE("PresentDevice::finish");
    if (slot >= slots || fences_[slot] == VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult waited = call<WaitFences>("vkWaitForFences")(device_, 1u, &fences_[slot], VK_TRUE, copy_timeout_ns);
    if (waited != VK_SUCCESS) {
        // The copy may still be pending: its fence stays tied to it and the slot stays doubted, so it is never
        // re-recorded or resubmitted before it ends.
        doubted_[slot] = true;
        return waited == VK_TIMEOUT ? VK_ERROR_DEVICE_LOST : waited;
    }
    doubted_[slot] = false;
    return call<ResetFences>("vkResetFences")(device_, 1u, &fences_[slot]);
}

VkFence PresentDevice::fence(uint32_t slot) const
{
    AV_SCOPE("PresentDevice::fence");
    return slot < slots ? fences_[slot] : VK_NULL_HANDLE;
}

void PresentDevice::doubt(uint32_t slot)
{
    AV_SCOPE("PresentDevice::doubt");
    if (slot < slots) doubted_[slot] = true;
}

VkResult PresentDevice::run(VkQueue queue, uint32_t slot)
{
    AV_SCOPE("PresentDevice::run");
    VkSubmitInfo submit = {};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &commands_[slot];
    return call<Submit>("vkQueueSubmit")(queue, 1u, &submit, fences_[slot]);
}

VkResult PresentDevice::record_copy(VkImage image, VkExtent2D extent, uint32_t slot)
{
    AV_SCOPE("PresentDevice::record_copy");
    if (buffer_ == VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;
    const VkCommandBuffer    commands = commands_[slot];
    VkCommandBufferBeginInfo begin = {};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    const VkResult begun = call<Begin>("vkBeginCommandBuffer")(commands, &begin);
    if (begun != VK_SUCCESS) return begun;
    transition(commands, image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy region = {};
    region.bufferOffset = slot * slot_bytes_;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1u;
    region.imageExtent = {extent.width, extent.height, 1u};
    call<CopyToBuffer>("vkCmdCopyImageToBuffer")(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer_, 1u,
                                                 &region);
    transition(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    return call<End>("vkEndCommandBuffer")(commands);
}

VkResult PresentDevice::record_copy_into(VkImage image, VkImage target, VkExtent2D extent, uint32_t slot)
{
    AV_SCOPE("PresentDevice::record_copy_into");
    const VkCommandBuffer    commands = commands_[slot];
    VkCommandBufferBeginInfo begin = {};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    const VkResult begun = call<Begin>("vkBeginCommandBuffer")(commands, &begin);
    if (begun != VK_SUCCESS) return begun;
    transition(commands, image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    transition(commands, target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy region = {};
    region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.srcSubresource.layerCount = 1u;
    region.dstSubresource = region.srcSubresource;
    region.extent = {extent.width, extent.height, 1u};
    call<CopyImage>("vkCmdCopyImage")(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target,
                                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);
    transition(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    release_to_external(commands, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    return call<End>("vkEndCommandBuffer")(commands);
}

void PresentDevice::transition(VkCommandBuffer commands, VkImage image, VkImageLayout from, VkImageLayout to)
{
    AV_SCOPE("PresentDevice::transition");
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.dstAccessMask = to == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ? VK_ACCESS_TRANSFER_WRITE_BIT : 0u;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1u;
    barrier.subresourceRange.layerCount = 1u;
    call<Barrier>("vkCmdPipelineBarrier")(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u,
                                          0u, nullptr, 0u, nullptr, 1u, &barrier);
}

void PresentDevice::release_to_external(VkCommandBuffer commands, VkImage image, VkImageLayout from,
                                        VkImageLayout to)
{
    AV_SCOPE("PresentDevice::release_to_external");
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = present_family;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1u;
    barrier.subresourceRange.layerCount = 1u;
    call<Barrier>("vkCmdPipelineBarrier")(commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                          VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u,
                                          &barrier);
}

void PresentDevice::release()
{
    AV_SCOPE("PresentDevice::release");
    for (uint32_t slot = 0u; slot < slots; slot++)
        if (doubted_[slot]) static_cast<void>(finish(slot));
    for (VkFence &made : fences_) {
        if (made != VK_NULL_HANDLE) call<DestroyFence>("vkDestroyFence")(device_, made, nullptr);
        made = VK_NULL_HANDLE;
    }
    if (pool_ != VK_NULL_HANDLE) call<DestroyPool>("vkDestroyCommandPool")(device_, pool_, nullptr);
    if (mapped_ != nullptr) call<Unmap>("vkUnmapMemory")(device_, buffer_memory_);
    if (buffer_ != VK_NULL_HANDLE) call<DestroyBuffer>("vkDestroyBuffer")(device_, buffer_, nullptr);
    if (buffer_memory_ != VK_NULL_HANDLE) call<Free>("vkFreeMemory")(device_, buffer_memory_, nullptr);
    pool_ = VK_NULL_HANDLE;
    for (VkCommandBuffer &buffer : commands_) buffer = VK_NULL_HANDLE;
    mapped_ = nullptr;
    slot_bytes_ = 0u;
    buffer_ = VK_NULL_HANDLE;
    buffer_memory_ = VK_NULL_HANDLE;
    for (uint32_t index = image_count_; index > 0u; index--) {
        const PresentImage &made = made_[index - 1u];
        call<DestroyImage>("vkDestroyImage")(device_, made.image_, nullptr);
        call<Free>("vkFreeMemory")(device_, made.memory_, nullptr);
        made_[index - 1u] = PresentImage{};
    }
    image_count_ = 0u;
}

PresentImage PresentDevice::made(uint32_t index) const
{
    AV_SCOPE("PresentDevice::made");
    return index < image_count_ ? made_[index] : PresentImage{};
}

uint32_t PresentDevice::images() const
{
    AV_SCOPE("PresentDevice::images");
    return image_count_;
}

bool PresentDevice::invariants_hold() const
{
    AV_SCOPE("PresentDevice::invariants_hold");
    if (image_count_ > max_images) return false;
    for (uint32_t index = 0u; index < max_images; index++) {
        const bool counted = index < image_count_;
        if (counted != (made_[index].image_ != VK_NULL_HANDLE)) return false;
        if (counted != (made_[index].memory_ != VK_NULL_HANDLE)) return false;
    }
    for (uint32_t slot = 0u; slot < slots; slot++)
        if (doubted_[slot] && fences_[slot] == VK_NULL_HANDLE) return false;
    return mapped_ == nullptr || buffer_memory_ != VK_NULL_HANDLE;
}

}
