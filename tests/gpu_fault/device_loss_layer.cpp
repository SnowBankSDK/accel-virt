#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstring>
#include <pthread.h>

#define AV_LOSS_EXPORT extern "C" __attribute__((visibility("default")))

namespace {

constexpr std::uint32_t max_instances = 64u;
constexpr std::uint32_t max_devices = 256u;
constexpr std::uint32_t max_submits = 64u;
constexpr std::uint32_t max_buffers = 4096u;
constexpr std::uint32_t max_pending_pools = 256u;

void *key_of(const void *handle)
{
    return *static_cast<void *const *>(handle);
}

struct Instance {
    void                     *key;
    VkInstance                instance;
    PFN_vkGetInstanceProcAddr next;
    PFN_vkDestroyInstance     destroy;
};

struct Device {
    void                       *key;
    VkDevice                    device;
    PFN_vkGetDeviceProcAddr     next;
    PFN_vkDestroyDevice         destroy;
    PFN_vkQueueSubmit           submit;
    PFN_vkQueueSubmit2          submit2;
    PFN_vkQueueSubmit2          submit2_khr;
    PFN_vkQueueWaitIdle         queue_wait_idle;
    PFN_vkDeviceWaitIdle        device_wait_idle;
    PFN_vkWaitForFences         wait_for_fences;
    PFN_vkWaitSemaphores        wait_semaphores;
    PFN_vkWaitSemaphores        wait_semaphores_khr;
    PFN_vkGetFenceStatus        fence_status;
    PFN_vkGetEventStatus        event_status;
    PFN_vkGetSemaphoreCounterValue counter_value;
    PFN_vkGetSemaphoreCounterValue counter_value_khr;
    PFN_vkGetQueryPoolResults   query_results;
    PFN_vkQueueBindSparse       bind_sparse;
    PFN_vkQueuePresentKHR       present;
    PFN_vkAcquireNextImageKHR   acquire;
    PFN_vkAllocateCommandBuffers allocate_buffers;
    PFN_vkResetCommandPool      reset_pool;
    PFN_vkDestroyCommandPool    destroy_pool;
    PFN_vkMapMemory             map;
    VkDeviceSize                failed_map_size;
    bool                        lost;
    bool                        held;
    bool                        stalled;
    std::uint64_t               submits;
    std::uint64_t               pending_resets;
};

struct BufferPool {
    VkCommandBuffer buffer;
    VkCommandPool   pool;
};

class Registry {
public:
    Registry()
        : mutex_(PTHREAD_MUTEX_INITIALIZER), released_(PTHREAD_COND_INITIALIZER), instances_{}, devices_{}, buffers_{},
          next_buffer_(0u), pending_{}
    {
    }

    void add(const Instance &instance)
    {
        pthread_mutex_lock(&mutex_);
        for (Instance &slot : instances_)
            if (slot.key == nullptr) {
                slot = instance;
                break;
            }
        pthread_mutex_unlock(&mutex_);
    }

    bool instance(const void *key, Instance &found)
    {
        pthread_mutex_lock(&mutex_);
        bool known = false;
        for (const Instance &slot : instances_)
            if (key != nullptr && slot.key == key) {
                found = slot;
                known = true;
            }
        pthread_mutex_unlock(&mutex_);
        return known;
    }

    void remove_instance(const void *key)
    {
        pthread_mutex_lock(&mutex_);
        for (Instance &slot : instances_)
            if (slot.key == key) slot = Instance{};
        pthread_mutex_unlock(&mutex_);
    }

    void add(const Device &device)
    {
        pthread_mutex_lock(&mutex_);
        for (Device &slot : devices_)
            if (slot.key == nullptr) {
                slot = device;
                break;
            }
        pthread_mutex_unlock(&mutex_);
    }

    bool device(const void *key, Device &found)
    {
        pthread_mutex_lock(&mutex_);
        bool known = false;
        for (const Device &slot : devices_)
            if (key != nullptr && slot.key == key) {
                found = slot;
                known = true;
            }
        pthread_mutex_unlock(&mutex_);
        return known;
    }

