#include "executor/shim/compositor_memory.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/exported_memory.hpp"
#include "executor/owned_fd.hpp"
#include "executor/shim/compositor_device.hpp"

#include <sys/mman.h>
#include <vulkan/vulkan.h>

namespace av {

CompositorMemory::CompositorMemory(CompositorDevice &device) : device_(device), snoop_()
{
    AV_SCOPE("CompositorMemory::CompositorMemory");
}

void CompositorMemory::memory_properties(VkPhysicalDeviceMemoryProperties &answer)
{
    AV_SCOPE("CompositorMemory::memory_properties");
    answer = VkPhysicalDeviceMemoryProperties{};
    if (device_.opened()) device_.table().memory_properties(answer);
}

bool CompositorMemory::exportable(uint32_t type)
{
    AV_SCOPE("CompositorMemory::exportable");
    ExportedMemory probe;
    if (allocate(type, probe_bytes, probe) != Status::ok) return false;
    void *const mapped = mmap(nullptr, probe_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, probe.fd(), 0);
    if (mapped != MAP_FAILED) munmap(mapped, probe_bytes);
    free(probe);
    return mapped != MAP_FAILED;
}

bool CompositorMemory::imports_host_visible(uint32_t type)
{
    AV_SCOPE("CompositorMemory::imports_host_visible");
    ExportedMemory probe;
    if (allocate(type, probe_bytes, probe) != Status::ok) return false;
    const VulkanDeviceTable &table = device_.table();
    const uint32_t           types = table.dma_buf_types(probe.fd());
    free(probe);
    VkPhysicalDeviceMemoryProperties memory = {};
    table.memory_properties(memory);
    for (uint32_t candidate = 0u; candidate < memory.memoryTypeCount; candidate++) {
        if (((types >> candidate) & 1u) == 0u) continue;
        if ((memory.memoryTypes[candidate].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0u) return true;
    }
    return false;
}

bool CompositorMemory::imports_alike(uint32_t type)
{
    AV_SCOPE("CompositorMemory::imports_alike");
    ExportedMemory probe;
    if (allocate(type, probe_bytes, probe) != Status::ok) return false;
    const VulkanDeviceTable &table = device_.table();
    const uint32_t           types = table.dma_buf_types(probe.fd());
    free(probe);
    VkPhysicalDeviceMemoryProperties memory = {};
    table.memory_properties(memory);
    if (type >= memory.memoryTypeCount) return false;
    for (uint32_t candidate = 0u; candidate < memory.memoryTypeCount; candidate++) {
        if (((types >> candidate) & 1u) == 0u) continue;
        if (memory.memoryTypes[candidate].propertyFlags == memory.memoryTypes[type].propertyFlags) return true;
    }
    return false;
}

bool CompositorMemory::maps_coherently(uint32_t type)
{
    AV_SCOPE("CompositorMemory::maps_coherently");
    const VulkanDeviceTable         &table = device_.table();
    VkPhysicalDeviceMemoryProperties memory = {};
    table.memory_properties(memory);
    if (type >= memory.memoryTypeCount) return false;
    const VkMemoryType kind = memory.memoryTypes[type];
    if ((kind.propertyFlags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0u) return true;
    if (table.integrated() || kind.heapIndex >= memory.memoryHeapCount) return false;
    return (memory.memoryHeaps[kind.heapIndex].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u;
}

bool CompositorMemory::maps_coherently_write_combined(uint32_t type)
{
    AV_SCOPE("CompositorMemory::maps_coherently_write_combined");
    const VulkanDeviceTable         &table = device_.table();
    VkPhysicalDeviceMemoryProperties memory = {};
    table.memory_properties(memory);
    if (type >= memory.memoryTypeCount || !table.integrated() || table.snoops_host_memory()) return false;
    return (memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) == 0u;
}

Status CompositorMemory::allocate(uint32_t type, uint64_t size, ExportedMemory &memory)
{
    AV_SCOPE("CompositorMemory::allocate");
    memory = ExportedMemory();
    const VulkanDeviceTable &table = device_.table();
    VkDeviceMemory           made = VK_NULL_HANDLE;
    if (!device_.opened() || !table.allocate_exportable(size, type, made)) return Status::no_memory;
    int        fd = -1;
    const bool exported = table.dma_buf_fd(made, fd);
    OwnedFd    descriptor(fd);
    ExportedMemory mapped(reinterpret_cast<uint64_t>(made), fd, nullptr, size);
    if (!exported || map(type, mapped) != Status::ok) {
        table.free_memory(made);
        return Status::no_memory;
    }
    static_cast<void>(descriptor.take());
    memory = mapped;
    return Status::ok;
}

// Mesa maps the memory of an integrated Intel GPU write-combined once it is exported, whatever its type says, and the
// CPU then reads it some fifty times slower. Its dma-buf maps it cached, as the guest's own view of it is. On a GPU
// without snooped host memory that holds for every type: HostMemorySource hands none out before it is made snooped.
bool CompositorMemory::maps_exports_uncached(uint32_t type) const
{
    AV_SCOPE("CompositorMemory::maps_exports_uncached");
    const VulkanDeviceTable         &table = device_.table();
    VkPhysicalDeviceMemoryProperties memory = {};
    table.memory_properties(memory);
    if (!table.integrated() || type >= memory.memoryTypeCount) return false;
    return !table.snoops_host_memory() ||
           (memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0u;
}

Status CompositorMemory::map(uint32_t type, ExportedMemory &memory) const
{
    AV_SCOPE("CompositorMemory::map");
    if (maps_exports_uncached(type)) {
        void *const mapped = mmap(nullptr, memory.size(), PROT_READ | PROT_WRITE, MAP_SHARED, memory.fd(), 0);
        if (mapped == MAP_FAILED) return Status::no_memory;
        memory.map_descriptor_at(static_cast<uint8_t *>(mapped));
        return Status::ok;
    }
    void *pointer = nullptr;
    if (!device_.table().map_memory(reinterpret_cast<VkDeviceMemory>(memory.handle()), pointer)) return Status::no_memory;
    memory = ExportedMemory(memory.handle(), memory.fd(), static_cast<uint8_t *>(pointer), memory.size());
    return Status::ok;
}

Status CompositorMemory::snoop(int fd)
{
    AV_SCOPE("CompositorMemory::snoop");
    return snoop_.snoop(device_.table().render_minor(), fd);
}

void CompositorMemory::free(const ExportedMemory &memory)
{
    AV_SCOPE("CompositorMemory::free");
    if (!memory.made()) return;
    OwnedFd exported(memory.fd());
    if (memory.descriptor_mapping() != nullptr) munmap(memory.descriptor_mapping(), memory.size());
    device_.table().free_memory(reinterpret_cast<VkDeviceMemory>(memory.handle()));
}

}
