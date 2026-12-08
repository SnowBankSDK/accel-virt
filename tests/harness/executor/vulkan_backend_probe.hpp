#ifndef AV_VULKAN_BACKEND_PROBE_HPP
#define AV_VULKAN_BACKEND_PROBE_HPP

#include "executor/host_object_registry.hpp"
#include "executor/vulkan/vulkan_backend.hpp"

#include "core/support/status.hpp"

#include <stdint.h>

namespace av {

class GuestDevice;
class PollClock;
class WireArena;
class WireReader;
class WireWriter;

struct VulkanBackendProbe {
    explicit VulkanBackendProbe(VulkanBackend &target);

    [[nodiscard]] bool run_through(vkproto::ServerDispatch &driver, uint32_t command_id,
                                   WireReader &payload, WireWriter &reply, WireArena &arena);
    const HostObjectRegistry<uint64_t, VulkanObjectKind, uint64_t> &handles() const;
    uint32_t              imports_held() const;
    uint32_t              dedicated_images() const;
    void                    learn_types(VkPhysicalDevice physical);
    const GuestMemoryTypes &types() const;
    void                    show_types(const VkPhysicalDeviceMemoryProperties &host, uint32_t backed);
    GuestDevice            *importer(uint64_t device);
    void                    enable_placement(VkDevice device);
    void                    begin_frame(bool recording);
    [[nodiscard]] Status    add_layout(uint64_t made, uint64_t device, const VkDescriptorSetLayoutCreateInfo &create);
    [[nodiscard]] Status    add_set(uint64_t set, uint64_t layout, uint32_t variable = 0u);
    [[nodiscard]] Status    add_pipeline(uint64_t made, uint64_t device, uint64_t layout);
    [[nodiscard]] Status    add_template(uint64_t made, uint64_t device, uint64_t layout,
                                         const VkDescriptorUpdateTemplateEntry *entries, uint32_t count);
    [[nodiscard]] bool      template_named(VkDescriptorUpdateTemplate made, const void *data, uint64_t set,
                                           uint64_t device);
    [[nodiscard]] bool      template_pushed(VkDescriptorUpdateTemplate made, const void *data, uint64_t pipeline,
                                            uint32_t set);
    const VulkanSetLayouts &layouts() const;
    VulkanGuard            &guard();
    VulkanParkedSubmits    &parked();
    VulkanHostWaits        &host_waits();
    VulkanAddresses        &addresses();
    ImageSubresources      &subresources();
    const BoundDescriptorBuffers &bound_buffers() const;
    void                    use_clock(const PollClock &clock);
    [[nodiscard]] Status    open_device(uint64_t physical, uint64_t device, const VkQueueFamilyProperties *offered,
                                        uint32_t count);
    [[nodiscard]] Status    queue_on(uint64_t queue, uint64_t device, uint32_t family);
    [[nodiscard]] Status    pool_on(uint64_t pool, uint64_t device, uint32_t family);
    // The device served as vkCreateDevice serves one, its extension commands resolved through it and holding the
    // given host slots; its memory table stays unloaded, as the rigs naming it make no physical device behind it.
    [[nodiscard]] Status    serve_device(uint64_t device, uint32_t slots = 0u);
    uint32_t                devices_served() const;
    GuestDevice            *served(uint64_t device);
    // Every extension enabled on the device, as if its vkCreateDevice had named them all.
    void                    extend(uint64_t device);
    uint64_t                carried_handle() const;
    GuestDevice            *carried_device() const;
    // vkCreateDevice's last step for a host device made with the extension names made_with holds.
    [[nodiscard]] VkResult  serve_made(VkPhysicalDevice physical, const VkDeviceCreateInfo &guest,
                                       const VkDeviceCreateInfo &made_with, VkDevice device, uint32_t slots);

    VulkanBackend &backend;
};

}

#endif