    void remove_device(const void *key)
    {
        pthread_mutex_lock(&mutex_);
        for (Device &slot : devices_)
            if (slot.key == key) slot = Device{};
        pthread_cond_broadcast(&released_);
        pthread_mutex_unlock(&mutex_);
    }

    void lose(const void *key)
    {
        pthread_mutex_lock(&mutex_);
        for (Device &slot : devices_)
            if (key != nullptr && slot.key == key) slot.lost = true;
        pthread_mutex_unlock(&mutex_);
    }

    void hold(const void *key)
    {
        pthread_mutex_lock(&mutex_);
        for (Device &slot : devices_)
            if (key != nullptr && slot.key == key) slot.held = true;
        pthread_mutex_unlock(&mutex_);
    }

    void release(const void *key)
    {
        pthread_mutex_lock(&mutex_);
        for (Device &slot : devices_)
            if (key != nullptr && slot.key == key) slot.held = false;
        pthread_cond_broadcast(&released_);
        pthread_mutex_unlock(&mutex_);
    }

    void count_submit(const void *key)
    {
        pthread_mutex_lock(&mutex_);
        for (Device &slot : devices_)
            if (key != nullptr && slot.key == key) slot.submits++;
        pthread_mutex_unlock(&mutex_);
    }

    void fail_map(const void *key, VkDeviceSize size)
    {
        pthread_mutex_lock(&mutex_);
        for (Device &slot : devices_)
            if (key != nullptr && slot.key == key) slot.failed_map_size = size;
        pthread_mutex_unlock(&mutex_);
    }

    bool map_fails(const void *key, VkDeviceSize size)
    {
        pthread_mutex_lock(&mutex_);
        bool fails = false;
        for (Device &slot : devices_)
            if (key != nullptr && slot.key == key && slot.failed_map_size != 0u && size >= slot.failed_map_size) {
                slot.failed_map_size = 0u;
                fails = true;
            }
        pthread_mutex_unlock(&mutex_);
        return fails;
    }

    std::uint64_t submits(const void *key)
    {
        pthread_mutex_lock(&mutex_);
        std::uint64_t counted = 0u;
        for (const Device &slot : devices_)
            if (key != nullptr && slot.key == key) counted = slot.submits;
        pthread_mutex_unlock(&mutex_);
        return counted;
    }

    void wait_while_held(const void *key)
    {
        pthread_mutex_lock(&mutex_);
        while (held_locked(key)) pthread_cond_wait(&released_, &mutex_);
        pthread_mutex_unlock(&mutex_);
    }

    // A stalled device answers as if it had finished nothing submitted since: what is submitted meanwhile counts as
    // pending, and a reset of a command pool holding it counts against whoever made it
    void stall(const void *key, bool stalled)
    {
        pthread_mutex_lock(&mutex_);
        for (Device &slot : devices_)
            if (key != nullptr && slot.key == key) {
                slot.stalled = stalled;
                if (stalled) slot.pending_resets = 0u;
            }
        for (VkCommandPool &pool : pending_) pool = VK_NULL_HANDLE;
        pthread_cond_broadcast(&released_);
        pthread_mutex_unlock(&mutex_);
    }

    void wait_while_stalled(const void *key)
    {
        pthread_mutex_lock(&mutex_);
        while (stalled_locked(key)) pthread_cond_wait(&released_, &mutex_);
        pthread_mutex_unlock(&mutex_);
    }

    void note_buffers(VkCommandPool pool, std::uint32_t count, const VkCommandBuffer *buffers)
    {
        pthread_mutex_lock(&mutex_);
        for (std::uint32_t index = 0u; index < count; index++)
            buffers_[next_buffer_++ % max_buffers] = BufferPool{buffers[index], pool};
        pthread_mutex_unlock(&mutex_);
    }

