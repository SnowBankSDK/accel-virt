#include "core/log/driver_log.hpp"
#include "executor/vulkan/vulkan_backend.hpp"
#include "harness/executor/vulkan_backend_probe.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstring>

using av::VulkanBackend;
using av::VulkanBackendProbe;
using HandleKind = av::vkproto::HandleKind;

namespace {

std::uint64_t invented = 0x10000u;

template <typename H>
H as_handle(std::uint64_t raw)
{ H handle = VK_NULL_HANDLE;
  std::memcpy(&handle, &raw, sizeof handle);
  return handle; }

template <typename H>
std::uint64_t as_wire(H handle)
{ std::uint64_t raw = 0u;
  std::memcpy(&raw, &handle, sizeof handle);
  return raw; }

constexpr std::uint64_t physical = 0x200u;
constexpr std::uint64_t device = 0x300u;
constexpr std::uint64_t set = 0x800u;
constexpr std::uint64_t view = 0x900u;
constexpr std::uint64_t forged = 0x7777u;
constexpr std::uint64_t pool = 0xA00u;

bool          layouts_supported = true;
std::uint32_t layouts_made = 0u;
std::uint32_t templates_made = 0u;
std::uint32_t sets_made = 0u;
std::uint32_t updates_sent = 0u;
std::uint32_t pushes_sent = 0u;
std::uint32_t offsets_asked = 0u;
std::uint32_t pipeline_layouts_made = 0u;
std::uint32_t shaders_made = 0u;
std::uint32_t execution_sets_made = 0u;

const std::uint32_t compute_nop[] = {
    0x07230203u, 0x00010600u, 0x00070000u, 0x00000005u, 0x00000000u, 0x00020011u, 0x00000001u, 0x0003000eu,
    0x00000000u, 0x00000001u, 0x0005000fu, 0x00000005u, 0x00000001u, 0x6e69616du, 0x00000000u, 0x00060010u,
    0x00000001u, 0x00000011u, 0x00000001u, 0x00000001u, 0x00000001u, 0x00020013u, 0x00000002u, 0x00030021u,
    0x00000003u, 0x00000002u, 0x00050036u, 0x00000002u, 0x00000001u, 0x00000000u, 0x00000003u, 0x000200f8u,
    0x00000004u, 0x000100fdu, 0x00010038u};

class Rig {
public:
    Rig() : sink_(), lines_(sink_, "vulkan: "), backend_(lines_), probe_(backend_)
    {
        backend_.made(HandleKind::physical_device, physical);
        backend_.made_through(physical);
        backend_.made(HandleKind::device, device);
        backend_.made_through(device);
        backend_.made(HandleKind::descriptor_set, set);
        backend_.made(HandleKind::descriptor_pool, pool);
        backend_.made(HandleKind::image_view, view);
        backend_.made_through(0u);
        CHECK(probe_.serve_device(device) == av::Status::ok);
    }
    ~Rig() { backend_.shut_down(); }

    VkDescriptorSetLayout layout(std::uint32_t binding, bool immutable, VkDescriptorSetLayoutCreateFlags flags = 0u)
    { const VkSampler samplers[1] = {};
      VkDescriptorSetLayoutBinding named = {};
      named.binding = binding;
      named.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      named.descriptorCount = 1u;
      named.pImmutableSamplers = immutable ? samplers : nullptr;
      return layout_of(&named, 1u, flags); }

    VkDescriptorSetLayout layout_of(const VkDescriptorSetLayoutBinding *bindings, std::uint32_t count,
                                    VkDescriptorSetLayoutCreateFlags flags = 0u, const void *next = nullptr)
    { VkDescriptorSetLayoutCreateInfo create = {};
      create.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
      create.pNext = next;
      create.flags = flags;
      create.bindingCount = count;
      create.pBindings = bindings;
      VkDescriptorSetLayout made = VK_NULL_HANDLE;
      CHECK_EQ(static_cast<int>(backend_.on_vkCreateDescriptorSetLayout(host(), &create, nullptr, &made)),
               static_cast<int>(VK_SUCCESS));
      backend_.made_through(device);
      backend_.made(HandleKind::descriptor_set_layout, as_wire(made));
      backend_.made_through(0u);
      return made; }

