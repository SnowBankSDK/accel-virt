#include "harness/executor/vulkan_backend_probe.hpp"

#include "executor/import_table.hpp"
#include "proto/vulkan/descriptor_template_layout.hpp"
#include "proto/generated/vulkan/vk_dispatch_server.h"

namespace av {

VulkanBackendProbe::VulkanBackendProbe(VulkanBackend &target) : backend(target) {}

bool VulkanBackendProbe::run_through(vkproto::ServerDispatch &driver, uint32_t command_id,
                                     WireReader &payload, WireWriter &reply, WireArena &arena)
{
    backend.begin_command();
    const bool decoded = vkproto::dispatch_command(driver, command_id, payload, reply, arena);
    backend.parent_ = 0u;
    if (decoded) backend.ran_++;
    return decoded;
}

const HostObjectRegistry<uint64_t, VulkanObjectKind, uint64_t> &VulkanBackendProbe::handles() const { return backend.handles_; }

uint32_t VulkanBackendProbe::imports_held() const { return backend.imports_ != nullptr ? backend.imports_->count() : 0u; }

uint32_t VulkanBackendProbe::dedicated_images() const { return backend.dedicated_.dedicated(); }

void VulkanBackendProbe::learn_types(VkPhysicalDevice physical) { backend.learn_types(physical); }

const GuestMemoryTypes &VulkanBackendProbe::types() const { return backend.types_; }

void VulkanBackendProbe::show_types(const VkPhysicalDeviceMemoryProperties &host, uint32_t backed)
{
    backend.types_.learn(host, backed);
    backend.types_learnt_ = true;
}

void VulkanBackendProbe::enable_placement(VkDevice device)
{
    GuestDevice *const made = backend.device_of(reinterpret_cast<uint64_t>(device));
    if (made != nullptr) made->enable_placement(true);
}

GuestDevice *VulkanBackendProbe::importer(uint64_t device) { return backend.importer_of(device); }

void VulkanBackendProbe::begin_frame(bool recording)
{
    backend.guard_.begin_frame(recording);
    backend.begin_command();
}

Status VulkanBackendProbe::add_layout(uint64_t made, uint64_t device, const VkDescriptorSetLayoutCreateInfo &create)
{
    VulkanSetLayout *layout = nullptr;
    const Status     prepared = backend.layouts_.prepare(device, create, layout);
    if (prepared != Status::ok) return prepared;
    return backend.layouts_.take_layout(made, layout);
}

Status VulkanBackendProbe::add_set(uint64_t set, uint64_t layout, uint32_t variable)
{
    const VulkanSetLayout *const named = backend.layouts_.layout(layout);
    return named != nullptr ? backend.layouts_.take_set(set, *named, variable) : Status::not_found;
}

Status VulkanBackendProbe::add_pipeline(uint64_t made, uint64_t device, uint64_t layout)
{
    const VkDescriptorSetLayout set = reinterpret_cast<VkDescriptorSetLayout>(layout);
    return backend.layouts_.take_pipeline(made, device, &set, 1u);
}

Status VulkanBackendProbe::add_template(uint64_t made, uint64_t device, uint64_t layout,
                                        const VkDescriptorUpdateTemplateEntry *entries, uint32_t count)
{
    const VulkanSetLayout *const named = backend.layouts_.layout(layout);
    if (named == nullptr) return Status::not_found;
    for (uint32_t index = 0u; index < count; index++)
        if (!named->admits(entries[index], named->most_variable())) return Status::invalid_parameter;
    DescriptorTemplateLayout measure;
    const Status measured = measure.take(entries, count);
    if (measured != Status::ok) return measured;
    const Status taken = backend.templates_.take(made, device, entries, count);
    if (taken != Status::ok) return taken;
    const Status used = backend.layouts_.take_template(made, *named);
    if (used != Status::ok) return used;
    backend.made_through(device);
    backend.keep(made, VulkanObjectKind::descriptor_template, measure.bytes());
    return Status::ok;
}

bool VulkanBackendProbe::template_named(VkDescriptorUpdateTemplate made, const void *data, uint64_t set,
                                        uint64_t device)
{
    return backend.template_named(made, data, set, device, nullptr);
}

bool VulkanBackendProbe::template_pushed(VkDescriptorUpdateTemplate made, const void *data, uint64_t pipeline,
                                         uint32_t set)
{
    const VulkanSetLayout *const pushed = backend.push_layout(reinterpret_cast<VkPipelineLayout>(pipeline), set, nullptr);
    return pushed != nullptr && backend.template_named(made, data, 0u, 0u, pushed);
}

const VulkanSetLayouts &VulkanBackendProbe::layouts() const { return backend.layouts_; }

VulkanGuard &VulkanBackendProbe::guard() { return backend.guard_; }

}