    void mark_pending(VkCommandBuffer buffer)
    {
        pthread_mutex_lock(&mutex_);
        VkCommandPool pool = VK_NULL_HANDLE;
        for (const BufferPool &known : buffers_)
            if (buffer != VK_NULL_HANDLE && known.buffer == buffer) pool = known.pool;
        if (pool != VK_NULL_HANDLE && !pending_locked(pool))
            for (VkCommandPool &slot : pending_)
                if (slot == VK_NULL_HANDLE) {
                    slot = pool;
                    break;
                }
        pthread_mutex_unlock(&mutex_);
    }

    void count_reset(const void *key, VkCommandPool pool)
    {
        pthread_mutex_lock(&mutex_);
        for (Device &slot : devices_)
            if (key != nullptr && slot.key == key && slot.stalled && pending_locked(pool)) slot.pending_resets++;
        pthread_mutex_unlock(&mutex_);
    }

    void forget(VkCommandPool pool)
    {
        pthread_mutex_lock(&mutex_);
        for (BufferPool &known : buffers_)
            if (known.pool == pool) known = BufferPool{VK_NULL_HANDLE, VK_NULL_HANDLE};
        for (VkCommandPool &slot : pending_)
            if (slot == pool) slot = VK_NULL_HANDLE;
        pthread_mutex_unlock(&mutex_);
    }

    std::uint64_t pending_resets(const void *key)
    {
        pthread_mutex_lock(&mutex_);
        std::uint64_t counted = 0u;
        for (const Device &slot : devices_)
            if (key != nullptr && slot.key == key) counted = slot.pending_resets;
        pthread_mutex_unlock(&mutex_);
        return counted;
    }

private:
    bool stalled_locked(const void *key) const
    {
        for (const Device &slot : devices_)
            if (key != nullptr && slot.key == key && slot.stalled) return true;
        return false;
    }

    bool pending_locked(VkCommandPool pool) const
    {
        for (const VkCommandPool slot : pending_)
            if (pool != VK_NULL_HANDLE && slot == pool) return true;
        return false;
    }

    bool held_locked(const void *key) const
    {
        for (const Device &slot : devices_)
            if (key != nullptr && slot.key == key && slot.held) return true;
        return false;
    }