    VkResult allocate(VkDescriptorSetLayout set_layout, VkDescriptorSet &made, const void *next = nullptr)
    { VkDescriptorSetAllocateInfo info = {};
      info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
      info.pNext = next;
      info.descriptorPool = as_handle<VkDescriptorPool>(pool);
      info.descriptorSetCount = 1u;
      info.pSetLayouts = &set_layout;
      made = VK_NULL_HANDLE;
      const VkResult result = backend_.on_vkAllocateDescriptorSets(host(), &info, &made);
      if (result == VK_SUCCESS) {
          backend_.made_through(pool);
          backend_.made(HandleKind::descriptor_set, as_wire(made));
          backend_.made_through(0u);
      }
      return result; }

    VkDescriptorSet set_of(VkDescriptorSetLayout set_layout)
    { VkDescriptorSet made = VK_NULL_HANDLE;
      CHECK_EQ(static_cast<int>(allocate(set_layout, made)), static_cast<int>(VK_SUCCESS));
      return made; }

    VkPipelineLayout pipeline(VkDescriptorSetLayout set_layout)
    { VkPipelineLayoutCreateInfo create = {};
      create.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
      create.setLayoutCount = 1u;
      create.pSetLayouts = &set_layout;
      VkPipelineLayout made = VK_NULL_HANDLE;
      CHECK_EQ(static_cast<int>(backend_.on_vkCreatePipelineLayout(host(), &create, nullptr, &made)),
               static_cast<int>(VK_SUCCESS));
      return made; }

    VkResult try_template(VkDescriptorUpdateTemplateType type, VkDescriptorSetLayout set_layout,
                          VkPipelineLayout pipeline_layout, const VkDescriptorUpdateTemplateEntry &entry,
                          VkDescriptorUpdateTemplate &made)
    { VkDescriptorUpdateTemplateCreateInfo create = {};
      create.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO;
      create.descriptorUpdateEntryCount = 1u;
      create.pDescriptorUpdateEntries = &entry;
      create.templateType = type;
      create.descriptorSetLayout = set_layout;
      create.pipelineLayout = pipeline_layout;
      made = VK_NULL_HANDLE;
      return backend_.on_vkCreateDescriptorUpdateTemplate(host(), &create, nullptr, &made); }

    VkDescriptorUpdateTemplate make_template(VkDescriptorUpdateTemplateType type, VkDescriptorSetLayout set_layout,
                                             VkPipelineLayout pipeline_layout, std::uint32_t binding)
    { VkDescriptorUpdateTemplateEntry entry = {};
      entry.dstBinding = binding;
      entry.descriptorCount = 1u;
      entry.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      VkDescriptorUpdateTemplate made = VK_NULL_HANDLE;
      CHECK_EQ(static_cast<int>(try_template(type, set_layout, pipeline_layout, entry, made)),
               static_cast<int>(VK_SUCCESS));
      return made; }

    bool update(VkDescriptorUpdateTemplate made, std::uint64_t sampler, std::uint64_t named_set)
    { VkDescriptorImageInfo info = {};
      info.imageView = as_handle<VkImageView>(view);
      info.sampler = as_handle<VkSampler>(sampler);
      return probe_.template_named(made, &info, named_set, device); }

    bool push(VkDescriptorUpdateTemplate made, std::uint64_t sampler, VkPipelineLayout through)
    { VkDescriptorImageInfo info = {};
      info.imageView = as_handle<VkImageView>(view);
      info.sampler = as_handle<VkSampler>(sampler);
      return probe_.template_pushed(made, &info, as_wire(through), 0u); }

    VkDevice host() const { return as_handle<VkDevice>(device); }
    av::RecordingLog &sink() { return sink_; }
    VulkanBackend    &backend() { return backend_; }
    VulkanBackendProbe &probe() { return probe_; }

