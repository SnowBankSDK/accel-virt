#include "executor/vulkan/vulkan_backend.hpp"

#include "core/log/log_line.hpp"
#include "executor/vulkan/low_priority_queues.hpp"
#include "executor/vulkan/vulkan_robust_access.hpp"
#include "executor/vulkan/vulkan_timeline_feature.hpp"
#include "executor/source_memory.hpp"
#include "executor/host_memory_source.hpp"
#include "executor/sharing/shared_image_shape.hpp"
#include "executor/sharing/shared_payload.hpp"

#include "core/log/driver_log.hpp"
#include "core/support/untestable.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/host_lifecycle_gate.hpp"
#include "proto/submission/blob_role.hpp"
#include "device/abi/av_executor.h"
#include "executor/host_gpu.hpp"
#include "executor/import_table.hpp"
#include "executor/owned_fd.hpp"
#include "proto/vulkan/descriptor_template_layout.hpp"
#include "proto/generated/vulkan/vk_command_extensions.h"
#include "proto/generated/vulkan/vk_command_names.h"
#include "proto/generated/vulkan/vk_dispatch_server.h"
#include "proto/generated/vulkan/vk_protocol_ids.h"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

namespace av {

namespace {
constexpr VulkanObjectKind release_order[] = {VulkanObjectKind::device, VulkanObjectKind::instance};

constexpr VulkanObjectKind object_kind(vkproto::HandleKind kind)
{
    switch (kind) {
    case vkproto::HandleKind::instance: return VulkanObjectKind::instance;
    case vkproto::HandleKind::physical_device: return VulkanObjectKind::physical_device;
    case vkproto::HandleKind::device: return VulkanObjectKind::device;
    case vkproto::HandleKind::queue: return VulkanObjectKind::queue;
    case vkproto::HandleKind::command_buffer: return VulkanObjectKind::command_buffer;
    default:
        return static_cast<VulkanObjectKind>(static_cast<uint8_t>(VulkanObjectKind::plain) +
                                             static_cast<uint8_t>(kind));
    }
}

constexpr bool dispatchable(vkproto::HandleKind kind)
{
    return object_kind(kind) < VulkanObjectKind::external_image;
}

bool held_as(VulkanObjectKind held, vkproto::HandleKind kind)
{
    AV_SCOPE("held_as");
    if (held == object_kind(kind)) return true;
    switch (kind) {
    case vkproto::HandleKind::command_buffer: return held == VulkanObjectKind::secondary_command_buffer;
    case vkproto::HandleKind::image: return held == VulkanObjectKind::external_image;
    case vkproto::HandleKind::descriptor_update_template: return held == VulkanObjectKind::descriptor_template;
    default: return false;
    }
}

template <typename Slot>
uint64_t extension_mask(const char *const *names, uint32_t count, Slot slot_of)
{
    AV_SCOPE("extension_mask");
    uint64_t mask = 0u;
    for (uint32_t i = 0; names != nullptr && i < count; ++i) {
        if (names[i] == nullptr) continue;
        const uint16_t slot = slot_of(names[i]);
        if (slot != vkproto::kNoExtensionSlot) mask |= uint64_t{1} << slot;
    }
    return mask;
}

constexpr const char *const withheld_extensions[] = {"VK_EXT_device_generated_commands"};

bool names_withheld(const char *const *names, uint32_t count)
{
    AV_SCOPE("names_withheld");
    for (uint32_t index = 0u; names != nullptr && index < count; index++)
        for (const char *const withheld : withheld_extensions)
            if (names[index] != nullptr && __builtin_strcmp(names[index], withheld) == 0) return true;
    return false;
}

bool enables(const VkDeviceCreateInfo *create, const char *name)
{
    AV_SCOPE("enables");
    for (uint32_t at = 0u; at < create->enabledExtensionCount; at++) {
        const char *enabled = create->ppEnabledExtensionNames[at];
        uint32_t    index = 0u;
        while (enabled[index] != '\0' && enabled[index] == name[index]) index++;
        if (enabled[index] == name[index]) return true;
    }
    return false;
}

bool enables_every(const VkDeviceCreateInfo &made_with, const VkDeviceCreateInfo &guest)
{
    AV_SCOPE("enables_every");
    for (uint32_t at = 0u; at < guest.enabledExtensionCount; at++)
        if (!enables(&made_with, guest.ppEnabledExtensionNames[at])) return false;
    return true;
}

// The extension names of a create info, the only part of it that outlives the create that used it.
VkDeviceCreateInfo extensions_of(const VkDeviceCreateInfo &create)
{
    AV_SCOPE("extensions_of");
    VkDeviceCreateInfo names = {};
    names.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    names.enabledExtensionCount = create.enabledExtensionCount;
    names.ppEnabledExtensionNames = create.ppEnabledExtensionNames;
    return names;
}

}

VulkanBackend::VulkanBackend(DriverLog &lines) : VulkanBackend(heap_, lines)
{
    AV_SCOPE("VulkanBackend::VulkanBackend");
}

VulkanBackend::VulkanBackend(BlockSource &blocks, DriverLog &lines)
    : heap_(), blocks_(blocks), gpu_(nullptr), source_(nullptr), listed_(), extensions_(blocks, Pool::paged),
      application_(), driver_{}, alone_{}, devices_(blocks), lifecycle_(nullptr),
      handles_(blocks), buffer_device_(), entry_owner_(), imports_(nullptr), types_(), types_learnt_(false), timing_(lines),
      templates_(blocks), layouts_(blocks), families_(blocks), host_waits_(blocks), park_clock_(), parked_(blocks, *this, park_clock_), frame_(nullptr, 0u),
      frame_command_(0u), framed_(false), replaying_(false), last_submit_(VK_SUCCESS), lines_(lines), fence_watch_(), spirv_(), issued_(), addresses_(blocks), copies_(blocks), vram_(blocks), bindable_(blocks), allocation_refusals_(), dedicated_(blocks), progress_(blocks),
      timeline_submit_(blocks), fence_targets_(blocks), timeline_waits_(blocks), guard_(blocks, *this, progress_), robust_(), parent_(0u), created_extensions_(0u), ran_(0u), lost_(false), devices_leaked_(false)
{
    AV_SCOPE("VulkanBackend::VulkanBackend");
}

void VulkanBackend::initialize(const HostGpu &gpu, HostMemorySource *source, ImportTable &imports)
{
    AV_SCOPE("VulkanBackend::initialize");
    gpu_ = &gpu;
    source_ = source;
    imports_ = &imports;
}

void VulkanBackend::use_vram(ByteLedger *vram, ByteLedger *host)
{
    AV_SCOPE("VulkanBackend::use_vram");
    vram_.bind(vram, host);
}

void VulkanBackend::stage_mapped_memory(bool staged)
{
    AV_SCOPE("VulkanBackend::stage_mapped_memory");
    vram_.stage_mapped(staged);
}

void VulkanBackend::gate_lifecycle(HostLifecycleGate *gate)
{
    AV_SCOPE("VulkanBackend::gate_lifecycle");
    lifecycle_ = gate;
}

// An instance loads the driver of every GPU of the host, and NVIDIA's keeps every submission of the process waiting for
// milliseconds while one is made: a guest program that never uses that GPU is not to hold up those that do.
void VulkanBackend::load_only(PFN_vkGetInstanceProcAddr driver)
{
    AV_SCOPE("VulkanBackend::load_only");
    driver_.sType = VK_STRUCTURE_TYPE_DIRECT_DRIVER_LOADING_INFO_LUNARG;
    driver_.pfnGetInstanceProcAddr = driver;
}

VkPhysicalDevice VulkanBackend::bound_device(VkInstance instance)
{
    AV_SCOPE("VulkanBackend::bound_device");
    return gpu_ != nullptr ? listed_.find(instance, *gpu_) : VK_NULL_HANDLE;
}

VkResult VulkanBackend::on_vkEnumeratePhysicalDevices(VkInstance instance, uint32_t *pPhysicalDeviceCount,
                                                      VkPhysicalDevice *pPhysicalDevices)
{
    AV_SCOPE("VulkanBackend::on_vkEnumeratePhysicalDevices");
    const VkPhysicalDevice bound = bound_device(instance);
    const uint32_t         available = bound != VK_NULL_HANDLE ? 1u : 0u;
    if (pPhysicalDevices == nullptr) {
        *pPhysicalDeviceCount = available;
        return VK_SUCCESS;
    }
    if (*pPhysicalDeviceCount < available) return VK_INCOMPLETE;
    *pPhysicalDeviceCount = available;
    if (available != 0u) pPhysicalDevices[0] = bound;
    return VK_SUCCESS;
}

VkResult VulkanBackend::on_vkEnumeratePhysicalDeviceGroups(VkInstance instance, uint32_t *pPhysicalDeviceGroupCount,
                                                           VkPhysicalDeviceGroupProperties *pPhysicalDeviceGroupProperties)
{
    AV_SCOPE("VulkanBackend::on_vkEnumeratePhysicalDeviceGroups");
    const VkPhysicalDevice bound = bound_device(instance);
    const uint32_t         available = bound != VK_NULL_HANDLE ? 1u : 0u;
    if (pPhysicalDeviceGroupProperties == nullptr) {
        *pPhysicalDeviceGroupCount = available;
        return VK_SUCCESS;
    }
    if (*pPhysicalDeviceGroupCount < available) return VK_INCOMPLETE;
    *pPhysicalDeviceGroupCount = available;
    if (available == 0u) return VK_SUCCESS;
    pPhysicalDeviceGroupProperties[0].physicalDeviceCount = 1u;
    pPhysicalDeviceGroupProperties[0].physicalDevices[0] = bound;
    pPhysicalDeviceGroupProperties[0].subsetAllocation = VK_FALSE;
    return VK_SUCCESS;
}

VkResult VulkanBackend::on_vkEnumeratePhysicalDeviceGroupsKHR(VkInstance instance, uint32_t *pPhysicalDeviceGroupCount,
                                                              VkPhysicalDeviceGroupProperties *pPhysicalDeviceGroupProperties)
{
    AV_SCOPE("VulkanBackend::on_vkEnumeratePhysicalDeviceGroupsKHR");
    return on_vkEnumeratePhysicalDeviceGroups(instance, pPhysicalDeviceGroupCount, pPhysicalDeviceGroupProperties);
}

bool VulkanBackend::room_for(uint64_t handles)
{
    AV_SCOPE("VulkanBackend::room_for");
    return handles_.make_room(handles) == Status::ok;
}

void VulkanBackend::made(vkproto::HandleKind kind, uint64_t handle)
{
    AV_SCOPE("VulkanBackend::made");
    const bool extended = kind == vkproto::HandleKind::instance || kind == vkproto::HandleKind::device;
    keep(handle, object_kind(kind),
         kind == vkproto::HandleKind::command_buffer ? families_.flags_of(parent_) : extended ? created_extensions_ : 0u);
    if (extended) created_extensions_ = 0u;
}

bool VulkanBackend::handle_for(vkproto::HandleKind kind, uint64_t wire, uint64_t &handle) const
{
    AV_SCOPE("VulkanBackend::handle_for");
    if (!names(kind, wire)) return false;
    const VulkanGuard::Needs needs = guard_.needs(kind, wire);
    if (needs.reference_) {
        const uint64_t device = needs.device_ ? device_of_buffer(wire) : 0u;
        const uint64_t parent = needs.parent_ ? handles_.parent_of(wire) : 0u;
        if (!guard_.reference(kind, wire, parent, device)) return false;
    }
    handle = wire;
    return true;
}

bool VulkanBackend::names(vkproto::HandleKind kind, uint64_t wire) const
{
    AV_SCOPE("VulkanBackend::names");
    if (wire == 0u) return !dispatchable(kind);
    VulkanObjectKind held = VulkanObjectKind::plain;
    if (handles_.find_any(wire, held) == nullptr || !held_as(held, kind)) return false;
    const uint64_t device = owning_device(wire);
    if (device == 0u) return true;
    if (frame_device_ == 0u) frame_device_ = device;
    return device == frame_device_;
}

bool VulkanBackend::holds_as(uint64_t wire, vkproto::HandleKind kind) const
{
    AV_SCOPE("VulkanBackend::holds_as");
    VulkanObjectKind held = VulkanObjectKind::plain;
    return wire != 0u && handles_.find_any(wire, held) != nullptr && held_as(held, kind);
}

void VulkanBackend::begin_command()
{
    AV_SCOPE("VulkanBackend::begin_command");
    frame_device_ = 0u;
}

void VulkanBackend::keep(uint64_t raw, VulkanObjectKind kind, uint64_t bytes)
{
    AV_SCOPE("VulkanBackend::keep");
    if (raw == 0u || handles_.holds(raw)) return;
    buffer_device_ = BufferDevice{};
    if (handles_.remember(raw, kind, parent_, bytes) != Status::ok) {
        AV_UNTESTABLE("room for every handle a reply carries is made before the driver is called");
    }
}

void VulkanBackend::keep_with(vkproto::HandleKind kind, uint64_t raw, uint64_t detail)
{
    AV_SCOPE("VulkanBackend::keep_with");
    keep(raw, object_kind(kind), detail);
}

bool VulkanBackend::held_with(vkproto::HandleKind kind, uint64_t raw, uint64_t detail) const
{
    AV_SCOPE("VulkanBackend::held_with");
    const uint64_t *const held = handles_.find(raw, object_kind(kind));
    return held != nullptr && *held == detail;
}

bool VulkanBackend::pipeline_is(VkPipeline pipeline, VulkanPipelineKind kind) const
{
    AV_SCOPE("VulkanBackend::pipeline_is");
    const uint64_t *const held =
        handles_.find(reinterpret_cast<uint64_t>(pipeline), object_kind(vkproto::HandleKind::pipeline));
    return kind != VulkanPipelineKind::none && held != nullptr &&
           (*held & pipeline_kind_mask) == static_cast<uint64_t>(kind);
}

VkShaderStageFlags VulkanBackend::stages_of(vkproto::HandleKind kind, uint64_t raw) const
{
    AV_SCOPE("VulkanBackend::stages_of");
    const uint64_t *const held = handles_.find(raw, object_kind(kind));
    return held != nullptr ? static_cast<VkShaderStageFlags>(*held >> pipeline_stages_shift) : 0u;
}

void VulkanBackend::made_through(uint64_t parent)
{
    AV_SCOPE("VulkanBackend::made_through");
    parent_ = parent;
}

void VulkanBackend::forget_sets(uint64_t pool)
{
    AV_SCOPE("VulkanBackend::forget_sets");
    handles_.for_each_child(pool, [this](uint64_t child) {
        dynamic_ranges_.forget(child);
        layouts_.forget(child);
    });
}

void VulkanBackend::ended(uint64_t raw)
{
    AV_SCOPE("VulkanBackend::ended");
    if (share_held(raw)) return;
    forget_sets(raw);
    copies_.forget(raw);
    sparse_.forget(raw);
    addresses_.forget_buffer(raw);
    addresses_.forget_structure(raw);
    templates_.forget(raw);
    layouts_.forget(raw);
    push_constants_.forget(raw);
    query_pools_.forget(raw);
    groups_.forget(raw);
    subresources_.forget(raw);
    passes_.forget(raw);
    dynamic_ranges_.forget(raw);
    handles_.forget(raw);
    buffer_device_ = BufferDevice{};
}

void VulkanBackend::children_ended(uint64_t raw)
{
    AV_SCOPE("VulkanBackend::children_ended");
    forget_sets(raw);
    handles_.forget_children(raw);
    buffer_device_ = BufferDevice{};
}

bool VulkanBackend::knows_handle(uint64_t raw) const
{
    AV_SCOPE("VulkanBackend::knows_handle");
    return raw == 0u || handles_.holds(raw);
}

bool VulkanBackend::knows_handle(uint64_t raw, VulkanObjectKind kind) const
{
    AV_SCOPE("VulkanBackend::knows_handle");
    return handles_.find(raw, kind) != nullptr;
}

Status VulkanBackend::enable_identity(VkInstanceCreateInfo &create)
{
    AV_SCOPE("VulkanBackend::enable_identity");
    const Status taken = extensions_.take(create.ppEnabledExtensionNames, create.enabledExtensionCount, 2u);
    if (taken == Status::invalid_parameter) return Status::ok;
    if (taken != Status::ok) return taken;
    static_cast<void>(extensions_.add(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME));
    if (driver_.pfnGetInstanceProcAddr != nullptr) {
        static_cast<void>(extensions_.add(VK_LUNARG_DIRECT_DRIVER_LOADING_EXTENSION_NAME));
        alone_.sType = VK_STRUCTURE_TYPE_DIRECT_DRIVER_LOADING_LIST_LUNARG;
        alone_.pNext = create.pNext;
        alone_.mode = VK_DIRECT_DRIVER_LOADING_MODE_EXCLUSIVE_LUNARG;
        alone_.driverCount = 1u;
        alone_.pDrivers = &driver_;
        create.pNext = &alone_;
    }
    create.ppEnabledExtensionNames = extensions_.names();
    create.enabledExtensionCount = extensions_.count();
    return Status::ok;
}

void VulkanBackend::adopt_host_version(VkInstanceCreateInfo &create)
{
    AV_SCOPE("VulkanBackend::adopt_host_version");
    uint32_t host_version = lowest_api_version;
    if (::vkEnumerateInstanceVersion(&host_version) != VK_SUCCESS) return;
    application_ = create.pApplicationInfo != nullptr ? *create.pApplicationInfo : VkApplicationInfo{};
    application_.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    if (application_.apiVersion >= host_version) return;
    application_.apiVersion = host_version;
    create.pApplicationInfo = &application_;
}

Status VulkanBackend::enable_memory_import(VkDeviceCreateInfo &create, uint32_t &importing,
                                           const char *priority_extension)
{
    AV_SCOPE("VulkanBackend::enable_memory_import");
    constexpr uint32_t added = 5u;
    importing = create.enabledExtensionCount;
    const Status taken = extensions_.take(create.ppEnabledExtensionNames, create.enabledExtensionCount, added);
    if (taken == Status::invalid_parameter) return Status::ok;
    if (taken != Status::ok) return taken;
    static_cast<void>(extensions_.add(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME));
    static_cast<void>(extensions_.add(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME));
    static_cast<void>(extensions_.add(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME));
    if (priority_extension != nullptr) static_cast<void>(extensions_.add(priority_extension));
    importing = extensions_.count();
    static_cast<void>(extensions_.add(VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME));
    create.ppEnabledExtensionNames = extensions_.names();
    create.enabledExtensionCount = extensions_.count();
    return Status::ok;
}

VkResult VulkanBackend::on_vkCreateInstance(const VkInstanceCreateInfo *pCreateInfo,
                                            const VkAllocationCallbacks *, VkInstance *pInstance)
{
    AV_SCOPE("VulkanBackend::on_vkCreateInstance");
    if (pCreateInfo->pApplicationInfo != nullptr && pCreateInfo->pApplicationInfo->apiVersion != 0u &&
        pCreateInfo->pApplicationInfo->apiVersion < lowest_api_version)
        return VK_ERROR_INCOMPATIBLE_DRIVER;
    created_extensions_ = extension_mask(pCreateInfo->ppEnabledExtensionNames, pCreateInfo->enabledExtensionCount,
                                         [](const char *name) { return vkproto::instance_extension_slot(name); });
    VkInstanceCreateInfo create = *pCreateInfo;
    if (enable_identity(create) != Status::ok) return VK_ERROR_OUT_OF_HOST_MEMORY;
    adopt_host_version(create);
    return RealVulkanDispatch::on_vkCreateInstance(&create, nullptr, pInstance);
}

VkResult VulkanBackend::on_vkCreateDescriptorUpdateTemplate(VkDevice device,
                                                            const VkDescriptorUpdateTemplateCreateInfo *pCreateInfo,
                                                            const VkAllocationCallbacks *pAllocator,
                                                            VkDescriptorUpdateTemplate *pDescriptorUpdateTemplate)
{
    AV_SCOPE("VulkanBackend::on_vkCreateDescriptorUpdateTemplate");
    DescriptorTemplateLayout layout;
    const bool pushes = pCreateInfo->templateType == VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR;
    const VulkanSetLayout *const made_for =
        pushes ? push_layout(pCreateInfo->pipelineLayout, pCreateInfo->set, nullptr)
               : layouts_.layout(reinterpret_cast<uint64_t>(pCreateInfo->descriptorSetLayout));
    bool fits = made_for != nullptr;
    for (uint32_t index = 0u; fits && index < pCreateInfo->descriptorUpdateEntryCount; index++)
        fits = made_for->admits(pCreateInfo->pDescriptorUpdateEntries[index], made_for->most_variable());
    if (!fits ||
        layout.take(pCreateInfo->pDescriptorUpdateEntries, pCreateInfo->descriptorUpdateEntryCount) != Status::ok) {
        lines_.write("a descriptor update template names entries its set layout does not hold; refused");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const VkResult result = RealVulkanDispatch::on_vkCreateDescriptorUpdateTemplate(device, pCreateInfo, pAllocator,
                                                                                    pDescriptorUpdateTemplate);
    if (result != VK_SUCCESS) return result;
    const uint64_t made = reinterpret_cast<uint64_t>(*pDescriptorUpdateTemplate);
    if (templates_.take(made, reinterpret_cast<uint64_t>(device), pCreateInfo->pDescriptorUpdateEntries,
                        pCreateInfo->descriptorUpdateEntryCount) != Status::ok ||
        layouts_.take_template(made, *made_for) != Status::ok) {
        templates_.forget(made);
        RealVulkanDispatch::on_vkDestroyDescriptorUpdateTemplate(device, *pDescriptorUpdateTemplate, nullptr);
        *pDescriptorUpdateTemplate = VK_NULL_HANDLE;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    handles_.forget(made);
    made_through(reinterpret_cast<uint64_t>(device));
    keep(made, VulkanObjectKind::descriptor_template, layout.bytes());
    return result;
}

VkResult VulkanBackend::on_vkCreateDescriptorUpdateTemplateKHR(VkDevice device,
                                                               const VkDescriptorUpdateTemplateCreateInfo *pCreateInfo,
                                                               const VkAllocationCallbacks *pAllocator,
                                                               VkDescriptorUpdateTemplate *pDescriptorUpdateTemplate)
{
    AV_SCOPE("VulkanBackend::on_vkCreateDescriptorUpdateTemplateKHR");
    return on_vkCreateDescriptorUpdateTemplate(device, pCreateInfo, pAllocator, pDescriptorUpdateTemplate);
}

bool VulkanBackend::layout_supported(VkDevice device, const VkDescriptorSetLayoutCreateInfo &create)
{
    AV_SCOPE("VulkanBackend::layout_supported");
    VkDescriptorSetLayoutSupport support = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT, nullptr, VK_FALSE};
    RealVulkanDispatch::on_vkGetDescriptorSetLayoutSupport(device, &create, &support);
    return support.supported != VK_FALSE;
}

VkResult VulkanBackend::on_vkCreateDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo *pCreateInfo,
                                                       const VkAllocationCallbacks *, VkDescriptorSetLayout *pSetLayout)
{
    AV_SCOPE("VulkanBackend::on_vkCreateDescriptorSetLayout");
    VulkanSetLayout *layout = nullptr;
    const Status     prepared = layouts_.prepare(reinterpret_cast<uint64_t>(device), *pCreateInfo, layout);
    if (prepared == Status::no_memory) return VK_ERROR_OUT_OF_HOST_MEMORY;
    if (prepared != Status::ok || !layout_supported(device, *pCreateInfo)) {
        layouts_.discard(layout);
        lines_.write("a descriptor set layout the host driver does not support or the spec forbids; refused");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const VkResult made = RealVulkanDispatch::on_vkCreateDescriptorSetLayout(device, pCreateInfo, nullptr, pSetLayout);
    if (made != VK_SUCCESS) {
        layouts_.discard(layout);
        return made;
    }
    if ((pCreateInfo->flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT) != 0u)
        layout->occupy(descriptor_footprint(device, *pSetLayout, *layout));
    if (layouts_.take_layout(reinterpret_cast<uint64_t>(*pSetLayout), layout) == Status::ok) return made;
    RealVulkanDispatch::on_vkDestroyDescriptorSetLayout(device, *pSetLayout, nullptr);
    *pSetLayout = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

uint64_t VulkanBackend::descriptor_footprint(VkDevice device, VkDescriptorSetLayout made, const VulkanSetLayout &layout)
{
    AV_SCOPE("VulkanBackend::descriptor_footprint");
    VkDeviceSize bytes = 0u;
    uint32_t     variable = 0u;
    if (layout.variable_binding(variable))
        RealVulkanDispatch::on_vkGetDescriptorSetLayoutBindingOffsetEXT(device, made, variable, &bytes);
    else
        RealVulkanDispatch::on_vkGetDescriptorSetLayoutSizeEXT(device, made, &bytes);
    return bytes;
}

// A layout is its sets and its push constant ranges, whether made as a pipeline layout or described with a shader object
// or an execution set; drivers size their set tables, dynamic offsets and uploaded constants from these numbers without
// bounds (radv_shader_stage_init, radv_flush_constants), so each description is held to the device's limits.
VkResult VulkanBackend::layout_verdict(VkDevice device, const VkPipelineLayoutCreateInfo &create)
{
    AV_SCOPE("VulkanBackend::layout_verdict");
    learn_limits(reinterpret_cast<uint64_t>(device));
    uint64_t uniforms = 0u;
    uint64_t storage = 0u;
    if (layouts_.dynamic_totals(create, uniforms, storage) &&
        state_bounds_.pipeline_layout(create.setLayoutCount, uniforms, storage) &&
        push_constants_.fits(create.pPushConstantRanges, create.pushConstantRangeCount))
        return VK_SUCCESS;
    lines_.write("a layout holds more sets, dynamic buffers or push constants than the device binds; refused");
    return VK_ERROR_INITIALIZATION_FAILED;
}

VkResult VulkanBackend::on_vkCreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo *pCreateInfo,
                                                  const VkAllocationCallbacks *, VkPipelineLayout *pPipelineLayout)
{
    AV_SCOPE("VulkanBackend::on_vkCreatePipelineLayout");
    const VkResult admitted = layout_verdict(device, *pCreateInfo);
    if (admitted != VK_SUCCESS) {
        *pPipelineLayout = VK_NULL_HANDLE;
        return admitted;
    }
    const VkResult made = RealVulkanDispatch::on_vkCreatePipelineLayout(device, pCreateInfo, nullptr, pPipelineLayout);
    if (made != VK_SUCCESS || (layouts_.take_pipeline(reinterpret_cast<uint64_t>(*pPipelineLayout), reinterpret_cast<uint64_t>(device),
                                                      pCreateInfo->pSetLayouts, pCreateInfo->setLayoutCount) == Status::ok &&
                               push_constants_.take(reinterpret_cast<uint64_t>(*pPipelineLayout), reinterpret_cast<uint64_t>(device),
                                                    pCreateInfo->pPushConstantRanges, pCreateInfo->pushConstantRangeCount) == Status::ok))
        return made;
    layouts_.forget(reinterpret_cast<uint64_t>(*pPipelineLayout));
    RealVulkanDispatch::on_vkDestroyPipelineLayout(device, *pPipelineLayout, nullptr);
    *pPipelineLayout = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

bool VulkanBackend::image_copy_bytes(VkImage image, const VkImageSubresourceLayers &layers, VkExtent3D extent,
                                     uint32_t row_length, uint32_t image_height, uint64_t &bytes) const
{
    AV_SCOPE("VulkanBackend::image_copy_bytes");
    return copies_.bytes(reinterpret_cast<uint64_t>(image), layers, extent, row_length, image_height, bytes);
}

uint64_t VulkanBackend::template_bytes(VkDescriptorUpdateTemplate made) const
{
    AV_SCOPE("VulkanBackend::template_bytes");
    const uint64_t *const bytes =
        handles_.find(reinterpret_cast<uint64_t>(made), VulkanObjectKind::descriptor_template);
    return bytes != nullptr ? *bytes : 0u;
}

bool VulkanBackend::knows(uint32_t command_id) const
{
    AV_SCOPE("VulkanBackend::knows");
    return vkproto::knows_command(command_id);
}

bool VulkanBackend::run(uint32_t command_id, WireReader &payload, WireWriter &reply,
                        WireArena &arena)
{
    AV_SCOPE("VulkanBackend::run");
    const char *const name = vkproto::cmd_id_to_string(command_id);
    const bool        recording = name[0] == 'v' && name[1] == 'k' && name[2] == 'C' && name[3] == 'm' && name[4] == 'd';
    if (recording && !queue_admits(command_id, payload)) {
        lines_.note_hex("a command its command buffer's queue family cannot record, id", command_id, 8u);
        lost_ = true;
        return true;
    }
    if (command_refused(command_id)) {
        lines_.note_hex("a command that hands the host driver a guest pointer or a captured address, id", command_id, 8u);
        lost_ = true;
        return true;
    }
    EntryOwner owner = {};
    if (!extension_admits(command_id, payload, owner)) {
        lines_.note_hex("a command whose extension its device or instance did not enable, id", command_id, 8u);
        lost_ = true;
        return true;
    }
    if (!recording) parked_.service();
    if (lost_) return true;
    guard_.begin_frame(recording);
    if (!recording) guard_.reap();
    frame_ = payload;
    frame_command_ = command_id;
    framed_ = true;
    begin_command();
    entry_owner_ = owner;
    const bool decoded = vkproto::dispatch_command(*this, command_id, payload, reply, arena);
    entry_owner_ = EntryOwner{};
    framed_ = false;
    parent_ = 0u;
    if (!decoded) return false;
    ran_++;
    return true;
}

bool VulkanBackend::queue_admits(uint32_t command_id, const WireReader &payload) const
{
    AV_SCOPE("VulkanBackend::queue_admits");
    const uint32_t queues = vkproto::command_queues(command_id);
    if (queues == 0u) return true;
    WireReader peek = payload;
    uint64_t   buffer = 0u;
    if (!peek.read_pod(buffer)) return true;
    VulkanObjectKind      held = VulkanObjectKind::plain;
    const uint64_t *const flags = handles_.find_any(buffer, held);
    return flags == nullptr || !held_as(held, vkproto::HandleKind::command_buffer) || (*flags & queues) != 0u;
}

bool VulkanBackend::command_refused(uint32_t command_id) const
{
    AV_SCOPE("VulkanBackend::command_refused");
    switch (command_id) {
    case vkproto::kCmd_vkBuildAccelerationStructuresKHR:
    case vkproto::kCmd_vkCopyAccelerationStructureKHR:
    case vkproto::kCmd_vkCopyAccelerationStructureToMemoryKHR:
    case vkproto::kCmd_vkCopyMemoryToAccelerationStructureKHR:
    case vkproto::kCmd_vkWriteAccelerationStructuresPropertiesKHR:
    case vkproto::kCmd_vkGetBufferOpaqueCaptureAddress:
    case vkproto::kCmd_vkGetBufferOpaqueCaptureAddressKHR:
    case vkproto::kCmd_vkGetDeviceMemoryOpaqueCaptureAddress:
    case vkproto::kCmd_vkGetDeviceMemoryOpaqueCaptureAddressKHR:
    case vkproto::kCmd_vkCmdCopyAccelerationStructureToMemoryKHR:
    case vkproto::kCmd_vkCmdCopyMemoryToAccelerationStructureKHR:
    case vkproto::kCmd_vkCmdBuildAccelerationStructuresIndirectKHR:
    case vkproto::kCmd_vkGetRayTracingCaptureReplayShaderGroupHandlesKHR: return true;
    default: return false;
    }
}

bool VulkanBackend::extension_admits(uint32_t command_id, const WireReader &payload, EntryOwner &found)
{
    AV_SCOPE("VulkanBackend::extension_admits");
    const vkproto::CommandExtensions needed = vkproto::command_extensions(command_id);
    if (needed.owner == vkproto::CommandOwner::open) return true;
    WireReader peek = payload;
    uint64_t   first = 0u;
    if (!peek.read_pod(first)) return true;
    const VulkanObjectKind owner =
        needed.owner == vkproto::CommandOwner::device ? VulkanObjectKind::device : VulkanObjectKind::instance;
    const uint64_t at = owning(first, owner);
    if (at == 0u) return true;
    uint64_t wanted = 0u;
    for (uint16_t i = 0; i < needed.count; ++i) wanted |= uint64_t{1} << needed.slots[i];
    if ((*handles_.find(at, owner) & wanted) == 0u) return false;
    if (owner == VulkanObjectKind::device) found = EntryOwner{first, device_of(at)};
    return true;
}

bool VulkanBackend::learn_families(VkPhysicalDevice physical)
{
    AV_SCOPE("VulkanBackend::learn_families");
    VkQueueFamilyProperties offered[VulkanQueueFamilies::most_families] = {};
    uint32_t                count = VulkanQueueFamilies::most_families;
    RealVulkanDispatch::on_vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, offered);
    return families_.learn(reinterpret_cast<uint64_t>(physical), offered, count) == Status::ok;
}

bool VulkanBackend::refuse_families(const char *what)
{
    AV_SCOPE("VulkanBackend::refuse_families");
    lines_.write(what);
    lost_ = true;
    return false;
}

VkResult VulkanBackend::on_vkCreateCommandPool(VkDevice device, const VkCommandPoolCreateInfo *pCreateInfo,
                                               const VkAllocationCallbacks *, VkCommandPool *pCommandPool)
{
    AV_SCOPE("VulkanBackend::on_vkCreateCommandPool");
    const uint64_t owner = reinterpret_cast<uint64_t>(device);
    if (!families_.holds_family(owner, pCreateInfo->queueFamilyIndex)) {
        lines_.write("a command pool named a queue family its device was not created with; refused");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const VkResult made = RealVulkanDispatch::on_vkCreateCommandPool(device, pCreateInfo, nullptr, pCommandPool);
    if (made != VK_SUCCESS) return made;
    if (families_.record(reinterpret_cast<uint64_t>(*pCommandPool), owner, pCreateInfo->queueFamilyIndex) == Status::ok)
        return made;
    RealVulkanDispatch::on_vkDestroyCommandPool(device, *pCommandPool, nullptr);
    *pCommandPool = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

VkResult VulkanBackend::create_host_device(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo *pCreateInfo,
                                           const char *priority_extension, VkDevice *pDevice,
                                           VkDeviceCreateInfo &made_with)
{
    AV_SCOPE("VulkanBackend::create_host_device");
    VkDeviceCreateInfo create = *pCreateInfo;
    uint32_t           importing = 0u;
    if (enable_memory_import(create, importing, priority_extension) != Status::ok) return VK_ERROR_OUT_OF_HOST_MEMORY;
    VkResult result = RealVulkanDispatch::on_vkCreateDevice(physicalDevice, &create, nullptr, pDevice);
    if (result == VK_ERROR_EXTENSION_NOT_PRESENT && importing != create.enabledExtensionCount) {
        create.enabledExtensionCount = importing;
        result = RealVulkanDispatch::on_vkCreateDevice(physicalDevice, &create, nullptr, pDevice);
    }
    if (result == VK_ERROR_EXTENSION_NOT_PRESENT && priority_extension == nullptr &&
        create.enabledExtensionCount != pCreateInfo->enabledExtensionCount) {
        create = *pCreateInfo;
        result = RealVulkanDispatch::on_vkCreateDevice(physicalDevice, &create, nullptr, pDevice);
    }
    made_with = extensions_of(create);
    return result;
}

VkResult VulkanBackend::create_lowered(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo *base, VkDevice *pDevice,
                                       VkDeviceCreateInfo &made_with)
{
    AV_SCOPE("VulkanBackend::create_lowered");
    LowPriorityQueues lowered;
    VkDeviceCreateInfo prioritised = *base;
    VkResult           result = VK_ERROR_INITIALIZATION_FAILED;
    const bool         lowers = lowered.offered_by(physicalDevice) && lowered.apply(prioritised);
    if (lowers) result = create_host_device(physicalDevice, &prioritised, lowered.extension(), pDevice, made_with);
    if (lowers && result == VK_SUCCESS) return result;
    lowered.strip(*base);
    return create_host_device(physicalDevice, base, nullptr, pDevice, made_with);
}

void VulkanBackend::on_vkGetPhysicalDeviceFeatures2(VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures2 *pFeatures)
{
    AV_SCOPE("VulkanBackend::on_vkGetPhysicalDeviceFeatures2");
    RealVulkanDispatch::on_vkGetPhysicalDeviceFeatures2(physicalDevice, pFeatures);
    robust_.hide_capture_replay(pFeatures->pNext);
}

void VulkanBackend::on_vkGetPhysicalDeviceFeatures2KHR(VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures2 *pFeatures)
{
    AV_SCOPE("VulkanBackend::on_vkGetPhysicalDeviceFeatures2KHR");
    RealVulkanDispatch::on_vkGetPhysicalDeviceFeatures2KHR(physicalDevice, pFeatures);
    robust_.hide_capture_replay(pFeatures->pNext);
}

VkResult VulkanBackend::on_vkCreateDevice(VkPhysicalDevice physicalDevice,
                                          const VkDeviceCreateInfo *pCreateInfo,
                                          const VkAllocationCallbacks *, VkDevice *pDevice)
{
    AV_SCOPE("VulkanBackend::on_vkCreateDevice");
    if (names_withheld(pCreateInfo->ppEnabledExtensionNames, pCreateInfo->enabledExtensionCount)) {
        lines_.write("a device named an extension that hands the host driver guest-supplied addresses or binaries; refused");
        return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    if (!learn_families(physicalDevice)) return VK_ERROR_OUT_OF_HOST_MEMORY;
    if (!families_.admits(reinterpret_cast<uint64_t>(physicalDevice), *pCreateInfo)) {
        lines_.write("a device named a queue family, queue count or queue flag its physical device does not offer; refused");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    created_extensions_ = extension_mask(pCreateInfo->ppEnabledExtensionNames, pCreateInfo->enabledExtensionCount,
                                         [](const char *name) { return vkproto::device_extension_slot(name); });
    VkDeviceCreateInfo    guarded = *pCreateInfo;
    static_cast<void>(robust_.apply(physicalDevice, guarded));
    pCreateInfo = &guarded;
    const HostLifecycleHold hold(lifecycle_);
    if (!hold.held()) {
        lines_.write("a device was not created: the GPU's lifecycle gate stayed held");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    HostDeviceSlots *const pool = lifecycle_ != nullptr ? &lifecycle_->devices() : nullptr;
    uint32_t               slots = 0u;
    if (pool != nullptr && !pool->admit(physicalDevice, *pCreateInfo, slots)) {
        lines_.write("a device was not created: the host driver has no room left for its queues in this process");
        return VK_ERROR_TOO_MANY_OBJECTS;
    }
    VulkanTimelineFeature timeline;
    VkDeviceCreateInfo    timed = *pCreateInfo;
    VkDeviceCreateInfo    made_with = {};
    bool                  timelines = timeline.offered_by(physicalDevice) && timeline.apply(timed);
    VkResult              result = VK_ERROR_INITIALIZATION_FAILED;
    if (timelines) result = create_lowered(physicalDevice, &timed, pDevice, made_with);
    if (!timelines || result != VK_SUCCESS) {
        timelines = false;
        result = create_lowered(physicalDevice, pCreateInfo, pDevice, made_with);
    }
    if (result != VK_SUCCESS) {
        if (pool != nullptr) pool->give(slots);
        return result;
    }
    if (timelines) static_cast<void>(progress_.enable_timelines(*pDevice));
    result = serve(physicalDevice, *pCreateInfo, made_with, *pDevice, slots);
    if (result != VK_SUCCESS) {
        *pDevice = VK_NULL_HANDLE;
        return result;
    }
    learn_types(physicalDevice);
    return result;
}

// A device is served whole or not at all. The guest ICD answers extension commands for every extension the guest
// enabled, and each reaches the driver only through the entry points of a host device that enabled it too.
VkResult VulkanBackend::serve(VkPhysicalDevice physical, const VkDeviceCreateInfo &guest,
                              const VkDeviceCreateInfo &made_with, VkDevice device, uint32_t slots)
{
    AV_SCOPE("VulkanBackend::serve");
    const VkResult served = make_whole(physical, guest, made_with, device, slots);
    if (served != VK_SUCCESS) abandon(device, slots);
    return served;
}

VkResult VulkanBackend::make_whole(VkPhysicalDevice physical, const VkDeviceCreateInfo &guest,
                                   const VkDeviceCreateInfo &made_with, VkDevice device, uint32_t slots)
{
    AV_SCOPE("VulkanBackend::make_whole");
    if (!enables_every(made_with, guest)) {
        lines_.write("a device was made without an extension the guest enabled; refused");
        return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    const uint64_t handle = reinterpret_cast<uint64_t>(device);
    const uint64_t named = reinterpret_cast<uint64_t>(physical);
    GuestDevice   *made = nullptr;
    if (families_.open(handle, named, guest) != Status::ok || !learn_ray_limits(physical, handle) ||
        devices_.create(made) != Status::ok)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    made->hold_slots(slots);
    made->open(device);
    if (!made->load(reinterpret_cast<VkInstance>(handles_.parent_of(named)), physical)) {
        lines_.write("a device was not served: its instance answered no vkGetPhysicalDeviceMemoryProperties");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    made->note_invalid_shader_extension(enables(&guest, VK_NV_GLSL_SHADER_EXTENSION_NAME));
    made->enable_placement(enables(&guest, VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME));
    return VK_SUCCESS;
}

// Runs under the lifecycle hold of the vkCreateDevice that made the device.
void VulkanBackend::abandon(VkDevice device, uint32_t slots)
{
    AV_SCOPE("VulkanBackend::abandon");
    const uint64_t     handle = reinterpret_cast<uint64_t>(device);
    GuestDevice *const made = device_of(handle);
    if (made != nullptr) static_cast<void>(devices_.destroy(made));
    families_.close(handle);
    addresses_.forget_device(handle);
    progress_.forget(device);
    end_spare_fences(device);
    RealVulkanDispatch::on_vkDestroyDevice(device, nullptr);
    if (lifecycle_ != nullptr) lifecycle_->devices().give(slots);
}

void VulkanBackend::learn_types(VkPhysicalDevice physical)
{
    AV_SCOPE("VulkanBackend::learn_types");
    if (types_learnt_) return;
    types_learnt_ = true;
    VkPhysicalDeviceMemoryProperties learnt = {};
    if (source_ != nullptr && source_->vulkan_types(types_)) {
        types_.properties(learnt);
        vram_.learn(learnt);
        return;
    }
    VkPhysicalDeviceMemoryProperties host = {};
    RealVulkanDispatch::on_vkGetPhysicalDeviceMemoryProperties(physical, &host);
    types_.learn(host, 0u);
    vram_.learn(host);
}

void VulkanBackend::on_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice physicalDevice,
                                                           VkPhysicalDeviceMemoryProperties *pMemoryProperties)
{
    AV_SCOPE("VulkanBackend::on_vkGetPhysicalDeviceMemoryProperties");
    learn_types(physicalDevice);
    types_.properties(*pMemoryProperties);
    vram_.clamp(*pMemoryProperties);
}

void VulkanBackend::on_vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice physicalDevice,
                                                            VkPhysicalDeviceMemoryProperties2 *pMemoryProperties)
{
    AV_SCOPE("VulkanBackend::on_vkGetPhysicalDeviceMemoryProperties2");
    RealVulkanDispatch::on_vkGetPhysicalDeviceMemoryProperties2(physicalDevice, pMemoryProperties);
    learn_types(physicalDevice);
    types_.properties(pMemoryProperties->memoryProperties);
    vram_.clamp(pMemoryProperties->memoryProperties);
    for (auto *link = static_cast<VkBaseOutStructure *>(pMemoryProperties->pNext); link != nullptr; link = link->pNext)
        if (link->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT)
            vram_.report(*reinterpret_cast<VkPhysicalDeviceMemoryBudgetPropertiesEXT *>(link));
}

void VulkanBackend::on_vkGetPhysicalDeviceProperties2(VkPhysicalDevice physicalDevice,
                                                      VkPhysicalDeviceProperties2 *pProperties)
{
    AV_SCOPE("VulkanBackend::on_vkGetPhysicalDeviceProperties2");
    RealVulkanDispatch::on_vkGetPhysicalDeviceProperties2(physicalDevice, pProperties);
    learn_types(physicalDevice);
    vram_.clamp(*pProperties);
}

void VulkanBackend::on_vkGetPhysicalDeviceProperties2KHR(VkPhysicalDevice physicalDevice,
                                                         VkPhysicalDeviceProperties2 *pProperties)
{
    AV_SCOPE("VulkanBackend::on_vkGetPhysicalDeviceProperties2KHR");
    on_vkGetPhysicalDeviceProperties2(physicalDevice, pProperties);
}

void VulkanBackend::on_vkGetPhysicalDeviceMemoryProperties2KHR(VkPhysicalDevice physicalDevice,
                                                               VkPhysicalDeviceMemoryProperties2 *pMemoryProperties)
{
    AV_SCOPE("VulkanBackend::on_vkGetPhysicalDeviceMemoryProperties2KHR");
    on_vkGetPhysicalDeviceMemoryProperties2(physicalDevice, pMemoryProperties);
}

namespace {

void timestamps_per_spec(VkQueueFamilyProperties &family)
{
    AV_SCOPE("timestamps_per_spec");
    constexpr uint32_t least_valid_bits = 36u;
    if (family.timestampValidBits != 0u && family.timestampValidBits < least_valid_bits) family.timestampValidBits = 0u;
}

}

void VulkanBackend::on_vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice physicalDevice,
                                                                uint32_t *pQueueFamilyPropertyCount,
                                                                VkQueueFamilyProperties *pQueueFamilyProperties)
{
    AV_SCOPE("VulkanBackend::on_vkGetPhysicalDeviceQueueFamilyProperties");
    RealVulkanDispatch::on_vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, pQueueFamilyPropertyCount,
                                                                    pQueueFamilyProperties);
    if (pQueueFamilyProperties == nullptr || pQueueFamilyPropertyCount == nullptr) return;
    for (uint32_t index = 0u; index < *pQueueFamilyPropertyCount; index++)
        timestamps_per_spec(pQueueFamilyProperties[index]);
}

void VulkanBackend::on_vkGetPhysicalDeviceQueueFamilyProperties2(VkPhysicalDevice physicalDevice,
                                                                 uint32_t *pQueueFamilyPropertyCount,
                                                                 VkQueueFamilyProperties2 *pQueueFamilyProperties)
{
    AV_SCOPE("VulkanBackend::on_vkGetPhysicalDeviceQueueFamilyProperties2");
    RealVulkanDispatch::on_vkGetPhysicalDeviceQueueFamilyProperties2(physicalDevice, pQueueFamilyPropertyCount,
                                                                     pQueueFamilyProperties);
    if (pQueueFamilyProperties == nullptr || pQueueFamilyPropertyCount == nullptr) return;
    for (uint32_t index = 0u; index < *pQueueFamilyPropertyCount; index++)
        timestamps_per_spec(pQueueFamilyProperties[index].queueFamilyProperties);
}

void VulkanBackend::on_vkGetPhysicalDeviceQueueFamilyProperties2KHR(VkPhysicalDevice physicalDevice,
                                                                    uint32_t *pQueueFamilyPropertyCount,
                                                                    VkQueueFamilyProperties2 *pQueueFamilyProperties)
{
    AV_SCOPE("VulkanBackend::on_vkGetPhysicalDeviceQueueFamilyProperties2KHR");
    on_vkGetPhysicalDeviceQueueFamilyProperties2(physicalDevice, pQueueFamilyPropertyCount, pQueueFamilyProperties);
}

bool VulkanBackend::backs_with_source(const void *next, VkStructureType external,
                                      VkExternalMemoryHandleTypeFlags types) const
{
    AV_SCOPE("VulkanBackend::backs_with_source");
    if (types == 0u) return false;
    for (auto *structure = static_cast<const VkBaseInStructure *>(next); structure != nullptr;
         structure = structure->pNext) {
        if (structure->sType == external) return false;
    }
    return true;
}

void VulkanBackend::for_source(VkDevice device, VkBufferCreateInfo &create, VkExternalMemoryBufferCreateInfo &external)
{
    AV_SCOPE("VulkanBackend::for_source");
    external = {};
    external.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO;
    external.pNext = create.pNext;
    GuestDevice *const owner = importer_of(reinterpret_cast<uint64_t>(device));
    if (owner != nullptr)
        external.handleTypes = owner->memory().buffer_external_types(create, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT);
    if (backs_with_source(create.pNext, external.sType, external.handleTypes)) create.pNext = &external;
}

bool VulkanBackend::for_source(VkDevice device, VkImageCreateInfo &create, VkExternalMemoryImageCreateInfo &external)
{
    AV_SCOPE("VulkanBackend::for_source");
    external = {};
    external.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    external.pNext = create.pNext;
    GuestDevice *const owner = importer_of(reinterpret_cast<uint64_t>(device));
    if (owner != nullptr && create.tiling != VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT)
        external.handleTypes = owner->memory().image_external_types(create, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT);
    if (backs_with_source(create.pNext, external.sType, external.handleTypes)) create.pNext = &external;
    for (auto *node = static_cast<const VkBaseInStructure *>(create.pNext); node != nullptr; node = node->pNext) {
        if (node->sType != external.sType) continue;
        const auto *named = reinterpret_cast<const VkExternalMemoryImageCreateInfo *>(node);
        return (named->handleTypes & VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT) != 0u;
    }
    return false;
}

VkResult VulkanBackend::on_vkCreateBuffer(VkDevice device, const VkBufferCreateInfo *pCreateInfo,
                                          const VkAllocationCallbacks *, VkBuffer *pBuffer)
{
    AV_SCOPE("VulkanBackend::on_vkCreateBuffer");
    if ((pCreateInfo->flags & VK_BUFFER_CREATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT) != 0u) {
        lines_.write("a buffer asked to be placed at a captured address; refused");
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    if (!shared_within(device, *pCreateInfo)) return VK_ERROR_INITIALIZATION_FAILED;
    VkBufferCreateInfo               create = *pCreateInfo;
    VkExternalMemoryBufferCreateInfo external;
    for_source(device, create, external);
    const VkResult made = RealVulkanDispatch::on_vkCreateBuffer(device, &create, nullptr, pBuffer);
    if (made != VK_SUCCESS) return made;
    // Every command that names a range of this buffer is held to its size, so a buffer whose size cannot be kept is
    // not handed out.
    const uint64_t buffer = reinterpret_cast<uint64_t>(*pBuffer);
    const VkBufferUsageFlags addressing =
        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR;
    const bool addressed = (create.usage & addressing) != 0u;
    const bool kept = addressed ? addresses_.note_buffer(reinterpret_cast<uint64_t>(device), buffer, create.size)
                                : addresses_.note_extent(reinterpret_cast<uint64_t>(device), buffer, create.size);
    if (sparse_.note_buffer(buffer, reinterpret_cast<uint64_t>(device), create) == Status::ok && kept) return made;
    sparse_.forget(buffer);
    addresses_.forget_buffer(buffer);
    RealVulkanDispatch::on_vkDestroyBuffer(device, *pBuffer, nullptr);
    *pBuffer = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

VkResult VulkanBackend::on_vkCreateImage(VkDevice device, const VkImageCreateInfo *pCreateInfo,
                                         const VkAllocationCallbacks *, VkImage *pImage)
{
    AV_SCOPE("VulkanBackend::on_vkCreateImage");
    if (!shared_within(device, *pCreateInfo)) return VK_ERROR_INITIALIZATION_FAILED;
    VkImageCreateInfo               create = *pCreateInfo;
    VkExternalMemoryImageCreateInfo external;
    bool                            bindable = for_source(device, create, external);
    VkResult result = RealVulkanDispatch::on_vkCreateImage(device, &create, nullptr, pImage);
    if (result == VK_SUCCESS && bindable) {
        VkMemoryRequirements needs = {};
        RealVulkanDispatch::on_vkGetImageMemoryRequirements(device, *pImage, &needs);
        if (needs.memoryTypeBits == 0u) {
            RealVulkanDispatch::on_vkDestroyImage(device, *pImage, nullptr);
            create = *pCreateInfo;
            result = RealVulkanDispatch::on_vkCreateImage(device, &create, nullptr, pImage);
            bindable = false;
        }
    }
    if (result == VK_SUCCESS &&
        (!copies_.record(reinterpret_cast<uint64_t>(*pImage), reinterpret_cast<uint64_t>(device), create) ||
         subresources_.take(reinterpret_cast<uint64_t>(*pImage), reinterpret_cast<uint64_t>(device), create) != Status::ok)) {
        copies_.forget(reinterpret_cast<uint64_t>(*pImage));
        RealVulkanDispatch::on_vkDestroyImage(device, *pImage, nullptr);
        *pImage = VK_NULL_HANDLE;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    if (result == VK_SUCCESS &&
        sparse_.note_image(reinterpret_cast<uint64_t>(*pImage), reinterpret_cast<uint64_t>(device), create) != Status::ok) {
        copies_.forget(reinterpret_cast<uint64_t>(*pImage));
        subresources_.forget(reinterpret_cast<uint64_t>(*pImage));
        RealVulkanDispatch::on_vkDestroyImage(device, *pImage, nullptr);
        *pImage = VK_NULL_HANDLE;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    if (bindable) {
        made_through(reinterpret_cast<uint64_t>(device));
        keep(reinterpret_cast<uint64_t>(*pImage), VulkanObjectKind::external_image, 0u);
    }
    return result;
}

uint32_t VulkanBackend::image_bits(uint32_t host_bits, bool external) const
{
    AV_SCOPE("VulkanBackend::image_bits");
    const uint32_t bits = types_.guest_bits(host_bits);
    const uint32_t shown = external ? bits : types_.unmapped(bits);
    if (shown == 0u) LogLine(lines_).text("an image's host memory types ").number(host_bits).text(" are none of the guest's").write();
    return shown;
}

void VulkanBackend::on_vkGetBufferMemoryRequirements(VkDevice device, VkBuffer buffer,
                                                     VkMemoryRequirements *pMemoryRequirements)
{
    AV_SCOPE("VulkanBackend::on_vkGetBufferMemoryRequirements");
    RealVulkanDispatch::on_vkGetBufferMemoryRequirements(device, buffer, pMemoryRequirements);
    pMemoryRequirements->memoryTypeBits = types_.guest_bits(pMemoryRequirements->memoryTypeBits);
}

void VulkanBackend::on_vkGetBufferMemoryRequirements2(VkDevice device, const VkBufferMemoryRequirementsInfo2 *pInfo,
                                                      VkMemoryRequirements2 *pMemoryRequirements)
{
    AV_SCOPE("VulkanBackend::on_vkGetBufferMemoryRequirements2");
    RealVulkanDispatch::on_vkGetBufferMemoryRequirements2(device, pInfo, pMemoryRequirements);
    VkMemoryRequirements &needs = pMemoryRequirements->memoryRequirements;
    needs.memoryTypeBits = types_.guest_bits(needs.memoryTypeBits);
}

void VulkanBackend::on_vkGetBufferMemoryRequirements2KHR(VkDevice device,
                                                         const VkBufferMemoryRequirementsInfo2 *pInfo,
                                                         VkMemoryRequirements2 *pMemoryRequirements)
{
    AV_SCOPE("VulkanBackend::on_vkGetBufferMemoryRequirements2KHR");
    on_vkGetBufferMemoryRequirements2(device, pInfo, pMemoryRequirements);
}

void VulkanBackend::on_vkGetImageMemoryRequirements(VkDevice device, VkImage image,
                                                    VkMemoryRequirements *pMemoryRequirements)
{
    AV_SCOPE("VulkanBackend::on_vkGetImageMemoryRequirements");
    RealVulkanDispatch::on_vkGetImageMemoryRequirements(device, image, pMemoryRequirements);
    pMemoryRequirements->memoryTypeBits =
        image_bits(pMemoryRequirements->memoryTypeBits,
                   knows_handle(reinterpret_cast<uint64_t>(image), VulkanObjectKind::external_image));
}

void VulkanBackend::on_vkGetImageMemoryRequirements2(VkDevice device, const VkImageMemoryRequirementsInfo2 *pInfo,
                                                     VkMemoryRequirements2 *pMemoryRequirements)
{
    AV_SCOPE("VulkanBackend::on_vkGetImageMemoryRequirements2");
    RealVulkanDispatch::on_vkGetImageMemoryRequirements2(device, pInfo, pMemoryRequirements);
    VkMemoryRequirements &needs = pMemoryRequirements->memoryRequirements;
    needs.memoryTypeBits = image_bits(needs.memoryTypeBits,
                                      knows_handle(reinterpret_cast<uint64_t>(pInfo->image),
                                                   VulkanObjectKind::external_image));
}

void VulkanBackend::on_vkGetImageMemoryRequirements2KHR(VkDevice device, const VkImageMemoryRequirementsInfo2 *pInfo,
                                                        VkMemoryRequirements2 *pMemoryRequirements)
{
    AV_SCOPE("VulkanBackend::on_vkGetImageMemoryRequirements2KHR");
    on_vkGetImageMemoryRequirements2(device, pInfo, pMemoryRequirements);
}

void VulkanBackend::on_vkGetDeviceBufferMemoryRequirements(VkDevice device,
                                                           const VkDeviceBufferMemoryRequirements *pInfo,
                                                           VkMemoryRequirements2 *pMemoryRequirements)
{
    AV_SCOPE("VulkanBackend::on_vkGetDeviceBufferMemoryRequirements");
    if (!shared_within(device, *pInfo->pCreateInfo)) {
        pMemoryRequirements->memoryRequirements = VkMemoryRequirements{};
        return;
    }
    VkDeviceBufferMemoryRequirements asked = *pInfo;
    VkBufferCreateInfo               create = *pInfo->pCreateInfo;
    VkExternalMemoryBufferCreateInfo external;
    for_source(device, create, external);
    asked.pCreateInfo = &create;
    RealVulkanDispatch::on_vkGetDeviceBufferMemoryRequirements(device, &asked, pMemoryRequirements);
    VkMemoryRequirements &needs = pMemoryRequirements->memoryRequirements;
    needs.memoryTypeBits = types_.guest_bits(needs.memoryTypeBits);
}

void VulkanBackend::on_vkGetDeviceBufferMemoryRequirementsKHR(VkDevice device,
                                                              const VkDeviceBufferMemoryRequirements *pInfo,
                                                              VkMemoryRequirements2 *pMemoryRequirements)
{
    AV_SCOPE("VulkanBackend::on_vkGetDeviceBufferMemoryRequirementsKHR");
    on_vkGetDeviceBufferMemoryRequirements(device, pInfo, pMemoryRequirements);
}

void VulkanBackend::on_vkGetDeviceImageMemoryRequirements(VkDevice device,
                                                          const VkDeviceImageMemoryRequirements *pInfo,
                                                          VkMemoryRequirements2 *pMemoryRequirements)
{
    AV_SCOPE("VulkanBackend::on_vkGetDeviceImageMemoryRequirements");
    if (!shared_within(device, *pInfo->pCreateInfo)) {
        pMemoryRequirements->memoryRequirements = VkMemoryRequirements{};
        return;
    }
    VkDeviceImageMemoryRequirements asked = *pInfo;
    VkImageCreateInfo               create = *pInfo->pCreateInfo;
    VkExternalMemoryImageCreateInfo external;
    const bool                      bindable = for_source(device, create, external);
    asked.pCreateInfo = &create;
    RealVulkanDispatch::on_vkGetDeviceImageMemoryRequirements(device, &asked, pMemoryRequirements);
    VkMemoryRequirements &needs = pMemoryRequirements->memoryRequirements;
    needs.memoryTypeBits = image_bits(needs.memoryTypeBits, bindable);
}

void VulkanBackend::on_vkGetDeviceImageSparseMemoryRequirements(
    VkDevice device, const VkDeviceImageMemoryRequirements *pInfo, uint32_t *pSparseMemoryRequirementCount,
    VkSparseImageMemoryRequirements2 *pSparseMemoryRequirements)
{
    AV_SCOPE("VulkanBackend::on_vkGetDeviceImageSparseMemoryRequirements");
    if (!shared_within(device, *pInfo->pCreateInfo)) {
        *pSparseMemoryRequirementCount = 0u;
        return;
    }
    VkDeviceImageMemoryRequirements asked = *pInfo;
    VkImageCreateInfo               create = *pInfo->pCreateInfo;
    VkExternalMemoryImageCreateInfo external;
    static_cast<void>(for_source(device, create, external));
    asked.pCreateInfo = &create;
    RealVulkanDispatch::on_vkGetDeviceImageSparseMemoryRequirements(device, &asked, pSparseMemoryRequirementCount,
                                                                    pSparseMemoryRequirements);
}

void VulkanBackend::on_vkGetDeviceImageSparseMemoryRequirementsKHR(
    VkDevice device, const VkDeviceImageMemoryRequirements *pInfo, uint32_t *pSparseMemoryRequirementCount,
    VkSparseImageMemoryRequirements2 *pSparseMemoryRequirements)
{
    AV_SCOPE("VulkanBackend::on_vkGetDeviceImageSparseMemoryRequirementsKHR");
    on_vkGetDeviceImageSparseMemoryRequirements(device, pInfo, pSparseMemoryRequirementCount,
                                                pSparseMemoryRequirements);
}

void VulkanBackend::on_vkGetDeviceImageSubresourceLayoutKHR(VkDevice device, const VkDeviceImageSubresourceInfo *pInfo,
                                                            VkSubresourceLayout2 *pLayout)
{
    AV_SCOPE("VulkanBackend::on_vkGetDeviceImageSubresourceLayoutKHR");
    if (pInfo->pCreateInfo == nullptr || pInfo->pSubresource == nullptr ||
        !subresources_.admits(*pInfo->pCreateInfo, pInfo->pSubresource->imageSubresource)) {
        refuse_addresses("a device subresource layout names a mip level, layer or aspect its image would not have");
        return;
    }
    if (!shared_within(device, *pInfo->pCreateInfo)) return;
    VkDeviceImageSubresourceInfo    asked = *pInfo;
    VkImageCreateInfo               create = *pInfo->pCreateInfo;
    VkExternalMemoryImageCreateInfo external;
    static_cast<void>(for_source(device, create, external));
    asked.pCreateInfo = &create;
    RealVulkanDispatch::on_vkGetDeviceImageSubresourceLayoutKHR(device, &asked, pLayout);
}

void VulkanBackend::on_vkGetDeviceImageMemoryRequirementsKHR(VkDevice device,
                                                             const VkDeviceImageMemoryRequirements *pInfo,
                                                             VkMemoryRequirements2 *pMemoryRequirements)
{
    AV_SCOPE("VulkanBackend::on_vkGetDeviceImageMemoryRequirementsKHR");
    on_vkGetDeviceImageMemoryRequirements(device, pInfo, pMemoryRequirements);
}

bool VulkanBackend::shared_within(VkDevice device, const VkBufferCreateInfo &create)
{
    AV_SCOPE("VulkanBackend::shared_within");
    if (families_.shares(reinterpret_cast<uint64_t>(device), create.sharingMode, create.queueFamilyIndexCount,
                         create.pQueueFamilyIndices))
        return true;
    return refuse_families("a buffer is shared between queue families its device does not offer");
}

bool VulkanBackend::shared_within(VkDevice device, const VkImageCreateInfo &create)
{
    AV_SCOPE("VulkanBackend::shared_within");
    if (families_.shares(reinterpret_cast<uint64_t>(device), create.sharingMode, create.queueFamilyIndexCount,
                         create.pQueueFamilyIndices))
        return true;
    return refuse_families("an image is shared between queue families its device does not offer");
}

void VulkanBackend::on_vkGetDeviceQueue(VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex,
                                        VkQueue *pQueue)
{
    AV_SCOPE("VulkanBackend::on_vkGetDeviceQueue");
    *pQueue = VK_NULL_HANDLE;
    if (!families_.admits_queue(reinterpret_cast<uint64_t>(device), queueFamilyIndex, queueIndex, 0u)) {
        refuse_families("a queue was asked for by a family or index its device was not created with");
        return;
    }
    RealVulkanDispatch::on_vkGetDeviceQueue(device, queueFamilyIndex, queueIndex, pQueue);
    took_queue(device, queueFamilyIndex, pQueue);
}

void VulkanBackend::on_vkGetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2 *pQueueInfo, VkQueue *pQueue)
{
    AV_SCOPE("VulkanBackend::on_vkGetDeviceQueue2");
    *pQueue = VK_NULL_HANDLE;
    if (!families_.admits_queue(reinterpret_cast<uint64_t>(device), pQueueInfo->queueFamilyIndex, pQueueInfo->queueIndex,
                                pQueueInfo->flags)) {
        refuse_families("a queue was asked for by a family, index or flags its device was not created with");
        return;
    }
    RealVulkanDispatch::on_vkGetDeviceQueue2(device, pQueueInfo, pQueue);
    took_queue(device, pQueueInfo->queueFamilyIndex, pQueue);
}

void VulkanBackend::took_queue(VkDevice device, uint32_t family, VkQueue *pQueue)
{
    AV_SCOPE("VulkanBackend::took_queue");
    if (*pQueue == VK_NULL_HANDLE) return;
    if (families_.queue_made(reinterpret_cast<uint64_t>(*pQueue), reinterpret_cast<uint64_t>(device), family) !=
        Status::ok) {
        *pQueue = VK_NULL_HANDLE;
        refuse_families("a queue was not handed out: its family could not be recorded");
        return;
    }
    if (timing_.enabled()) timing_.queue_made(physical_of(reinterpret_cast<uint64_t>(device)), device, family, *pQueue);
}

void VulkanBackend::on_vkDestroyDevice(VkDevice device, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyDevice");
    fence_watch_.settle();
    fence_targets_.clear();
    parked_.drop_device(reinterpret_cast<uint64_t>(device));
    forget_recordings_of(reinterpret_cast<uint64_t>(device));
    unstall(device);
    if (progress_.wait_idle(reinterpret_cast<uint64_t>(device))) end_children(reinterpret_cast<uint64_t>(device));
    const bool idle = guard_.release_all(reinterpret_cast<uint64_t>(device));
    timeline_waits_.forget_device(reinterpret_cast<uint64_t>(device));
    templates_.forget_device(reinterpret_cast<uint64_t>(device));
    copies_.forget_device(reinterpret_cast<uint64_t>(device));
    sparse_.forget_device(reinterpret_cast<uint64_t>(device));
    addresses_.forget_device(reinterpret_cast<uint64_t>(device));
    layouts_.forget_device(reinterpret_cast<uint64_t>(device));
    push_constants_.forget_device(reinterpret_cast<uint64_t>(device));
    query_pools_.forget_device(reinterpret_cast<uint64_t>(device));
    groups_.forget_device(reinterpret_cast<uint64_t>(device));
    subresources_.forget_device(reinterpret_cast<uint64_t>(device));
    passes_.forget_device(reinterpret_cast<uint64_t>(device));
    dynamic_ranges_.forget_device(reinterpret_cast<uint64_t>(device));
    families_.close(reinterpret_cast<uint64_t>(device));
    fence_watch_.forget(device);
    progress_.forget(device);
    timing_.forget(device, idle);
    GuestDevice *const ending = device_of(reinterpret_cast<uint64_t>(device));
    const uint32_t slots = ending != nullptr ? ending->slots() : 0u;
    if (ending != nullptr) static_cast<void>(devices_.destroy(ending));
    if (!idle) {
        devices_leaked_ = true;
        forget_spare_fences(device);
        lines_.write("a device was leaked instead of destroyed: its work did not end; its memory stays charged");
        return;
    }
    const HostLifecycleHold hold(lifecycle_);
    if (!hold.held()) {
        devices_leaked_ = true;
        forget_spare_fences(device);
        lines_.write("a device was leaked instead of destroyed: the GPU's lifecycle gate stayed held");
        return;
    }
    end_spare_fences(device);
    RealVulkanDispatch::on_vkDestroyDevice(device, nullptr);
    if (lifecycle_ != nullptr) lifecycle_->devices().give(slots);
}

// The guest may destroy an instance whose devices it never destroyed; the driver must not see that
// (VUID-vkDestroyInstance-instance-00629), and each device's fences, guard and entry points call into the device until
// it ends. So every device of the instance ends first, as its own vkDestroyDevice ends it.
void VulkanBackend::on_vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkDestroyInstance");
    end_instance(reinterpret_cast<uint64_t>(instance));
}

// A device that could only be leaked is still the instance's child, so the instance is leaked with it.
void VulkanBackend::end_instance(uint64_t instance)
{
    AV_SCOPE("VulkanBackend::end_instance");
    for (uint64_t device = device_under(instance); device != 0u; device = device_under(instance)) end_device(device);
    if (!devices_leaked_) RealVulkanDispatch::on_vkDestroyInstance(reinterpret_cast<VkInstance>(instance), nullptr);
}

void VulkanBackend::end_device(uint64_t device)
{
    AV_SCOPE("VulkanBackend::end_device");
    on_vkDestroyDevice(reinterpret_cast<VkDevice>(device), nullptr);
    ended(device);
}

// The server makes every device through a physical device, and every physical device through its instance.
uint64_t VulkanBackend::device_under(uint64_t instance) const
{
    AV_SCOPE("VulkanBackend::device_under");
    uint64_t found = 0u;
    handles_.for_each_child(instance, [&](uint64_t physical) {
        handles_.for_each_child(physical, [&](uint64_t child) {
            if (found == 0u && handles_.find(child, VulkanObjectKind::device) != nullptr) found = child;
        });
    });
    return found;
}

void VulkanBackend::on_vkFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks *)
{
    AV_SCOPE("VulkanBackend::on_vkFreeMemory");
    const uint64_t            handle = reinterpret_cast<uint64_t>(memory);
    if (share_held(handle)) {
        lines_.write("memory an open share holds was freed with vkFreeMemory; refused, closing the share frees it");
        return;
    }
    bindable_.forget(handle);
    if (source_ != nullptr && imports_ != nullptr) source_->drop_placed(reinterpret_cast<uint64_t>(imports_), handle);
    const SourceMemory *const imported = imports_ != nullptr ? imports_->named(handle) : nullptr;
    if (imported == nullptr) {
        guard_.destroy(VulkanDestroyKind::memory, reinterpret_cast<uint64_t>(device), 0u, handle);
        return;
    }
    guard_.destroy(VulkanDestroyKind::imported_memory, reinterpret_cast<uint64_t>(device), 0u, handle);
    imports_->unname(handle);
}

VkResult VulkanBackend::on_vkGetMemoryFdKHR(VkDevice, const VkMemoryGetFdInfoKHR *, int *pFd)
{
    AV_SCOPE("VulkanBackend::on_vkGetMemoryFdKHR");
    *pFd = -1;
    return VK_ERROR_INVALID_EXTERNAL_HANDLE;
}

VkResult VulkanBackend::on_vkGetSemaphoreFdKHR(VkDevice, const VkSemaphoreGetFdInfoKHR *, int *pFd)
{
    AV_SCOPE("VulkanBackend::on_vkGetSemaphoreFdKHR");
    *pFd = -1;
    return VK_ERROR_INVALID_EXTERNAL_HANDLE;
}

VkResult VulkanBackend::on_vkGetFenceFdKHR(VkDevice, const VkFenceGetFdInfoKHR *, int *pFd)
{
    AV_SCOPE("VulkanBackend::on_vkGetFenceFdKHR");
    *pFd = -1;
    return VK_ERROR_INVALID_EXTERNAL_HANDLE;
}

VkResult VulkanBackend::on_vkGetMemoryFdPropertiesKHR(VkDevice, VkExternalMemoryHandleTypeFlagBits, int,
                                                      VkMemoryFdPropertiesKHR *)
{
    AV_SCOPE("VulkanBackend::on_vkGetMemoryFdPropertiesKHR");
    return VK_ERROR_INVALID_EXTERNAL_HANDLE;
}

VkResult VulkanBackend::on_vkImportSemaphoreFdKHR(VkDevice, const VkImportSemaphoreFdInfoKHR *)
{
    AV_SCOPE("VulkanBackend::on_vkImportSemaphoreFdKHR");
    return VK_ERROR_INVALID_EXTERNAL_HANDLE;
}

VkResult VulkanBackend::on_vkImportFenceFdKHR(VkDevice, const VkImportFenceFdInfoKHR *)
{
    AV_SCOPE("VulkanBackend::on_vkImportFenceFdKHR");
    return VK_ERROR_INVALID_EXTERNAL_HANDLE;
}

VkResult VulkanBackend::on_vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo *pAllocateInfo,
                                           const VkAllocationCallbacks *, VkDeviceMemory *pMemory)
{
    AV_SCOPE("VulkanBackend::on_vkAllocateMemory");
    if (!imports_nothing(pAllocateInfo->pNext)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (replays_capture(pAllocateInfo->pNext)) {
        lines_.write("a memory allocation asked to be placed at a captured address; refused");
        return VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS;
    }
    VkMemoryAllocateInfo allocate = *pAllocateInfo;
    allocate.memoryTypeIndex = types_.host_type(pAllocateInfo->memoryTypeIndex);
    if (allocate.memoryTypeIndex == GuestMemoryTypes::no_type) {
        LogLine(lines_).text("a memory allocation names guest memory type ").number(pAllocateInfo->memoryTypeIndex).text(" the host has no type for").write();
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    const uint32_t heap = vram_.pool_of(types_.heap_of(pAllocateInfo->memoryTypeIndex), allocate.memoryTypeIndex);
    if (!vram_.admit(heap, pAllocateInfo->allocationSize)) {
        LogLine(lines_).text("a memory allocation of ").number(pAllocateInfo->allocationSize).text(" bytes in heap ").number(heap).text(" refused by the ").text(vram_.system(heap) ? "host memory" : "video memory").text(" budget").write();
        return vram_.system(heap) ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    GuestDevice *const placing_device = device_of(reinterpret_cast<uint64_t>(device));
    const bool         placing = placing_device != nullptr && placing_device->placement() && source_ != nullptr &&
                         imports_ != nullptr && types_.placed(pAllocateInfo->memoryTypeIndex);
    VkExportMemoryAllocateInfo exporting = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, allocate.pNext,
                                            VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
    if (placing && !exports_memory(pAllocateInfo->pNext)) allocate.pNext = &exporting;
    const VkResult made = RealVulkanDispatch::on_vkAllocateMemory(device, &allocate, nullptr, pMemory);
    if (made != VK_SUCCESS) return refuse_allocation(device, *pAllocateInfo, allocate.memoryTypeIndex, heap, made);
    return keep_allocation(device, *pAllocateInfo, heap, placing ? placing_device : nullptr, pMemory);
}

bool VulkanBackend::replays_capture(const void *next) const
{
    AV_SCOPE("VulkanBackend::replays_capture");
    for (auto *node = static_cast<const VkBaseInStructure *>(next); node != nullptr; node = node->pNext) {
        if (node->sType == VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO &&
            (reinterpret_cast<const VkMemoryAllocateFlagsInfo *>(node)->flags &
             VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT) != 0u)
            return true;
        if (node->sType == VK_STRUCTURE_TYPE_MEMORY_OPAQUE_CAPTURE_ADDRESS_ALLOCATE_INFO &&
            reinterpret_cast<const VkMemoryOpaqueCaptureAddressAllocateInfo *>(node)->opaqueCaptureAddress != 0u)
            return true;
    }
    return false;
}

VkResult VulkanBackend::keep_allocation(VkDevice device, const VkMemoryAllocateInfo &asked, uint32_t heap,
                                        GuestDevice *placing, VkDeviceMemory *pMemory)
{
    AV_SCOPE("VulkanBackend::keep_allocation");
    const uint64_t handle = reinterpret_cast<uint64_t>(*pMemory);
    if (vram_.commit(heap, handle, asked.allocationSize) == Status::ok) {
        if (bindable_.note(handle, asked.allocationSize) == Status::ok &&
            (placing == nullptr || place_exported(*placing, asked.memoryTypeIndex, handle, asked.allocationSize)))
            return VK_SUCCESS;
        bindable_.forget(handle);
        vram_.release(handle);
        RealVulkanDispatch::on_vkFreeMemory(device, *pMemory, nullptr);
        *pMemory = VK_NULL_HANDLE;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    vram_.refund(heap, asked.allocationSize);
    RealVulkanDispatch::on_vkFreeMemory(device, *pMemory, nullptr);
    *pMemory = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

VkResult VulkanBackend::refuse_allocation(VkDevice device, const VkMemoryAllocateInfo &asked, uint32_t host_type,
                                          uint32_t heap, VkResult made)
{
    AV_SCOPE("VulkanBackend::refuse_allocation");
    uint64_t seen = 0u;
    // A guest can loop a refused allocation; the host is probed once per memory type and answer, and the
    // repeats speak only on the log cadence, so the loop reaches neither the host driver nor the log.
    if (!allocation_refusals_.hear(host_type, static_cast<int32_t>(made), seen)) {
        vram_.refund(heap, asked.allocationSize);
        return made;
    }
    LogLine refusal(lines_);
    refusal.text("the host driver refused an allocation of ").number(asked.allocationSize).text(" bytes in host type ").number(host_type).text(" for guest type ").number(asked.memoryTypeIndex).text(": ").number(static_cast<uint64_t>(static_cast<int64_t>(made))).text(", chain");
    for (auto *node = static_cast<const VkBaseInStructure *>(asked.pNext); node != nullptr; node = node->pNext) refusal.text(" ").number(static_cast<uint64_t>(node->sType));
    refusal.text(", refusal ").number(seen).text(" of this kind").write();
    // The probe's full-size retry runs while the ledger still holds the refused bytes, so it is charged.
    if (seen == 1u) diagnose_refusal(device, asked.allocationSize, host_type, heap);
    vram_.refund(heap, asked.allocationSize);
    return made;
}

void VulkanBackend::diagnose_refusal(VkDevice device, uint64_t size, uint32_t host_type, uint32_t heap)
{
    AV_SCOPE("VulkanBackend::diagnose_refusal");
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget = {};
    budget.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
    VkPhysicalDeviceMemoryProperties2 asked = {};
    asked.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
    asked.pNext = &budget;
    const VkPhysicalDevice physical = physical_of(reinterpret_cast<uint64_t>(device));
    RealVulkanDispatch::on_vkGetPhysicalDeviceMemoryProperties2(physical, &asked);
    VkPhysicalDeviceProperties named = {};
    RealVulkanDispatch::on_vkGetPhysicalDeviceProperties(physical, &named);
    const VkMemoryType &kind = asked.memoryProperties.memoryTypes[host_type < VK_MAX_MEMORY_TYPES ? host_type : 0u];
    LogLine(lines_).text("on ").text(named.deviceName).text(", host type flags ").number(kind.propertyFlags).text(" heap ").number(kind.heapIndex).text(" of ").number(asked.memoryProperties.memoryTypeCount).text(" types, committed ").number(vram_.used(heap)).write();
    LogLine(lines_).text("host heap 0 budget ").number(budget.heapBudget[0]).text(" usage ").number(budget.heapUsage[0]).text(", heap 1 budget ").number(budget.heapBudget[1]).text(" usage ").number(budget.heapUsage[1]).write();
    VkMemoryAllocateInfo clean = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, size, host_type};
    VkDeviceMemory       retried = VK_NULL_HANDLE;
    const VkResult       again = RealVulkanDispatch::on_vkAllocateMemory(device, &clean, nullptr, &retried);
    if (retried != VK_NULL_HANDLE) RealVulkanDispatch::on_vkFreeMemory(device, retried, nullptr);
    LogLine(lines_).text("the same allocation without the guest's chain is answered ").number(static_cast<uint64_t>(static_cast<int64_t>(again))).write();
    probe_every_type(device, asked.memoryProperties.memoryTypeCount);
}

void VulkanBackend::probe_every_type(VkDevice device, uint32_t type_count)
{
    AV_SCOPE("VulkanBackend::probe_every_type");
    static constexpr VkDeviceSize probe_bytes = 4096u;
    LogLine every(lines_);
    every.text("a clean 4096 byte allocation by type:");
    for (uint32_t type = 0u; type < type_count; type++) {
        const VkMemoryAllocateInfo probe = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, probe_bytes, type};
        VkDeviceMemory             probed = VK_NULL_HANDLE;
        const VkResult             verdict = RealVulkanDispatch::on_vkAllocateMemory(device, &probe, nullptr, &probed);
        every.text(" ").number(type).text("=").number(static_cast<uint64_t>(static_cast<int64_t>(verdict)));
        if (probed != VK_NULL_HANDLE) RealVulkanDispatch::on_vkFreeMemory(device, probed, nullptr);
    }
    every.write();
}

bool VulkanBackend::exports_memory(const void *next) const
{
    AV_SCOPE("VulkanBackend::exports_memory");
    for (const auto *node = static_cast<const VkBaseInStructure *>(next); node != nullptr; node = node->pNext)
        if (node->sType == VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO) return true;
    return false;
}

bool VulkanBackend::place_exported(GuestDevice &device, uint32_t guest_type, uint64_t memory, uint64_t size)
{
    AV_SCOPE("VulkanBackend::place_exported");
    OwnedFd descriptor;
    if (!device.memory().export_memory(memory, descriptor)) {
        lines_.write("placed memory the host driver would not export as a dma-buf; refused");
        return false;
    }
    VkPhysicalDeviceMemoryProperties shown = {};
    types_.properties(shown);
    const bool     cached = guest_type < shown.memoryTypeCount &&
                        (shown.memoryTypes[guest_type].propertyFlags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0u;
    const uint32_t caching = cached ? AV_MEMORY_WRITE_BACK : AV_MEMORY_WRITE_COMBINED;
    if (source_->place(reinterpret_cast<uint64_t>(imports_), memory, guest_type, size, caching, descriptor.fd()) !=
        Status::ok) {
        lines_.write("placed memory the memory source would not keep; refused");
        return false;
    }
    return true;
}

bool VulkanBackend::imports_nothing(const void *next) const
{
    AV_SCOPE("VulkanBackend::imports_nothing");
    for (const auto *node = static_cast<const VkBaseInStructure *>(next); node != nullptr; node = node->pNext)
        if (node->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR ||
            node->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT)
            return false;
    return true;
}

bool VulkanBackend::adopt(SourceMemory &memory, const BlobRole &role, uint64_t &handle)
{
    AV_SCOPE("VulkanBackend::adopt");
    handle = 0u;
    GuestDevice *const owner = importer_of(role.device());
    if (owner == nullptr) {
        LogLine(lines_).text("a guest memory blob named no device of this session that imports it: device ").number(role.device()).write();
        return false;
    }
    uint64_t made = 0u;
    uint32_t preferred = max_memory_types;
    uint32_t listed = 0u;
    uint32_t admitted = 0u;
    {
        OwnedFd probe;
        if (!memory.share(probe)) return false;
        preferred = owner->import_type(memory, probe.fd());
        listed = owner->memory().dmabuf_types(probe.fd());
        admitted = owner->memory().admitted(probe.fd(), ~0u);
    }
    bool imported = false;
    for (uint32_t pass = 0u; pass < 3u && !imported; pass++) {
        for (uint32_t type = 0u; type < max_memory_types && !imported; type++) {
            const bool wanted = pass == 0u ? type == preferred : pass == 1u ? (listed & (1u << type)) != 0u : true;
            if (!wanted || (pass != 0u && (type == preferred || (admitted & (1u << type)) == 0u))) continue;
            OwnedFd descriptor;
            if (!memory.share(descriptor)) return false;
            imported = owner->memory().import_dmabuf(descriptor, memory.size(), type, made);
        }
    }
    if (!imported) {
        LogLine(lines_).text("a guest memory blob of ").number(memory.size()).text(" bytes could not be imported by the host driver: dma-buf types ").number(listed).text(", preferred ").number(preferred).text(", host pointer ").number(reinterpret_cast<uint64_t>(memory.pointer()) & 0xFFFu).write();
        return false;
    }
    if (!kept_on(*owner, made)) {
        owner->memory().release(made);
        return false;
    }
    if (bindable_.note(made, memory.size()) != Status::ok) {
        static_cast<void>(forgot(made));
        owner->memory().release(made);
        return false;
    }
    handle = made;
    return true;
}

bool VulkanBackend::export_object(uint32_t kind, uint64_t wire_handle, SharedPayload &payload)
{
    AV_SCOPE("VulkanBackend::export_object");
    payload.drop();
    const bool fence = kind == AV_SHARED_MONITORED_FENCE || kind == AV_SHARED_NATIVE_FENCE;
    if (!fence && kind != AV_SHARED_MEMORY) return false;
    if (!holds_as(wire_handle, fence ? vkproto::HandleKind::semaphore : vkproto::HandleKind::device_memory)) return false;
    GuestDevice *const owner = owner_of(wire_handle);
    if (owner == nullptr) return false;
    return fence ? owner->memory().export_semaphore(wire_handle, payload)
                 : owner->memory().share_memory(wire_handle, payload);
}

bool VulkanBackend::import_object(uint32_t kind, const SharedPayload &payload, uint64_t size,
                                  const SharedImageShape &shape, uint64_t into,
                                  uint64_t &wire_handle, uint64_t &detail)
{
    AV_SCOPE("VulkanBackend::import_object");
    wire_handle = 0u;
    detail = 0u;
    if (!payload.held() || into == 0u) return false;
    if (kind == AV_SHARED_MONITORED_FENCE || kind == AV_SHARED_NATIVE_FENCE)
        return import_payload(payload, into, wire_handle, detail);
    const int fd = payload.dma_buf();
    if (kind != AV_SHARED_MEMORY || size == 0u || fd < 0 || !shape.rows()) return false;
    GuestDevice *const device = device_of(into);
    return device != nullptr && import_memory(*device, fd, size, wire_handle);
}

bool VulkanBackend::import_memory(GuestDevice &device, int fd, uint64_t size, uint64_t &wire_handle)
{
    AV_SCOPE("VulkanBackend::import_memory");
    const uint32_t listed = device.memory().dmabuf_types(fd);
    const uint32_t candidates[2] = {device.memory().admitted(fd, listed), device.memory().admitted(fd, ~listed)};
    uint64_t       bytes = 0u;
    bool           imported = false;
    for (uint32_t pass = 0u; pass < 2u && !imported; pass++) {
        for (uint32_t left = candidates[pass]; left != 0u && !imported;) {
            const uint32_t type = device.memory().import_type(left);
            if (type >= max_memory_types) break;
            imported = device.memory().import_shared_memory(fd, size, type, wire_handle, bytes);
            left &= ~(1u << type);
        }
    }
    if (!imported) { AV_UNTESTABLE("no host driver here refuses an import"); return false; }
    if (kept_on(device, wire_handle)) {
        if (bindable_.note(wire_handle, bytes) == Status::ok &&
            dedicated_.keep_payload(wire_handle, fd, bytes) == Status::ok)
            return true;
        static_cast<void>(forgot(wire_handle));
    }
    device.memory().release(wire_handle);
    wire_handle = 0u;
    return false;
}

bool VulkanBackend::import_payload(const SharedPayload &payload, uint64_t into, uint64_t &wire_handle,
                                   uint64_t &detail)
{
    AV_SCOPE("VulkanBackend::import_payload");
    if (!holds_as(into, vkproto::HandleKind::semaphore)) return false;
    GuestDevice *const owner = owner_of(into);
    if (owner == nullptr || !owner->memory().import_semaphore_payload(payload, into)) return false;
    wire_handle = into;
    detail = guest_semaphore;
    return true;
}

// The server makes every device through the physical device vkCreateDevice named, so a device's parent is its own
// physical device, alive for as long as the device is.
VkPhysicalDevice VulkanBackend::physical_of(uint64_t device) const
{
    AV_SCOPE("VulkanBackend::physical_of");
    return reinterpret_cast<VkPhysicalDevice>(handles_.parent_of(device));
}

GuestDevice *VulkanBackend::device_of(uint64_t device)
{
    AV_SCOPE("VulkanBackend::device_of");
    if (device == 0u) return nullptr;
    return devices_.find_if(
        [device](const GuestDevice &made) { return reinterpret_cast<uint64_t>(made.device()) == device; });
}

PFN_vkVoidFunction VulkanBackend::device_entry(uint64_t handle, vkproto::DeviceEntry entry)
{
    AV_SCOPE("VulkanBackend::device_entry");
    const GuestDevice *const owner =
        handle == entry_owner_.handle_ ? entry_owner_.device_ : device_of(owning_device(handle));
    return owner != nullptr ? owner->entry(entry) : nullptr;
}

// Asked on every call rather than kept: an instance's entry points are only ever wanted for its physical devices'
// queries, and nothing kept can then outlive the instance.
PFN_vkVoidFunction VulkanBackend::instance_entry(uint64_t handle, const char *name)
{
    AV_SCOPE("VulkanBackend::instance_entry");
    const uint64_t instance = owning(handle, VulkanObjectKind::instance);
    return instance != 0u ? ::vkGetInstanceProcAddr(reinterpret_cast<VkInstance>(instance), name) : nullptr;
}

// Reached when the driver answered no entry point for a command of an extension the object enabled, or through an
// object that ended: the work or answer the command carried would be dropped unseen, so the device is lost instead.
void VulkanBackend::unresolved(const char *name)
{
    AV_SCOPE("VulkanBackend::unresolved");
    LogLine(lines_).text("an extension command reached no entry point of the object it names: ").text(name).text("; the device is lost").write();
    lost_ = true;
}

GuestDevice *VulkanBackend::importer_of(uint64_t device)
{
    AV_SCOPE("VulkanBackend::importer_of");
    GuestDevice *const named = device_of(device);
    return named != nullptr && named->memory().imports() ? named : nullptr;
}

GuestDevice *VulkanBackend::owner_of(uint64_t made)
{
    AV_SCOPE("VulkanBackend::owner_of");
    return handles_.holds(made) ? device_of(handles_.parent_of(made)) : nullptr;
}

bool VulkanBackend::kept_on(const GuestDevice &device, uint64_t made)
{
    AV_SCOPE("VulkanBackend::kept_on");
    return handles_.remember(made, object_kind(vkproto::HandleKind::device_memory),
                             reinterpret_cast<uint64_t>(device.device()), 0u) == Status::ok;
}

bool VulkanBackend::share_held(uint64_t memory) const
{
    AV_SCOPE("VulkanBackend::share_held");
    // Only memory imported from a share keeps its payload; the share's holder is its one owner.
    return dedicated_.payload(memory) >= 0;
}

GuestDevice *VulkanBackend::forgot(uint64_t made)
{
    AV_SCOPE("VulkanBackend::forgot");
    GuestDevice *const owner = owner_of(made);
    bindable_.forget(made);
    dedicated_.drop_payload(made);
    if (handles_.holds(made)) handles_.forget(made);
    buffer_device_ = BufferDevice{};
    return owner;
}

void VulkanBackend::release_object(uint32_t kind, uint64_t wire_handle, uint64_t detail)
{
    AV_SCOPE("VulkanBackend::release_object");
    if (detail == guest_semaphore) return;
    const uint64_t device = handles_.holds(wire_handle) ? handles_.parent_of(wire_handle) : 0u;
    GuestDevice *const owner = forgot(wire_handle);
    if (owner == nullptr) return;
    guard_.destroy(kind == AV_SHARED_MEMORY ? VulkanDestroyKind::imported_memory : VulkanDestroyKind::imported_semaphore,
                   device, 0u, wire_handle);
}

void VulkanBackend::abandon(const SourceMemory &, uint64_t handle)
{
    AV_SCOPE("VulkanBackend::abandon");
    const uint64_t device = handles_.holds(handle) ? handles_.parent_of(handle) : 0u;
    GuestDevice *const owner = forgot(handle);
    if (owner != nullptr) guard_.destroy(VulkanDestroyKind::imported_memory, device, 0u, handle);
}

void VulkanBackend::unbind_arena(const SourceMemory &)
{
    AV_SCOPE("VulkanBackend::unbind_arena");
}

void VulkanBackend::retire_arena(const SourceMemory &)
{
    AV_SCOPE("VulkanBackend::retire_arena");
}

bool VulkanBackend::poll()
{
    AV_SCOPE("VulkanBackend::poll");
    parked_.service();
    return parked_.pending() || lost_;
}

void VulkanBackend::bind_signal(void (*signal)(void *context), void *context)
{
    AV_SCOPE("VulkanBackend::bind_signal");
    if (signal != nullptr) fence_watch_.bind(signal, context);
    else fence_watch_.unbind();
}

void VulkanBackend::gpu_progress(uint64_t &marked, uint64_t &reached) const
{
    AV_SCOPE("VulkanBackend::gpu_progress");
    marked = 0u;
    reached = 0u;
}

bool VulkanBackend::drain(TeardownBudget &budget)
{
    AV_SCOPE("VulkanBackend::drain");
    parked_.drop_all();
    return guard_.drain(budget);
}

void VulkanBackend::await_batch()
{
    AV_SCOPE("VulkanBackend::await_batch");
}

void VulkanBackend::end_batch()
{
    AV_SCOPE("VulkanBackend::end_batch");
    parked_.service();
    guard_.end_batch();
}

bool VulkanBackend::lose_device()
{
    AV_SCOPE("VulkanBackend::lose_device");
    bool every = devices_.live() != 0u;
    devices_.for_each([&every](const GuestDevice &device) { every = device.lose() && every; });
    return every;
}

bool VulkanBackend::lost() const
{
    AV_SCOPE("VulkanBackend::lost");
    return lost_ || guard_.lost();
}

void VulkanBackend::let_go(uint64_t raw, VulkanObjectKind kind)
{
    AV_SCOPE("VulkanBackend::let_go");
    if (kind == VulkanObjectKind::device) end_device(raw);
    else end_instance(raw);
}

void VulkanBackend::leave_device()
{
    AV_SCOPE("VulkanBackend::leave_device");
    close_books();
    heap_.bind(nullptr, UINT64_MAX);
}

void VulkanBackend::let_go_of_thread()
{
    AV_SCOPE("VulkanBackend::let_go_of_thread");
}

void VulkanBackend::use_host_ram(ByteLedger *ledger, uint64_t limit)
{
    AV_SCOPE("VulkanBackend::use_host_ram");
    heap_.bind(ledger, limit);
}

void VulkanBackend::lease_from(SessionLease *lease)
{
    AV_SCOPE("VulkanBackend::lease_from");
    vram_.reserve_from(lease);
}

void VulkanBackend::shut_down()
{
    AV_SCOPE("VulkanBackend::shut_down");
    fence_watch_.unbind();
    parked_.drop_all();
    host_waits_.clear();
    bound_buffers_.clear();
    passes_.clear();
    bound_.clear();
    dynamic_ranges_.clear();
    handles_.release_all(release_order, sizeof release_order / sizeof release_order[0],
                         [this](uint64_t raw, VulkanObjectKind kind, uint64_t &, uint32_t) { let_go(raw, kind); });
    buffer_device_ = BufferDevice{};
    close_books();
    progress_.reset();
    timeline_waits_.clear();
    templates_.clear();
    sparse_.clear();
    layouts_.clear();
    families_.clear();
    lost_ = false;
    devices_leaked_ = false;
    imports_ = nullptr;
    types_learnt_ = false;
    limits_learnt_ = false;
    descriptor_bytes_ = 0u;
    gpu_ = nullptr;
    driver_ = {};
    ran_ = 0u;
}

uint64_t VulkanBackend::ran() const
{
    AV_SCOPE("VulkanBackend::ran");
    return ran_;
}

}
