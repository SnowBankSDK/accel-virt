#include "executor/vulkan/bound_pipelines.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::BoundPipelines;
using Action = av::BoundPipelines::Action;

namespace {

constexpr std::uint64_t recording = 0x1000u;
constexpr std::uint64_t other = 0x2000u;
constexpr std::uint64_t shader = 0x3000u;
constexpr VkShaderStageFlags vertex_pipeline = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr VkShaderStageFlags mesh_pipeline =
    VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_FRAGMENT_BIT;

bool none_admitted(const BoundPipelines &bound, std::uint64_t at)
{ return !bound.admits(at, Action::draw) && !bound.admits(at, Action::mesh_draw) && !bound.admits(at, Action::dispatch) &&
         !bound.admits(at, Action::trace); }

}

TEST(bound_pipelines, a_recording_with_nothing_bound_admits_no_action)
{ av::MockPlatform platform;
  BoundPipelines bound(platform);
  CHECK(none_admitted(bound, recording));
  CHECK(!bound.runs(recording, VK_SHADER_STAGE_COMPUTE_BIT));
  CHECK_EQ(bound.recordings(), 0u);
  CHECK(bound.invariants_hold()); }

TEST(bound_pipelines, each_bind_point_admits_only_the_actions_it_runs)
{ av::MockPlatform platform;
  BoundPipelines bound(platform);
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_COMPUTE, VK_SHADER_STAGE_COMPUTE_BIT), av::Status::ok);
  CHECK(bound.admits(recording, Action::dispatch));
  CHECK(!bound.admits(recording, Action::draw));
  CHECK(!bound.admits(recording, Action::trace));
  CHECK(none_admitted(bound, other));
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, VK_SHADER_STAGE_RAYGEN_BIT_KHR),
               av::Status::ok);
  CHECK(bound.admits(recording, Action::trace));
  CHECK(!bound.admits(recording, Action::draw));
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, vertex_pipeline), av::Status::ok);
  CHECK(bound.admits(recording, Action::draw));
  CHECK(bound.admits(recording, Action::dispatch));
  CHECK_STATUS(bound.bind(recording, static_cast<VkPipelineBindPoint>(0x40000000), vertex_pipeline),
               av::Status::invalid_parameter);
  CHECK_EQ(bound.recordings(), 1u);
  CHECK(bound.invariants_hold()); }

TEST(bound_pipelines, a_draw_needs_a_vertex_stage_and_no_mesh_stage_and_a_mesh_draw_the_reverse)
{ av::MockPlatform platform;
  BoundPipelines bound(platform);
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, vertex_pipeline), av::Status::ok);
  CHECK(bound.admits(recording, Action::draw));
  CHECK(!bound.admits(recording, Action::mesh_draw));
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, mesh_pipeline), av::Status::ok);
  CHECK(!bound.admits(recording, Action::draw));
  CHECK(bound.admits(recording, Action::mesh_draw));
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, VK_SHADER_STAGE_FRAGMENT_BIT), av::Status::ok);
  CHECK(!bound.admits(recording, Action::draw));
  CHECK(!bound.admits(recording, Action::mesh_draw));
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_MESH_BIT_EXT),
               av::Status::ok);
  CHECK(!bound.admits(recording, Action::draw));
  CHECK(!bound.admits(recording, Action::mesh_draw));
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_TASK_BIT_EXT),
               av::Status::ok);
  CHECK(!bound.admits(recording, Action::draw));
  CHECK(bound.invariants_hold()); }

TEST(bound_pipelines, a_graphics_shader_object_unbinds_the_graphics_pipeline_and_a_null_one_unbinds_its_stage)
{ av::MockPlatform platform;
  BoundPipelines bound(platform);
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, vertex_pipeline), av::Status::ok);
  CHECK_STATUS(bound.bind_shader(recording, VK_SHADER_STAGE_FRAGMENT_BIT, shader), av::Status::ok);
  CHECK(!bound.admits(recording, Action::draw));
  CHECK_STATUS(bound.bind_shader(recording, VK_SHADER_STAGE_VERTEX_BIT, shader), av::Status::ok);
  CHECK(bound.admits(recording, Action::draw));
  CHECK_STATUS(bound.bind_shader(recording, VK_SHADER_STAGE_MESH_BIT_EXT, shader), av::Status::ok);
  CHECK(!bound.admits(recording, Action::draw));
  CHECK(!bound.admits(recording, Action::mesh_draw));
  CHECK_STATUS(bound.bind_shader(recording, VK_SHADER_STAGE_VERTEX_BIT, 0u), av::Status::ok);
  CHECK(bound.admits(recording, Action::mesh_draw));
  CHECK_STATUS(bound.bind_shader(recording, VK_SHADER_STAGE_MESH_BIT_EXT, 0u), av::Status::ok);
  CHECK(!bound.admits(recording, Action::mesh_draw));
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, vertex_pipeline), av::Status::ok);
  CHECK(bound.admits(recording, Action::draw));
  CHECK(bound.invariants_hold()); }