    // A command buffer of the device, from a pool of it, so what it records reaches the device's own entry points.
    VkCommandBuffer recorder()
    { constexpr std::uint64_t command_pool = 0xC00u;
      constexpr std::uint64_t command_buffer = 0xB00u;
      backend_.made_through(device);
      backend_.made(HandleKind::command_pool, command_pool);
      backend_.made_through(command_pool);
      backend_.made(HandleKind::command_buffer, command_buffer);
      backend_.made_through(0u);
      return as_handle<VkCommandBuffer>(command_buffer); }

private:
    av::RecordingLog   sink_;
    av::DriverLog      lines_;
    VulkanBackend      backend_;
    VulkanBackendProbe probe_;
};

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{ properties->properties = {};
  properties->properties.limits.maxBoundDescriptorSets = 8u;
  properties->properties.limits.maxPushConstantsSize = 256u; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo *,
                                                           const VkAllocationCallbacks *, VkDescriptorSetLayout *out)
{ layouts_made++;
  invented += 0x100u;
  *out = as_handle<VkDescriptorSetLayout>(invented);
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo *,
                                                      const VkAllocationCallbacks *, VkPipelineLayout *out)
{ pipeline_layouts_made++;
  invented += 0x100u;
  *out = as_handle<VkPipelineLayout>(invented);
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorUpdateTemplate(VkDevice, const VkDescriptorUpdateTemplateCreateInfo *,
                                                                const VkAllocationCallbacks *,
                                                                VkDescriptorUpdateTemplate *out)
{ templates_made++;
  invented += 0x100u;
  *out = as_handle<VkDescriptorUpdateTemplate>(invented);
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice, const VkAllocationCallbacks *)
{}

VKAPI_ATTR void VKAPI_CALL vkGetDescriptorSetLayoutSupport(VkDevice, const VkDescriptorSetLayoutCreateInfo *,
                                                           VkDescriptorSetLayoutSupport *support)
{ support->supported = layouts_supported ? VK_TRUE : VK_FALSE; }

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo *info,
                                                        VkDescriptorSet *sets)
{ for (std::uint32_t index = 0u; index < info->descriptorSetCount; index++) {
      sets_made++;
      invented += 0x100u;
      sets[index] = as_handle<VkDescriptorSet>(invented);
  }
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, uint32_t, const VkWriteDescriptorSet *, uint32_t,
                                                  const VkCopyDescriptorSet *)
{ updates_sent++; }

static VKAPI_ATTR void VKAPI_CALL push_descriptors(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t,
                                                   uint32_t, const VkWriteDescriptorSet *)
{ pushes_sent++; }

static VKAPI_ATTR void VKAPI_CALL binding_offset(VkDevice, VkDescriptorSetLayout, uint32_t, VkDeviceSize *offset)
{ offsets_asked++;
  *offset = 0x40u; }

static VKAPI_ATTR VkResult VKAPI_CALL create_shaders(VkDevice, uint32_t count, const VkShaderCreateInfoEXT *,
                                                    const VkAllocationCallbacks *, VkShaderEXT *shaders)
{ for (uint32_t at = 0u; at < count; at++) {
      shaders_made++;
      invented += 0x100u;
      shaders[at] = as_handle<VkShaderEXT>(invented);
  }
  return VK_SUCCESS; }

static VKAPI_ATTR VkResult VKAPI_CALL create_execution_set(VkDevice, const VkIndirectExecutionSetCreateInfoEXT *,
                                                          const VkAllocationCallbacks *, VkIndirectExecutionSetEXT *out)
{ execution_sets_made++;
  invented += 0x100u;
  *out = as_handle<VkIndirectExecutionSetEXT>(invented);
  return VK_SUCCESS; }

static VKAPI_ATTR void VKAPI_CALL destroy_execution_set(VkDevice, VkIndirectExecutionSetEXT, const VkAllocationCallbacks *)
{}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *name)
{ if (std::strcmp(name, "vkCmdPushDescriptorSetKHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&push_descriptors);
  if (std::strcmp(name, "vkCreateShadersEXT") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&create_shaders);
  if (std::strcmp(name, "vkCreateIndirectExecutionSetEXT") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&create_execution_set);
  if (std::strcmp(name, "vkDestroyIndirectExecutionSetEXT") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&destroy_execution_set);
  if (std::strcmp(name, "vkGetDescriptorSetLayoutBindingOffsetEXT") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(&binding_offset);
  return nullptr; }

}

TEST(vulkan_backend_layouts, a_template_made_from_a_layout_with_an_immutable_sampler_updates_with_any_sampler)
{ Rig rig;
  const VkDescriptorSetLayout fixed = rig.layout(0u, true);
  const VkDescriptorSet allocated = rig.set_of(fixed);
  const VkDescriptorUpdateTemplate made =
      rig.make_template(VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET, fixed, VK_NULL_HANDLE, 0u);
  CHECK(rig.update(made, forged, as_wire(allocated)));
  CHECK_EQ(rig.sink().lines(), 0u); }

TEST(vulkan_backend_layouts, a_template_made_from_a_layout_without_immutable_samplers_refuses_a_sampler_nothing_made)
{ Rig rig;
  const VkDescriptorSetLayout loose = rig.layout(0u, false);
  const VkDescriptorSet allocated = rig.set_of(loose);
  const VkDescriptorUpdateTemplate made =
      rig.make_template(VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET, loose, VK_NULL_HANDLE, 0u);
  CHECK(!rig.update(made, forged, as_wire(allocated)));
  CHECK_EQ(rig.sink().lines(), 1u); }

TEST(vulkan_backend_layouts, a_push_template_finds_the_immutable_samplers_through_its_pipeline_layout_and_set)
{ Rig rig;
  const VkDescriptorSetLayout fixed = rig.layout(2u, true, VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR);
  const VkPipelineLayout through = rig.pipeline(fixed);
  const VkDescriptorUpdateTemplate made =
      rig.make_template(VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR, VK_NULL_HANDLE, through, 2u);
  CHECK(rig.push(made, forged, through)); }

TEST(vulkan_backend_layouts, a_layout_destroyed_before_the_template_is_used_leaves_the_template_as_it_was_made)
{ Rig rig;
  const VkDescriptorSetLayout fixed = rig.layout(0u, true);
  const VkDescriptorSet allocated = rig.set_of(fixed);
  const VkDescriptorUpdateTemplate made =
      rig.make_template(VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET, fixed, VK_NULL_HANDLE, 0u);
  rig.backend().ended(as_wire(fixed));
  CHECK(rig.update(made, forged, as_wire(allocated))); }

namespace {

VkDescriptorSetLayoutBinding binding_of(std::uint32_t binding, VkDescriptorType type, std::uint32_t count)
{ return VkDescriptorSetLayoutBinding{binding, type, count, VK_SHADER_STAGE_ALL, nullptr}; }

VkWriteDescriptorSet write_of(VkDescriptorSet target, std::uint32_t binding, std::uint32_t element, std::uint32_t count,
                              VkDescriptorType type)
{ static VkDescriptorImageInfo images[8] = {};
  for (VkDescriptorImageInfo &info : images) info.imageView = as_handle<VkImageView>(view);
  VkWriteDescriptorSet write = {};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = target;
  write.dstBinding = binding;
  write.dstArrayElement = element;
  write.descriptorCount = count;
  write.descriptorType = type;
  write.pImageInfo = images;
  return write; }

}

TEST(vulkan_backend_layouts, a_layout_the_driver_does_not_support_or_the_spec_forbids_is_refused_before_the_driver_makes_it)
{ Rig rig;
  const VkDescriptorSetLayoutBinding twice[2] = {binding_of(1u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1u),
                                                 binding_of(1u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1u)};
  VkDescriptorSetLayoutCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  create.bindingCount = 2u;
  create.pBindings = twice;
  const std::uint32_t before = layouts_made;
  VkDescriptorSetLayout made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateDescriptorSetLayout(rig.host(), &create, nullptr, &made)),
           static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  create.bindingCount = 1u;
  layouts_supported = false;
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateDescriptorSetLayout(rig.host(), &create, nullptr, &made)),
           static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  layouts_supported = true;
  CHECK_EQ(layouts_made, before);
  CHECK_EQ(static_cast<int>(rig.backend().on_vkCreateDescriptorSetLayout(rig.host(), &create, nullptr, &made)),
           static_cast<int>(VK_SUCCESS));
  CHECK_EQ(layouts_made, before + 1u); }