    pthread_mutex_t mutex_;
    pthread_cond_t  released_;
    Instance        instances_[max_instances];
    Device          devices_[max_devices];
    BufferPool      buffers_[max_buffers];
    std::uint32_t   next_buffer_;
    VkCommandPool   pending_[max_pending_pools];
};

Registry registry;

template <typename Entry>
Entry device_entry(PFN_vkGetDeviceProcAddr next, VkDevice device, const char *name)
{
    return reinterpret_cast<Entry>(next(device, name));
}

Device device_of(const void *handle)
{
    Device found{};
    static_cast<void>(registry.device(key_of(handle), found));
    return found;
}

VKAPI_ATTR void VKAPI_CALL lose_device(VkDevice device)
{
    registry.lose(key_of(device));
}

VKAPI_ATTR void VKAPI_CALL hold_submits(VkDevice device)
{
    registry.hold(key_of(device));
}

VKAPI_ATTR void VKAPI_CALL release_submits(VkDevice device)
{
    registry.release(key_of(device));
}

VKAPI_ATTR void VKAPI_CALL fail_next_map(VkDevice device, VkDeviceSize size)
{
    registry.fail_map(key_of(device), size);
}

VKAPI_ATTR VkResult VKAPI_CALL map_memory(VkDevice handle, VkDeviceMemory memory, VkDeviceSize offset,
                                          VkDeviceSize size, VkMemoryMapFlags flags, void **data)
{
    if (registry.map_fails(key_of(handle), size)) return VK_ERROR_MEMORY_MAP_FAILED;
    return device_of(handle).map(handle, memory, offset, size, flags, data);
}

VKAPI_ATTR std::uint64_t VKAPI_CALL submit_count(VkDevice device)
{
    return registry.submits(key_of(device));
}

VKAPI_ATTR void VKAPI_CALL stall_device(VkDevice device)
{
    registry.stall(key_of(device), true);
}

VKAPI_ATTR void VKAPI_CALL resume_device(VkDevice device)
{
    registry.stall(key_of(device), false);
}

VKAPI_ATTR std::uint64_t VKAPI_CALL pending_resets(VkDevice device)
{
    return registry.pending_resets(key_of(device));
}

void mark_submitted(const Device &device, uint32_t count, const VkSubmitInfo *submits)
{
    if (!device.stalled) return;
    for (uint32_t index = 0u; index < count; index++)
        for (uint32_t buffer = 0u; buffer < submits[index].commandBufferCount; buffer++)
            registry.mark_pending(submits[index].pCommandBuffers[buffer]);
}

void mark_submitted(const Device &device, uint32_t count, const VkSubmitInfo2 *submits)
{
    if (!device.stalled) return;
    for (uint32_t index = 0u; index < count; index++)
        for (uint32_t buffer = 0u; buffer < submits[index].commandBufferInfoCount; buffer++)
            registry.mark_pending(submits[index].pCommandBufferInfos[buffer].commandBuffer);
}

VKAPI_ATTR VkResult VKAPI_CALL queue_submit(VkQueue queue, uint32_t count, const VkSubmitInfo *submits, VkFence fence)
{
    registry.count_submit(key_of(queue));
    registry.wait_while_held(key_of(queue));
    const Device device = device_of(queue);
    mark_submitted(device, count, submits);
    if (!device.lost) return device.submit(queue, count, submits, fence);
    if (count > max_submits) return VK_ERROR_DEVICE_LOST;
    VkSubmitInfo empty[max_submits];
    for (uint32_t index = 0u; index < count; index++) {
        empty[index] = submits[index];
        empty[index].commandBufferCount = 0u;
        empty[index].pCommandBuffers = nullptr;
    }
    static_cast<void>(device.submit(queue, count, empty, fence));
    return VK_ERROR_DEVICE_LOST;
}

VkResult submit2_lost(PFN_vkQueueSubmit2 submit, VkQueue queue, uint32_t count, const VkSubmitInfo2 *submits,
                      VkFence fence)
{
    if (count > max_submits) return VK_ERROR_DEVICE_LOST;
    VkSubmitInfo2 empty[max_submits];
    for (uint32_t index = 0u; index < count; index++) {
        empty[index] = submits[index];
        empty[index].commandBufferInfoCount = 0u;
        empty[index].pCommandBufferInfos = nullptr;
    }
    static_cast<void>(submit(queue, count, empty, fence));
    return VK_ERROR_DEVICE_LOST;
}

VKAPI_ATTR VkResult VKAPI_CALL queue_submit2(VkQueue queue, uint32_t count, const VkSubmitInfo2 *submits,
                                             VkFence fence)
{
    registry.count_submit(key_of(queue));
    registry.wait_while_held(key_of(queue));
    const Device device = device_of(queue);
    mark_submitted(device, count, submits);
    if (!device.lost) return device.submit2(queue, count, submits, fence);
    return submit2_lost(device.submit2, queue, count, submits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL queue_submit2_khr(VkQueue queue, uint32_t count, const VkSubmitInfo2 *submits,
                                                 VkFence fence)
{
    registry.count_submit(key_of(queue));
    registry.wait_while_held(key_of(queue));
    const Device device = device_of(queue);
    mark_submitted(device, count, submits);
    if (!device.lost) return device.submit2_khr(queue, count, submits, fence);
    return submit2_lost(device.submit2_khr, queue, count, submits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL queue_wait_idle(VkQueue queue)
{
    const Device   device = device_of(queue);
    const VkResult waited = device.queue_wait_idle(queue);
    return device.lost ? VK_ERROR_DEVICE_LOST : waited;
}

VKAPI_ATTR VkResult VKAPI_CALL device_wait_idle(VkDevice handle)
{
    const Device   device = device_of(handle);
    const VkResult waited = device.device_wait_idle(handle);
    return device.lost ? VK_ERROR_DEVICE_LOST : waited;
}

VKAPI_ATTR VkResult VKAPI_CALL wait_for_fences(VkDevice handle, uint32_t count, const VkFence *fences, VkBool32 all,
                                               uint64_t timeout)
{
    const Device   device = device_of(handle);
    const VkResult waited = device.wait_for_fences(handle, count, fences, all, timeout);
    return device.lost ? VK_ERROR_DEVICE_LOST : waited;
}

// A stalled device times out every wait that can time out, and holds the others until it resumes
bool stalled_past(VkDevice handle, uint64_t timeout, Device &device)
{
    device = device_of(handle);
    if (!device.stalled || device.lost) return false;
    if (timeout != UINT64_MAX) return true;
    registry.wait_while_stalled(key_of(handle));
    device = device_of(handle);
    return false;
}

VKAPI_ATTR VkResult VKAPI_CALL wait_semaphores(VkDevice handle, const VkSemaphoreWaitInfo *info, uint64_t timeout)
{
    Device device{};
    if (stalled_past(handle, timeout, device)) return VK_TIMEOUT;
    const VkResult waited = device.wait_semaphores(handle, info, timeout);
    return device.lost ? VK_ERROR_DEVICE_LOST : waited;
}

VKAPI_ATTR VkResult VKAPI_CALL wait_semaphores_khr(VkDevice handle, const VkSemaphoreWaitInfo *info, uint64_t timeout)
{
    Device device{};
    if (stalled_past(handle, timeout, device)) return VK_TIMEOUT;
    const VkResult waited = device.wait_semaphores_khr(handle, info, timeout);
    return device.lost ? VK_ERROR_DEVICE_LOST : waited;
}

VKAPI_ATTR VkResult VKAPI_CALL fence_status(VkDevice handle, VkFence fence)
{
    const Device device = device_of(handle);
    return device.lost ? VK_ERROR_DEVICE_LOST : device.fence_status(handle, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL event_status(VkDevice handle, VkEvent event)
{
    const Device device = device_of(handle);
    return device.lost ? VK_ERROR_DEVICE_LOST : device.event_status(handle, event);
}

VKAPI_ATTR VkResult VKAPI_CALL counter_value(VkDevice handle, VkSemaphore semaphore, uint64_t *value)
{
    const Device device = device_of(handle);
    if (device.lost) return VK_ERROR_DEVICE_LOST;
    if (!device.stalled) return device.counter_value(handle, semaphore, value);
    *value = 0u;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL counter_value_khr(VkDevice handle, VkSemaphore semaphore, uint64_t *value)
{
    const Device device = device_of(handle);
    if (device.lost) return VK_ERROR_DEVICE_LOST;
    if (!device.stalled) return device.counter_value_khr(handle, semaphore, value);
    *value = 0u;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL allocate_buffers(VkDevice handle, const VkCommandBufferAllocateInfo *info,
                                                VkCommandBuffer *buffers)
{
    const Device   device = device_of(handle);
    const VkResult made = device.allocate_buffers(handle, info, buffers);
    if (made == VK_SUCCESS) registry.note_buffers(info->commandPool, info->commandBufferCount, buffers);
    return made;
}

VKAPI_ATTR VkResult VKAPI_CALL reset_pool(VkDevice handle, VkCommandPool pool, VkCommandPoolResetFlags flags)
{
    registry.count_reset(key_of(handle), pool);
    return device_of(handle).reset_pool(handle, pool, flags);
}

VKAPI_ATTR void VKAPI_CALL destroy_pool(VkDevice handle, VkCommandPool pool, const VkAllocationCallbacks *allocator)
{
    registry.count_reset(key_of(handle), pool);
    registry.forget(pool);
    device_of(handle).destroy_pool(handle, pool, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL query_results(VkDevice handle, VkQueryPool pool, uint32_t first, uint32_t count,
                                             size_t size, void *data, VkDeviceSize stride, VkQueryResultFlags flags)
{
    const Device device = device_of(handle);
    return device.lost ? VK_ERROR_DEVICE_LOST
                       : device.query_results(handle, pool, first, count, size, data, stride, flags);
}

VKAPI_ATTR VkResult VKAPI_CALL bind_sparse(VkQueue queue, uint32_t count, const VkBindSparseInfo *infos, VkFence fence)
{
    const Device device = device_of(queue);
    return device.lost ? VK_ERROR_DEVICE_LOST : device.bind_sparse(queue, count, infos, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL queue_present(VkQueue queue, const VkPresentInfoKHR *info)
{
    const Device device = device_of(queue);
    return device.lost ? VK_ERROR_DEVICE_LOST : device.present(queue, info);
}

VKAPI_ATTR VkResult VKAPI_CALL acquire_next_image(VkDevice handle, VkSwapchainKHR swapchain, uint64_t timeout,
                                                  VkSemaphore semaphore, VkFence fence, uint32_t *index)
{
    const Device device = device_of(handle);
    return device.lost ? VK_ERROR_DEVICE_LOST : device.acquire(handle, swapchain, timeout, semaphore, fence, index);
}

VKAPI_ATTR void VKAPI_CALL destroy_device(VkDevice handle, const VkAllocationCallbacks *allocator)
{
    const Device device = device_of(handle);
    registry.remove_device(key_of(handle));
    if (device.destroy != nullptr) device.destroy(handle, allocator);
}

PFN_vkVoidFunction device_proc(VkDevice device, const char *name);

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL get_device_proc_addr(VkDevice device, const char *name)
{
    return device_proc(device, name);
}

PFN_vkVoidFunction device_proc(VkDevice handle, const char *name)
{
    struct Wrapped {
        const char        *name;
        PFN_vkVoidFunction ours;
    };
    static const Wrapped wrapped[] = {
        {"vkQueueSubmit", reinterpret_cast<PFN_vkVoidFunction>(&queue_submit)},
        {"vkQueueSubmit2", reinterpret_cast<PFN_vkVoidFunction>(&queue_submit2)},
        {"vkQueueSubmit2KHR", reinterpret_cast<PFN_vkVoidFunction>(&queue_submit2_khr)},
        {"vkQueueWaitIdle", reinterpret_cast<PFN_vkVoidFunction>(&queue_wait_idle)},
        {"vkDeviceWaitIdle", reinterpret_cast<PFN_vkVoidFunction>(&device_wait_idle)},
        {"vkWaitForFences", reinterpret_cast<PFN_vkVoidFunction>(&wait_for_fences)},
        {"vkWaitSemaphores", reinterpret_cast<PFN_vkVoidFunction>(&wait_semaphores)},
        {"vkWaitSemaphoresKHR", reinterpret_cast<PFN_vkVoidFunction>(&wait_semaphores_khr)},
        {"vkGetFenceStatus", reinterpret_cast<PFN_vkVoidFunction>(&fence_status)},
        {"vkGetEventStatus", reinterpret_cast<PFN_vkVoidFunction>(&event_status)},
        {"vkGetSemaphoreCounterValue", reinterpret_cast<PFN_vkVoidFunction>(&counter_value)},
        {"vkGetSemaphoreCounterValueKHR", reinterpret_cast<PFN_vkVoidFunction>(&counter_value_khr)},
        {"vkGetQueryPoolResults", reinterpret_cast<PFN_vkVoidFunction>(&query_results)},
        {"vkQueueBindSparse", reinterpret_cast<PFN_vkVoidFunction>(&bind_sparse)},
        {"vkQueuePresentKHR", reinterpret_cast<PFN_vkVoidFunction>(&queue_present)},
        {"vkAcquireNextImageKHR", reinterpret_cast<PFN_vkVoidFunction>(&acquire_next_image)},
        {"vkDestroyDevice", reinterpret_cast<PFN_vkVoidFunction>(&destroy_device)},
        {"vkAllocateCommandBuffers", reinterpret_cast<PFN_vkVoidFunction>(&allocate_buffers)},
        {"vkResetCommandPool", reinterpret_cast<PFN_vkVoidFunction>(&reset_pool)},
        {"vkDestroyCommandPool", reinterpret_cast<PFN_vkVoidFunction>(&destroy_pool)},
        {"vkMapMemory", reinterpret_cast<PFN_vkVoidFunction>(&map_memory)},
    };
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&get_device_proc_addr);
    if (std::strcmp(name, "vkAvLoseDeviceAV") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&lose_device);
    if (std::strcmp(name, "vkAvHoldSubmitsAV") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&hold_submits);
    if (std::strcmp(name, "vkAvReleaseSubmitsAV") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&release_submits);
    if (std::strcmp(name, "vkAvSubmitCountAV") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&submit_count);
    if (std::strcmp(name, "vkAvStallDeviceAV") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&stall_device);
    if (std::strcmp(name, "vkAvResumeDeviceAV") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&resume_device);
    if (std::strcmp(name, "vkAvPendingResetsAV") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&pending_resets);
    if (std::strcmp(name, "vkAvFailNextMapAV") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&fail_next_map);
    Device device{};
    if (handle == VK_NULL_HANDLE || !registry.device(key_of(handle), device)) return nullptr;
    const PFN_vkVoidFunction next = device.next(handle, name);
    if (next == nullptr) return nullptr;
    for (const Wrapped &entry : wrapped)
        if (std::strcmp(name, entry.name) == 0) return entry.ours;
    return next;
}

template <typename Info, typename Link>
Link *chain_link(const Info *info, VkStructureType type)
{
    const VkBaseInStructure *next = static_cast<const VkBaseInStructure *>(info->pNext);
    for (; next != nullptr; next = next->pNext) {
        if (next->sType != type) continue;
        Link *link = const_cast<Link *>(reinterpret_cast<const Link *>(next));
        if (link->function == VK_LAYER_LINK_INFO) return link;
    }
    return nullptr;
}

VKAPI_ATTR VkResult VKAPI_CALL create_device(VkPhysicalDevice physical, const VkDeviceCreateInfo *info,
                                             const VkAllocationCallbacks *allocator, VkDevice *made)
{
    VkLayerDeviceCreateInfo *const link =
        chain_link<VkDeviceCreateInfo, VkLayerDeviceCreateInfo>(info, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
    if (link == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    const PFN_vkGetInstanceProcAddr next_instance = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const PFN_vkGetDeviceProcAddr   next_device = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    Instance owner{};
    const VkInstance instance = registry.instance(key_of(physical), owner) ? owner.instance : VK_NULL_HANDLE;
    const auto create = reinterpret_cast<PFN_vkCreateDevice>(next_instance(instance, "vkCreateDevice"));
    if (create == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const VkResult result = create(physical, info, allocator, made);
    if (result != VK_SUCCESS) return result;
    const VkDevice device = *made;
    Device kept{};
    kept.key = key_of(device);
    kept.device = device;
    kept.next = next_device;
    kept.destroy = device_entry<PFN_vkDestroyDevice>(next_device, device, "vkDestroyDevice");
    kept.submit = device_entry<PFN_vkQueueSubmit>(next_device, device, "vkQueueSubmit");
    kept.submit2 = device_entry<PFN_vkQueueSubmit2>(next_device, device, "vkQueueSubmit2");
    kept.submit2_khr = device_entry<PFN_vkQueueSubmit2>(next_device, device, "vkQueueSubmit2KHR");
    kept.queue_wait_idle = device_entry<PFN_vkQueueWaitIdle>(next_device, device, "vkQueueWaitIdle");
    kept.device_wait_idle = device_entry<PFN_vkDeviceWaitIdle>(next_device, device, "vkDeviceWaitIdle");
    kept.wait_for_fences = device_entry<PFN_vkWaitForFences>(next_device, device, "vkWaitForFences");
    kept.wait_semaphores = device_entry<PFN_vkWaitSemaphores>(next_device, device, "vkWaitSemaphores");
    kept.wait_semaphores_khr = device_entry<PFN_vkWaitSemaphores>(next_device, device, "vkWaitSemaphoresKHR");
    kept.fence_status = device_entry<PFN_vkGetFenceStatus>(next_device, device, "vkGetFenceStatus");
    kept.event_status = device_entry<PFN_vkGetEventStatus>(next_device, device, "vkGetEventStatus");
    kept.counter_value = device_entry<PFN_vkGetSemaphoreCounterValue>(next_device, device, "vkGetSemaphoreCounterValue");
    kept.counter_value_khr =
        device_entry<PFN_vkGetSemaphoreCounterValue>(next_device, device, "vkGetSemaphoreCounterValueKHR");
    kept.query_results = device_entry<PFN_vkGetQueryPoolResults>(next_device, device, "vkGetQueryPoolResults");
    kept.bind_sparse = device_entry<PFN_vkQueueBindSparse>(next_device, device, "vkQueueBindSparse");
    kept.present = device_entry<PFN_vkQueuePresentKHR>(next_device, device, "vkQueuePresentKHR");
    kept.acquire = device_entry<PFN_vkAcquireNextImageKHR>(next_device, device, "vkAcquireNextImageKHR");
    kept.allocate_buffers = device_entry<PFN_vkAllocateCommandBuffers>(next_device, device, "vkAllocateCommandBuffers");
    kept.reset_pool = device_entry<PFN_vkResetCommandPool>(next_device, device, "vkResetCommandPool");
    kept.destroy_pool = device_entry<PFN_vkDestroyCommandPool>(next_device, device, "vkDestroyCommandPool");
    kept.map = device_entry<PFN_vkMapMemory>(next_device, device, "vkMapMemory");
    kept.failed_map_size = 0u;
    kept.lost = false;
    kept.held = false;
    kept.stalled = false;
    kept.pending_resets = 0u;
    registry.add(kept);
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL destroy_instance(VkInstance handle, const VkAllocationCallbacks *allocator)
{
    Instance instance{};
    const bool known = registry.instance(key_of(handle), instance);
    registry.remove_instance(key_of(handle));
    if (known && instance.destroy != nullptr) instance.destroy(handle, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL create_instance(const VkInstanceCreateInfo *info, const VkAllocationCallbacks *allocator,
                                               VkInstance *made)
{
    VkLayerInstanceCreateInfo *const link = chain_link<VkInstanceCreateInfo, VkLayerInstanceCreateInfo>(
        info, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
    if (link == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    const PFN_vkGetInstanceProcAddr next = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const auto create = reinterpret_cast<PFN_vkCreateInstance>(next(VK_NULL_HANDLE, "vkCreateInstance"));
    if (create == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const VkResult result = create(info, allocator, made);
    if (result != VK_SUCCESS) return result;
    Instance kept{};
    kept.key = key_of(*made);
    kept.instance = *made;
    kept.next = next;
    kept.destroy = reinterpret_cast<PFN_vkDestroyInstance>(next(*made, "vkDestroyInstance"));
    registry.add(kept);
    return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL get_instance_proc_addr(VkInstance instance, const char *name)
{
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(&get_instance_proc_addr);
    if (std::strcmp(name, "vkCreateInstance") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&create_instance);
    if (std::strcmp(name, "vkDestroyInstance") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&destroy_instance);
    if (std::strcmp(name, "vkCreateDevice") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&create_device);
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(&get_device_proc_addr);
    Instance kept{};
    if (instance == VK_NULL_HANDLE || !registry.instance(key_of(instance), kept)) return nullptr;
    return kept.next(instance, name);
}

}

AV_LOSS_EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *version)
{
    if (version == nullptr || version->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT) return VK_ERROR_INITIALIZATION_FAILED;
    if (version->loaderLayerInterfaceVersion > 2u) version->loaderLayerInterfaceVersion = 2u;
    version->pfnGetInstanceProcAddr = &get_instance_proc_addr;
    version->pfnGetDeviceProcAddr = &get_device_proc_addr;
    version->pfnGetPhysicalDeviceProcAddr = nullptr;
    return VK_SUCCESS;
}