TEST(bound_pipelines, a_compute_shader_object_binds_and_unbinds_the_compute_point)
{ av::MockPlatform platform;
  BoundPipelines bound(platform);
  CHECK_STATUS(bound.bind_shader(recording, VK_SHADER_STAGE_COMPUTE_BIT, shader), av::Status::ok);
  CHECK(bound.admits(recording, Action::dispatch));
  CHECK_STATUS(bound.bind_shader(recording, VK_SHADER_STAGE_COMPUTE_BIT, 0u), av::Status::ok);
  CHECK(!bound.admits(recording, Action::dispatch));
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_COMPUTE, 0u), av::Status::ok);
  CHECK(bound.admits(recording, Action::dispatch));
  CHECK_STATUS(bound.bind_shader(recording, VK_SHADER_STAGE_RAYGEN_BIT_KHR, shader), av::Status::invalid_parameter);
  CHECK_STATUS(bound.bind_shader(recording, static_cast<VkShaderStageFlagBits>(VK_SHADER_STAGE_VERTEX_BIT |
                                                                              VK_SHADER_STAGE_FRAGMENT_BIT),
                                 shader),
               av::Status::invalid_parameter);
  CHECK_STATUS(bound.bind_shader(recording, static_cast<VkShaderStageFlagBits>(0), shader), av::Status::invalid_parameter);
  CHECK(bound.invariants_hold()); }

TEST(bound_pipelines, generated_commands_run_only_where_every_bind_point_their_stages_name_is_bound)
{ av::MockPlatform platform;
  BoundPipelines bound(platform);
  CHECK(!bound.runs(recording, 0u));
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_COMPUTE, VK_SHADER_STAGE_COMPUTE_BIT), av::Status::ok);
  CHECK(bound.runs(recording, VK_SHADER_STAGE_COMPUTE_BIT));
  CHECK(!bound.runs(recording, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT));
  CHECK(!bound.runs(recording, VK_SHADER_STAGE_RAYGEN_BIT_KHR));
  CHECK(!bound.runs(recording, 0u));
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, vertex_pipeline), av::Status::ok);
  CHECK(bound.runs(recording, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT));
  CHECK(!bound.runs(recording, VK_SHADER_STAGE_MESH_BIT_EXT));
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_GRAPHICS, mesh_pipeline), av::Status::ok);
  CHECK(bound.runs(recording, VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_TASK_BIT_EXT));
  CHECK(!bound.runs(recording, VK_SHADER_STAGE_VERTEX_BIT));
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, 0u), av::Status::ok);
  CHECK(bound.runs(recording, VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR)); }

TEST(bound_pipelines, a_forgotten_or_cleared_recording_has_nothing_bound)
{ av::MockPlatform platform;
  BoundPipelines bound(platform);
  CHECK_STATUS(bound.bind(recording, VK_PIPELINE_BIND_POINT_COMPUTE, VK_SHADER_STAGE_COMPUTE_BIT), av::Status::ok);
  CHECK_STATUS(bound.bind(other, VK_PIPELINE_BIND_POINT_GRAPHICS, vertex_pipeline), av::Status::ok);
  CHECK_EQ(bound.recordings(), 2u);
  bound.forget(recording);
  CHECK(none_admitted(bound, recording));
  CHECK(bound.admits(other, Action::draw));
  CHECK_EQ(bound.recordings(), 1u);
  bound.clear();
  CHECK(none_admitted(bound, other));
  CHECK_EQ(bound.recordings(), 0u);
  CHECK(bound.invariants_hold()); }
