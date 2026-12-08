#include "harness/executor/fake_vulkan_driver.hpp"
#include "harness/executor/vulkan_wire_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

namespace {

struct KindDriver {
    std::uint32_t pipelines_made = 0u;
    std::uint32_t pipeline_binds = 0u;
    std::uint32_t shader_binds = 0u;
    std::uint32_t stack_reads = 0u;
    std::uint32_t keys = 0u;
};

KindDriver kinds;

constexpr VkQueueFlags universal = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
constexpr VkDeviceSize stack_bytes = 0x480u;
constexpr std::uint32_t far_bind_point = 0x40000000u;

const std::uint32_t compute_nop[] = {
    0x07230203u, 0x00010600u, 0x00070000u, 0x00000005u, 0x00000000u, 0x00020011u, 0x00000001u, 0x0003000eu,
    0x00000000u, 0x00000001u, 0x0005000fu, 0x00000005u, 0x00000001u, 0x6e69616du, 0x00000000u, 0x00060010u,
    0x00000001u, 0x00000011u, 0x00000001u, 0x00000001u, 0x00000001u, 0x00020013u, 0x00000002u, 0x00030021u,
    0x00000003u, 0x00000002u, 0x00050036u, 0x00000002u, 0x00000001u, 0x00000000u, 0x00000003u, 0x000200f8u,
    0x00000004u, 0x000100fdu, 0x00010038u};

void made(std::uint32_t count, VkPipeline *pipelines)
{ kinds.pipelines_made += count;
  for (std::uint32_t at = 0u; at < count; at++) pipelines[at] = reinterpret_cast<VkPipeline>(av::fake_handle()); }

}