TEST(vulkan_backend_layouts, a_template_whose_entry_its_layout_does_not_hold_is_refused_before_the_driver_makes_it)
{ Rig rig;
  const VkDescriptorSetLayout loose = rig.layout(0u, false);
  const std::uint32_t before = templates_made;
  VkDescriptorUpdateTemplateEntry entry = {};
  entry.descriptorCount = 0xFFFFFFFFu;
  entry.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  VkDescriptorUpdateTemplate made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.try_template(VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET, loose, VK_NULL_HANDLE,
                                             entry, made)),
           static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  entry.descriptorCount = 1u;
  entry.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  CHECK_EQ(static_cast<int>(rig.try_template(VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET, loose, VK_NULL_HANDLE,
                                             entry, made)),
           static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  entry.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  const VkPipelineLayout through = rig.pipeline(loose);
  CHECK_EQ(static_cast<int>(rig.try_template(VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR, VK_NULL_HANDLE,
                                             through, entry, made)),
           static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(static_cast<int>(rig.try_template(VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET,
                                             as_handle<VkDescriptorSetLayout>(forged), VK_NULL_HANDLE, entry, made)),
           static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(templates_made, before);
  CHECK_EQ(static_cast<int>(rig.try_template(VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET, loose, VK_NULL_HANDLE,
                                             entry, made)),
           static_cast<int>(VK_SUCCESS));
  CHECK_EQ(templates_made, before + 1u); }

TEST(vulkan_backend_layouts, sets_of_an_unknown_or_push_layout_or_with_too_many_variable_descriptors_are_refused_before_the_driver)
{ Rig rig;
  const VkDescriptorSetLayoutBinding varied[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 8u)};
  const VkDescriptorBindingFlags varies[1] = {VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT};
  VkDescriptorSetLayoutBindingFlagsCreateInfo flags = {};
  flags.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
  flags.bindingCount = 1u;
  flags.pBindingFlags = varies;
  const VkDescriptorSetLayout variable = rig.layout_of(varied, 1u, 0u, &flags);
  const VkDescriptorSetLayout pushed = rig.layout(0u, false, VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR);
  const std::uint32_t before = sets_made;
  VkDescriptorSet made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(rig.allocate(as_handle<VkDescriptorSetLayout>(forged), made)),
           static_cast<int>(VK_ERROR_OUT_OF_POOL_MEMORY));
  CHECK_EQ(static_cast<int>(rig.allocate(pushed, made)), static_cast<int>(VK_ERROR_OUT_OF_POOL_MEMORY));
  std::uint32_t counts[2] = {9u, 1u};
  VkDescriptorSetVariableDescriptorCountAllocateInfo variable_counts = {};
  variable_counts.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO;
  variable_counts.descriptorSetCount = 1u;
  variable_counts.pDescriptorCounts = counts;
  CHECK_EQ(static_cast<int>(rig.allocate(variable, made, &variable_counts)),
           static_cast<int>(VK_ERROR_OUT_OF_POOL_MEMORY));
  variable_counts.descriptorSetCount = 2u;
  counts[0] = 2u;
  CHECK_EQ(static_cast<int>(rig.allocate(variable, made, &variable_counts)),
           static_cast<int>(VK_ERROR_OUT_OF_POOL_MEMORY));
  CHECK_EQ(sets_made, before);
  CHECK_EQ(rig.sink().lines(), 4u);
  variable_counts.descriptorSetCount = 1u;
  CHECK_EQ(static_cast<int>(rig.allocate(variable, made, &variable_counts)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(sets_made, before + 1u);
  updates_sent = 0u;
  VkWriteDescriptorSet write = write_of(made, 0u, 1u, 1u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
  rig.backend().on_vkUpdateDescriptorSets(rig.host(), 1u, &write, 0u, nullptr);
  CHECK_EQ(updates_sent, 1u);
  write.dstArrayElement = 2u;
  rig.backend().on_vkUpdateDescriptorSets(rig.host(), 1u, &write, 0u, nullptr);
  CHECK_EQ(updates_sent, 1u); }

TEST(vulkan_backend_layouts, a_write_or_copy_its_sets_do_not_hold_never_reaches_the_driver)
{ Rig rig;
  const VkDescriptorSetLayoutBinding bindings[3] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2u),
                                                    binding_of(1u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2u),
                                                    binding_of(2u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 2u)};
  const VkDescriptorSetLayout layout = rig.layout_of(bindings, 3u);
  const VkDescriptorSet first = rig.set_of(layout);
  const VkDescriptorSet second = rig.set_of(layout);
  updates_sent = 0u;
  VkWriteDescriptorSet past = write_of(first, 0u, 1u, 4u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
  VkWriteDescriptorSet retyped = write_of(first, 0u, 0u, 1u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
  VkWriteDescriptorSet bare = write_of(first, 2u, 0u, 1u, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR);
  VkWriteDescriptorSet stray = write_of(as_handle<VkDescriptorSet>(forged), 0u, 0u, 1u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
  rig.backend().on_vkUpdateDescriptorSets(rig.host(), 1u, &past, 0u, nullptr);
  rig.backend().on_vkUpdateDescriptorSets(rig.host(), 1u, &retyped, 0u, nullptr);
  rig.backend().on_vkUpdateDescriptorSets(rig.host(), 1u, &bare, 0u, nullptr);
  rig.backend().on_vkUpdateDescriptorSets(rig.host(), 1u, &stray, 0u, nullptr);
  CHECK_EQ(updates_sent, 0u);
  VkCopyDescriptorSet copy = {};
  copy.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET;
  copy.srcSet = first;
  copy.dstSet = second;
  copy.descriptorCount = 0xFFFFFFFFu;
  rig.backend().on_vkUpdateDescriptorSets(rig.host(), 0u, nullptr, 1u, &copy);
  copy.srcArrayElement = 1u;
  copy.descriptorCount = 3u;
  copy.dstBinding = 1u;
  rig.backend().on_vkUpdateDescriptorSets(rig.host(), 0u, nullptr, 1u, &copy);
  copy.dstBinding = 2u;
  copy.descriptorCount = 1u;
  rig.backend().on_vkUpdateDescriptorSets(rig.host(), 0u, nullptr, 1u, &copy);
  CHECK_EQ(updates_sent, 0u);
  VkWriteDescriptorSet rolled = write_of(first, 0u, 1u, 3u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
  rig.backend().on_vkUpdateDescriptorSets(rig.host(), 1u, &rolled, 0u, nullptr);
  CHECK_EQ(updates_sent, 1u);
  copy.dstBinding = 0u;
  copy.descriptorCount = 3u;
  rig.backend().on_vkUpdateDescriptorSets(rig.host(), 0u, nullptr, 1u, &copy);
  CHECK_EQ(updates_sent, 2u);
  CHECK(rig.probe().guard().described(as_wire(second), 0u, 0u, view));
  CHECK(rig.probe().guard().described(as_wire(second), 1u, 0u, view));
  CHECK(!rig.probe().guard().described(as_wire(second), 1u, 1u, view)); }

TEST(vulkan_backend_layouts, a_push_of_descriptors_its_push_layout_does_not_hold_never_reaches_the_driver)
{ Rig rig;
  const VkDescriptorSetLayoutBinding bindings[1] = {binding_of(0u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2u)};
  const VkDescriptorSetLayout pushed =
      rig.layout_of(bindings, 1u, VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR);
  const VkDescriptorSetLayout plain = rig.layout_of(bindings, 1u);
  const VkPipelineLayout through = rig.pipeline(pushed);
  const VkPipelineLayout plain_through = rig.pipeline(plain);
  const VkCommandBuffer  recording = rig.recorder();
  pushes_sent = 0u;
  VkWriteDescriptorSet write = write_of(VK_NULL_HANDLE, 0u, 1u, 2u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
  rig.backend().on_vkCmdPushDescriptorSetKHR(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, through, 0u, 1u, &write);
  write.dstArrayElement = 0u;
  rig.backend().on_vkCmdPushDescriptorSetKHR(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, through, 1u, 1u, &write);
  rig.backend().on_vkCmdPushDescriptorSetKHR(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, plain_through, 0u, 1u, &write);
  CHECK_EQ(pushes_sent, 0u);
  rig.backend().on_vkCmdPushDescriptorSetKHR(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, through, 0u, 1u, &write);
  CHECK_EQ(pushes_sent, 1u); }

TEST(vulkan_backend_layouts, the_offset_of_a_binding_its_layout_does_not_hold_is_never_asked_of_the_driver)
{ Rig rig;
  const VkDescriptorSetLayout layout = rig.layout(3u, false);
  offsets_asked = 0u;
  VkDeviceSize offset = 7u;
  rig.backend().on_vkGetDescriptorSetLayoutBindingOffsetEXT(rig.host(), layout, 4u, &offset);
  CHECK_EQ(offset, 0u);
  rig.backend().on_vkGetDescriptorSetLayoutBindingOffsetEXT(rig.host(), as_handle<VkDescriptorSetLayout>(forged), 3u,
                                                            &offset);
  CHECK_EQ(offsets_asked, 0u);
  rig.backend().on_vkGetDescriptorSetLayoutBindingOffsetEXT(rig.host(), layout, 3u, &offset);
  CHECK_EQ(offsets_asked, 1u);
  CHECK_EQ(offset, 0x40u); }

namespace {

VkResult pipeline_layout_with(Rig &rig, const VkPushConstantRange *ranges, std::uint32_t count)
{ VkPipelineLayoutCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  create.pushConstantRangeCount = count;
  create.pPushConstantRanges = ranges;
  VkPipelineLayout made = as_handle<VkPipelineLayout>(forged);
  const VkResult result = rig.backend().on_vkCreatePipelineLayout(rig.host(), &create, nullptr, &made);
  CHECK(result == VK_SUCCESS || made == VK_NULL_HANDLE);
  return result; }

VkResult shader_with(Rig &rig, const VkDescriptorSetLayout *sets, std::uint32_t count, const VkPushConstantRange *ranges,
                     std::uint32_t range_count, VkShaderEXT &made)
{ VkShaderCreateInfoEXT create = {};
  create.sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT;
  create.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  create.codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT;
  create.codeSize = sizeof compute_nop;
  create.pCode = compute_nop;
  create.pName = "main";
  create.setLayoutCount = count;
  create.pSetLayouts = sets;
  create.pushConstantRangeCount = range_count;
  create.pPushConstantRanges = ranges;
  made = as_handle<VkShaderEXT>(forged);
  const VkResult result = rig.backend().on_vkCreateShadersEXT(rig.host(), 1u, &create, nullptr, &made);
  CHECK(result == VK_SUCCESS || made == VK_NULL_HANDLE);
  return result; }

VkResult execution_set_with(Rig &rig, VkShaderEXT shader, const VkDescriptorSetLayout *sets, std::uint32_t count,
                            const VkPushConstantRange *ranges, std::uint32_t range_count)
{ VkIndirectExecutionSetShaderLayoutInfoEXT layout = {};
  layout.sType = VK_STRUCTURE_TYPE_INDIRECT_EXECUTION_SET_SHADER_LAYOUT_INFO_EXT;
  layout.setLayoutCount = count;
  layout.pSetLayouts = sets;
  VkIndirectExecutionSetShaderInfoEXT shaders = {};
  shaders.sType = VK_STRUCTURE_TYPE_INDIRECT_EXECUTION_SET_SHADER_INFO_EXT;
  shaders.shaderCount = 1u;
  shaders.pInitialShaders = &shader;
  shaders.pSetLayoutInfos = &layout;
  shaders.maxShaderCount = 1u;
  shaders.pushConstantRangeCount = range_count;
  shaders.pPushConstantRanges = ranges;
  VkIndirectExecutionSetCreateInfoEXT create = {};
  create.sType = VK_STRUCTURE_TYPE_INDIRECT_EXECUTION_SET_CREATE_INFO_EXT;
  create.type = VK_INDIRECT_EXECUTION_SET_INFO_TYPE_SHADER_OBJECTS_EXT;
  create.info.pShaderInfo = &shaders;
  VkIndirectExecutionSetEXT made = VK_NULL_HANDLE;
  return rig.backend().on_vkCreateIndirectExecutionSetEXT(rig.host(), &create, nullptr, &made); }

}

TEST(vulkan_backend_layouts, a_pipeline_layout_whose_push_constants_leave_the_device_s_size_never_reaches_the_driver)
{ Rig rig;
  pipeline_layouts_made = 0u;
  const VkPushConstantRange whole[2] = {{VK_SHADER_STAGE_VERTEX_BIT, 0u, 128u}, {VK_SHADER_STAGE_FRAGMENT_BIT, 128u, 128u}};
  CHECK_EQ(static_cast<int>(pipeline_layout_with(rig, whole, 2u)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(pipeline_layouts_made, 1u);
  const VkPushConstantRange refused[] = {{VK_SHADER_STAGE_ALL, 0u, 0x10000u},     {VK_SHADER_STAGE_VERTEX_BIT, 4u, 256u},
                                         {VK_SHADER_STAGE_VERTEX_BIT, 256u, 4u},  {VK_SHADER_STAGE_VERTEX_BIT, 2u, 4u},
                                         {VK_SHADER_STAGE_VERTEX_BIT, 0u, 6u},    {0u, 0u, 4u},
                                         {VK_SHADER_STAGE_VERTEX_BIT, 0u, 0u},    {VK_SHADER_STAGE_VERTEX_BIT, 0xFFFFFFFCu, 8u}};
  for (const VkPushConstantRange &range : refused)
      CHECK_EQ(static_cast<int>(pipeline_layout_with(rig, &range, 1u)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(static_cast<int>(pipeline_layout_with(rig, nullptr, 1u)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  VkPushConstantRange many[33] = {};
  for (VkPushConstantRange &range : many) range = {VK_SHADER_STAGE_VERTEX_BIT, 0u, 4u};
  CHECK_EQ(static_cast<int>(pipeline_layout_with(rig, many, 33u)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(pipeline_layouts_made, 1u);
  CHECK(rig.sink().holding("a layout holds more sets, dynamic buffers or push constants than the device binds")); }

TEST(vulkan_backend_layouts, a_shader_object_s_layout_is_held_to_the_sets_and_push_constants_the_device_binds)
{ Rig rig;
  shaders_made = 0u;
  const VkDescriptorSetLayout set_layout = rig.layout(0u, false);
  VkDescriptorSetLayout sets[64] = {};
  for (VkDescriptorSetLayout &named : sets) named = set_layout;
  const VkPushConstantRange whole[1] = {{VK_SHADER_STAGE_COMPUTE_BIT, 0u, 256u}};
  VkShaderEXT made = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(shader_with(rig, sets, 8u, whole, 1u, made)), static_cast<int>(VK_SUCCESS));
  CHECK_EQ(shaders_made, 1u);
  CHECK_EQ(static_cast<int>(shader_with(rig, sets, 64u, nullptr, 0u, made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(static_cast<int>(shader_with(rig, sets, 9u, nullptr, 0u, made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(static_cast<int>(shader_with(rig, nullptr, 1u, nullptr, 0u, made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  const VkPushConstantRange past[1] = {{VK_SHADER_STAGE_ALL, 0u, 0x10000u}};
  CHECK_EQ(static_cast<int>(shader_with(rig, sets, 1u, past, 1u, made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  sets[3] = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(shader_with(rig, sets, 4u, nullptr, 0u, made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK(rig.sink().holding("a shader's layout leaves a set without a set layout"));
  sets[3] = as_handle<VkDescriptorSetLayout>(forged);
  CHECK_EQ(static_cast<int>(shader_with(rig, sets, 4u, nullptr, 0u, made)), static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(shaders_made, 1u); }

TEST(vulkan_backend_layouts, an_execution_set_s_shader_layouts_are_held_to_the_sets_and_push_constants_the_device_binds)
{ Rig rig;
  execution_sets_made = 0u;
  const VkDescriptorSetLayout set_layout = rig.layout(0u, false);
  VkDescriptorSetLayout sets[64] = {};
  for (VkDescriptorSetLayout &named : sets) named = set_layout;
  VkShaderEXT shader = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(shader_with(rig, sets, 1u, nullptr, 0u, shader)), static_cast<int>(VK_SUCCESS));
  const VkPushConstantRange past[1] = {{VK_SHADER_STAGE_ALL, 0u, 0x10000u}};
  const VkPushConstantRange whole[1] = {{VK_SHADER_STAGE_COMPUTE_BIT, 0u, 256u}};
  CHECK_EQ(static_cast<int>(execution_set_with(rig, shader, sets, 64u, whole, 1u)),
           static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(static_cast<int>(execution_set_with(rig, shader, sets, 1u, past, 1u)),
           static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  sets[0] = VK_NULL_HANDLE;
  CHECK_EQ(static_cast<int>(execution_set_with(rig, shader, sets, 1u, whole, 1u)),
           static_cast<int>(VK_ERROR_INITIALIZATION_FAILED));
  CHECK_EQ(execution_sets_made, 0u);
  sets[0] = set_layout;
  static_cast<void>(execution_set_with(rig, shader, sets, 8u, whole, 1u));
  CHECK_EQ(execution_sets_made, 1u); }

// The session ends every object a guest left alive; this driver made none of them real.
extern "C" VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice, VkDescriptorPool, const VkAllocationCallbacks *) {}
extern "C" VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice, VkImageView, const VkAllocationCallbacks *) {}
extern "C" VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout, const VkAllocationCallbacks *) {}
extern "C" VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice, VkCommandPool, const VkAllocationCallbacks *) {}
extern "C" VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorUpdateTemplate(VkDevice, VkDescriptorUpdateTemplate, const VkAllocationCallbacks *) {}