namespace av {

VulkanParkedSubmits &VulkanBackendProbe::parked() { return backend.parked_; }

VulkanHostWaits &VulkanBackendProbe::host_waits() { return backend.host_waits_; }

VulkanAddresses &VulkanBackendProbe::addresses() { return backend.addresses_; }

ImageSubresources &VulkanBackendProbe::subresources() { return backend.subresources_; }

const BoundDescriptorBuffers &VulkanBackendProbe::bound_buffers() const { return backend.bound_buffers_; }

void VulkanBackendProbe::use_clock(const PollClock &clock) { backend.parked_.clock_from(clock); }

// A device a rig names without vkCreateDevice, created with every queue each family its physical device offers has.
Status VulkanBackendProbe::open_device(uint64_t physical, uint64_t device, const VkQueueFamilyProperties *offered,
                                       uint32_t count)
{
    const Status learnt = backend.families_.learn(physical, offered, count);
    if (learnt != Status::ok) return learnt;
    VkDeviceQueueCreateInfo queues[VulkanQueueFamilies::most_families] = {};
    VkDeviceCreateInfo      create = {};
    create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    create.pQueueCreateInfos = queues;
    for (uint32_t family = 0u; family < count && family < VulkanQueueFamilies::most_families; family++) {
        if (offered[family].queueCount == 0u) continue;
        VkDeviceQueueCreateInfo &named = queues[create.queueCreateInfoCount++];
        named.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        named.queueFamilyIndex = family;
        named.queueCount = offered[family].queueCount;
    }
    return backend.families_.open(device, physical, create);
}

Status VulkanBackendProbe::queue_on(uint64_t queue, uint64_t device, uint32_t family)
{
    return backend.families_.queue_made(queue, device, family);
}

Status VulkanBackendProbe::pool_on(uint64_t pool, uint64_t device, uint32_t family)
{
    return backend.families_.record(pool, device, family);
}

Status VulkanBackendProbe::serve_device(uint64_t device, uint32_t slots)
{
    GuestDevice *made = nullptr;
    const Status created = backend.devices_.create(made);
    if (created != Status::ok) return created;
    made->hold_slots(slots);
    made->open(reinterpret_cast<VkDevice>(device));
    return Status::ok;
}

uint32_t VulkanBackendProbe::devices_served() const { return backend.devices_.live(); }

GuestDevice *VulkanBackendProbe::served(uint64_t device) { return backend.device_of(device); }

void VulkanBackendProbe::extend(uint64_t device)
{
    uint64_t *const enabled = backend.handles_.find(device, VulkanObjectKind::device);
    if (enabled != nullptr) *enabled = ~uint64_t{0};
}

uint64_t VulkanBackendProbe::carried_handle() const { return backend.entry_owner_.handle_; }

GuestDevice *VulkanBackendProbe::carried_device() const { return backend.entry_owner_.device_; }

VkResult VulkanBackendProbe::serve_made(VkPhysicalDevice physical, const VkDeviceCreateInfo &guest,
                                        const VkDeviceCreateInfo &made_with, VkDevice device, uint32_t slots)
{
    return backend.serve(physical, guest, made_with, device, slots);
}

}