extern "C" {

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *properties)
{ properties->properties = {}; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateGraphicsPipelines(VkDevice, VkPipelineCache, uint32_t count,
                                                         const VkGraphicsPipelineCreateInfo *,
                                                         const VkAllocationCallbacks *, VkPipeline *pipelines)
{ made(count, pipelines);
  return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateComputePipelines(VkDevice, VkPipelineCache, uint32_t count,
                                                        const VkComputePipelineCreateInfo *,
                                                        const VkAllocationCallbacks *, VkPipeline *pipelines)
{ made(count, pipelines);
  return VK_SUCCESS; }

VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline)
{ kinds.pipeline_binds++; }

VKAPI_ATTR void VKAPI_CALL vkDestroyPipeline(VkDevice, VkPipeline, const VkAllocationCallbacks *) {}

static VKAPI_ATTR VkResult VKAPI_CALL fake_ray_tracing(VkDevice, VkDeferredOperationKHR, VkPipelineCache, uint32_t count,
                                                       const VkRayTracingPipelineCreateInfoKHR *,
                                                       const VkAllocationCallbacks *, VkPipeline *pipelines)
{ made(count, pipelines);
  return VK_SUCCESS; }

static VKAPI_ATTR VkDeviceSize VKAPI_CALL fake_stack_size(VkDevice, VkPipeline, uint32_t, VkShaderGroupShaderKHR)
{ kinds.stack_reads++;
  return stack_bytes; }

static VKAPI_ATTR VkResult VKAPI_CALL fake_shaders(VkDevice, uint32_t count, const VkShaderCreateInfoEXT *,
                                                   const VkAllocationCallbacks *, VkShaderEXT *shaders)
{ for (uint32_t at = 0u; at < count; at++) shaders[at] = reinterpret_cast<VkShaderEXT>(av::fake_handle());
  return VK_SUCCESS; }

static VKAPI_ATTR void VKAPI_CALL fake_bind_shaders(VkCommandBuffer, uint32_t, const VkShaderStageFlagBits *,
                                                    const VkShaderEXT *)
{ kinds.shader_binds++; }

static VKAPI_ATTR VkResult VKAPI_CALL fake_key(VkDevice, const VkPipelineCreateInfoKHR *, VkPipelineBinaryKeyKHR *)
{ kinds.keys++;
  return VK_SUCCESS; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *name)
{ struct Entry {
      const char        *name;
      PFN_vkVoidFunction function;
  };
  const Entry entries[] = {
      {"vkCreateRayTracingPipelinesKHR", reinterpret_cast<PFN_vkVoidFunction>(&fake_ray_tracing)},
      {"vkGetRayTracingShaderGroupStackSizeKHR", reinterpret_cast<PFN_vkVoidFunction>(&fake_stack_size)},
      {"vkCreateShadersEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_shaders)},
      {"vkCmdBindShadersEXT", reinterpret_cast<PFN_vkVoidFunction>(&fake_bind_shaders)},
      {"vkGetPipelineKeyKHR", reinterpret_cast<PFN_vkVoidFunction>(&fake_key)},
  };
  for (const Entry &entry : entries)
      if (std::strcmp(name, entry.name) == 0) return entry.function;
  return nullptr; }

}

namespace {

struct Rig : av::VulkanWireRig {
    Rig()
    { av::fake_vulkan = av::FakeVulkanDriver{};
      av::fake_vulkan.families = 1u;
      av::fake_vulkan.family_flags[0] = universal;
      kinds = KindDriver{};
      recording = command_buffer(pool(0u)); }

    VkDevice dev() const { return reinterpret_cast<VkDevice>(device); }

    VkPipeline graphics(VkPipelineCreateFlags flags, const void *next = nullptr)
    { VkGraphicsPipelineCreateInfo create = {};
      create.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
      create.pNext = next;
      create.flags = flags;
      VkPipeline pipeline = VK_NULL_HANDLE;
      return backend().on_vkCreateGraphicsPipelines(dev(), VK_NULL_HANDLE, 1u, &create, nullptr, &pipeline) == VK_SUCCESS
                 ? pipeline
                 : VK_NULL_HANDLE; }

    VkPipeline flagged_graphics(VkPipelineCreateFlags flags, VkPipelineCreateFlags2KHR flags2)
    { VkPipelineCreateFlags2CreateInfoKHR chained = {};
      chained.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO_KHR;
      chained.flags = flags2;
      return graphics(flags, &chained); }

    VkPipeline linking(VkPipeline library)
    { VkPipelineLibraryCreateInfoKHR linked = {};
      linked.sType = VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR;
      linked.libraryCount = 1u;
      linked.pLibraries = &library;
      return graphics(0u, &linked); }

    VkPipeline compute()
    { VkComputePipelineCreateInfo create = {};
      create.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
      create.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      create.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
      create.stage.module = reinterpret_cast<VkShaderModule>(std::uintptr_t{0x77});
      VkPipeline pipeline = VK_NULL_HANDLE;
      return backend().on_vkCreateComputePipelines(dev(), VK_NULL_HANDLE, 1u, &create, nullptr, &pipeline) == VK_SUCCESS
                 ? pipeline
                 : VK_NULL_HANDLE; }

    VkPipeline ray_tracing(VkPipelineCreateFlags flags, std::uint32_t groups, VkPipeline library = VK_NULL_HANDLE)
    { VkPipelineLibraryCreateInfoKHR linked = {};
      linked.sType = VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR;
      linked.libraryCount = 1u;
      linked.pLibraries = &library;
      VkRayTracingPipelineCreateInfoKHR create = {};
      create.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
      create.flags = flags;
      create.groupCount = groups;
      create.pLibraryInfo = library != VK_NULL_HANDLE ? &linked : nullptr;
      VkPipeline pipeline = VK_NULL_HANDLE;
      return backend().on_vkCreateRayTracingPipelinesKHR(dev(), VK_NULL_HANDLE, VK_NULL_HANDLE, 1u, &create, nullptr,
                                                         &pipeline) == VK_SUCCESS
                 ? pipeline
                 : VK_NULL_HANDLE; }

    bool bind(std::uint32_t point, VkPipeline pipeline)
    { av::WireWriter writer = frame();
      writer.write_pod(recording);
      writer.write_pod(point);
      writer.write_pod(reinterpret_cast<std::uint64_t>(pipeline));
      return send(av::vkproto::kCmd_vkCmdBindPipeline, writer); }

    VkDeviceSize stack_size(VkPipeline pipeline, std::uint32_t group)
    { return backend().on_vkGetRayTracingShaderGroupStackSizeKHR(dev(), pipeline, group,
                                                                  VK_SHADER_GROUP_SHADER_GENERAL_KHR); }

    VkShaderEXT compute_shader()
    { VkShaderCreateInfoEXT create = {};
      create.sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT;
      create.stage = VK_SHADER_STAGE_COMPUTE_BIT;
      create.codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT;
      create.codeSize = sizeof compute_nop;
      create.pCode = compute_nop;
      create.pName = "main";
      VkShaderEXT shader = VK_NULL_HANDLE;
      return backend().on_vkCreateShadersEXT(dev(), 1u, &create, nullptr, &shader) == VK_SUCCESS ? shader
                                                                                             : VK_NULL_HANDLE; }

    void bind_shader(VkShaderStageFlagBits stage, VkShaderEXT shader)
    { backend().on_vkCmdBindShadersEXT(reinterpret_cast<VkCommandBuffer>(recording), 1u, &stage, &shader); }

    std::uint64_t recording = 0u;
};

}

TEST(vulkan_pipeline_kinds, a_pipeline_binds_at_the_bind_point_of_what_it_was_made_as)
{ Rig rig;
  CHECK(rig.bind(VK_PIPELINE_BIND_POINT_GRAPHICS, rig.graphics(0u)));
  CHECK(rig.bind(VK_PIPELINE_BIND_POINT_COMPUTE, rig.compute()));
  CHECK(rig.bind(VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, rig.ray_tracing(0u, 2u)));
  CHECK_EQ(kinds.pipeline_binds, 3u);
  CHECK(!rig.backend().lost()); }

TEST(vulkan_pipeline_kinds, a_graphics_pipeline_bound_at_the_compute_bind_point_never_reaches_the_driver)
{ Rig rig;
  const VkPipeline graphics = rig.graphics(0u);
  CHECK(graphics != VK_NULL_HANDLE);
  CHECK(rig.bind(VK_PIPELINE_BIND_POINT_COMPUTE, graphics));
  CHECK_EQ(kinds.pipeline_binds, 0u);
  CHECK(rig.backend().lost());
  CHECK(rig.sink().holding("a pipeline was bound at another bind point than the one of what it was made as")); }

TEST(vulkan_pipeline_kinds, a_pipeline_bound_at_any_other_bind_point_than_its_own_never_reaches_the_driver)
{ struct Case {
      std::uint32_t point;
      int           made;
  };
  const Case refused[] = {{VK_PIPELINE_BIND_POINT_GRAPHICS, 1}, {VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, 1},
                          {VK_PIPELINE_BIND_POINT_COMPUTE, 2},  {VK_PIPELINE_BIND_POINT_GRAPHICS, 2},
                          {far_bind_point, 0}};
  for (const Case &asked : refused) {
      Rig rig;
      const VkPipeline pipeline = asked.made == 0 ? rig.graphics(0u) : asked.made == 1 ? rig.compute() : rig.ray_tracing(0u, 1u);
      CHECK(pipeline != VK_NULL_HANDLE);
      CHECK(rig.bind(asked.point, pipeline));
      CHECK_EQ(kinds.pipeline_binds, 0u);
      CHECK(rig.backend().lost());
  } }

TEST(vulkan_pipeline_kinds, a_library_never_binds_whether_its_flags_or_its_chained_flags_make_it_one)
{ const VkPipelineCreateFlags library = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
  { Rig rig;
    CHECK(rig.bind(VK_PIPELINE_BIND_POINT_GRAPHICS, rig.graphics(library)));
    CHECK_EQ(kinds.pipeline_binds, 0u);
    CHECK(rig.backend().lost()); }
  { Rig rig;
    CHECK(rig.bind(VK_PIPELINE_BIND_POINT_GRAPHICS, rig.flagged_graphics(0u, VK_PIPELINE_CREATE_2_LIBRARY_BIT_KHR)));
    CHECK_EQ(kinds.pipeline_binds, 0u);
    CHECK(rig.backend().lost()); }
  { Rig rig;
    CHECK(rig.bind(VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, rig.ray_tracing(library, 1u)));
    CHECK_EQ(kinds.pipeline_binds, 0u);
    CHECK(rig.backend().lost()); }
  Rig whole;
  CHECK(whole.bind(VK_PIPELINE_BIND_POINT_GRAPHICS, whole.flagged_graphics(library, 0u)));
  CHECK_EQ(kinds.pipeline_binds, 1u);
  CHECK(!whole.backend().lost()); }

TEST(vulkan_pipeline_kinds, a_graphics_pipeline_links_only_graphics_libraries_and_is_refused_before_the_driver_is_asked)
{ Rig rig;
  const VkPipeline library = rig.graphics(VK_PIPELINE_CREATE_LIBRARY_BIT_KHR);
  const VkPipeline linked = rig.linking(library);
  CHECK(linked != VK_NULL_HANDLE);
  CHECK(rig.bind(VK_PIPELINE_BIND_POINT_GRAPHICS, linked));
  CHECK_EQ(kinds.pipeline_binds, 1u);
  const VkPipeline wrong[] = {rig.compute(), rig.graphics(0u), rig.ray_tracing(VK_PIPELINE_CREATE_LIBRARY_BIT_KHR, 1u),
                              reinterpret_cast<VkPipeline>(std::uintptr_t{0xBAD0})};
  const std::uint32_t made_before = kinds.pipelines_made;
  for (const VkPipeline library_asked : wrong) CHECK(rig.linking(library_asked) == VK_NULL_HANDLE);
  CHECK_EQ(kinds.pipelines_made, made_before);
  CHECK(rig.sink().holding("a pipeline links a pipeline that was not made as a library of its own kind")); }

TEST(vulkan_pipeline_kinds, a_ray_tracing_pipeline_links_only_ray_tracing_libraries)
{ Rig rig;
  const VkPipeline library = rig.ray_tracing(VK_PIPELINE_CREATE_LIBRARY_BIT_KHR, 2u);
  CHECK(rig.ray_tracing(0u, 1u, library) != VK_NULL_HANDLE);
  const VkPipeline wrong[] = {rig.ray_tracing(0u, 2u), rig.graphics(VK_PIPELINE_CREATE_LIBRARY_BIT_KHR), rig.compute()};
  const std::uint32_t made_before = kinds.pipelines_made;
  for (const VkPipeline library_asked : wrong) CHECK(rig.ray_tracing(0u, 1u, library_asked) == VK_NULL_HANDLE);
  CHECK_EQ(kinds.pipelines_made, made_before); }

TEST(vulkan_pipeline_kinds, a_pipeline_key_for_a_graphics_pipeline_linking_a_compute_pipeline_is_refused)
{ Rig rig;
  VkPipeline compute = rig.compute();
  VkPipelineLibraryCreateInfoKHR linked = {};
  linked.sType = VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR;
  linked.libraryCount = 1u;
  linked.pLibraries = &compute;
  VkGraphicsPipelineCreateInfo graphics = {};
  graphics.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  graphics.pNext = &linked;
  VkPipelineCreateInfoKHR info = {};
  info.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATE_INFO_KHR;
  info.pNext = &graphics;
  VkPipelineBinaryKeyKHR key = {};
  key.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR;
  CHECK_EQ(rig.backend().on_vkGetPipelineKeyKHR(rig.dev(), &info, &key), VK_ERROR_INITIALIZATION_FAILED);
  CHECK_EQ(kinds.keys, 0u);
  linked.libraryCount = 0u;
  CHECK_EQ(rig.backend().on_vkGetPipelineKeyKHR(rig.dev(), &info, &key), VK_SUCCESS);
  CHECK_EQ(kinds.keys, 1u); }

TEST(vulkan_pipeline_kinds, a_stack_size_is_read_only_for_a_group_a_ray_tracing_pipeline_has)
{ Rig rig;
  const VkPipeline library = rig.ray_tracing(VK_PIPELINE_CREATE_LIBRARY_BIT_KHR, 2u);
  const VkPipeline pipeline = rig.ray_tracing(0u, 1u, library);
  CHECK_EQ(rig.stack_size(pipeline, 0u), stack_bytes);
  CHECK_EQ(rig.stack_size(pipeline, 2u), stack_bytes);
  CHECK_EQ(rig.stack_size(library, 1u), stack_bytes);
  CHECK_EQ(kinds.stack_reads, 3u);
  CHECK(!rig.backend().lost());
  CHECK_EQ(rig.stack_size(pipeline, 3u), 0u);
  CHECK_EQ(kinds.stack_reads, 3u);
  CHECK(rig.backend().lost());
  Rig far;
  CHECK_EQ(far.stack_size(far.ray_tracing(0u, 1u), 0x40000000u), 0u);
  CHECK_EQ(kinds.stack_reads, 0u);
  CHECK(far.backend().lost()); }

TEST(vulkan_pipeline_kinds, a_stack_size_of_a_graphics_or_compute_pipeline_never_reaches_the_driver)
{ Rig rig;
  CHECK_EQ(rig.stack_size(rig.graphics(0u), 0u), 0u);
  CHECK(rig.backend().lost());
  CHECK(rig.sink().holding("or a pipeline that is not a ray tracing one"));
  Rig other;
  CHECK_EQ(other.stack_size(other.compute(), 0u), 0u);
  CHECK(other.backend().lost());
  CHECK_EQ(kinds.stack_reads, 0u); }

TEST(vulkan_pipeline_kinds, a_shader_object_binds_only_at_the_stage_it_was_made_for)
{ Rig rig;
  const VkShaderEXT shader = rig.compute_shader();
  CHECK(shader != VK_NULL_HANDLE);
  rig.bind_shader(VK_SHADER_STAGE_COMPUTE_BIT, shader);
  rig.bind_shader(VK_SHADER_STAGE_FRAGMENT_BIT, VK_NULL_HANDLE);
  CHECK_EQ(kinds.shader_binds, 2u);
  CHECK(!rig.backend().lost());
  rig.bind_shader(VK_SHADER_STAGE_VERTEX_BIT, shader);
  CHECK_EQ(kinds.shader_binds, 2u);
  CHECK(rig.backend().lost());
  CHECK(rig.sink().holding("a shader object was bound at another stage than the one it was made for"));
  Rig far;
  far.bind_shader(static_cast<VkShaderStageFlagBits>(0x40000000u), far.compute_shader());
  CHECK_EQ(kinds.shader_binds, 0u);
  CHECK(far.backend().lost()); }

TEST(vulkan_pipeline_kinds, a_pipeline_the_backend_never_saw_made_binds_nowhere)
{ Rig rig;
  const std::uint64_t stranger = rig.make(av::VulkanWireRig::device, av::vkproto::HandleKind::pipeline);
  CHECK(rig.bind(VK_PIPELINE_BIND_POINT_GRAPHICS, reinterpret_cast<VkPipeline>(stranger)));
  CHECK_EQ(kinds.pipeline_binds, 0u);
  CHECK(rig.backend().lost()); }
