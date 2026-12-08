#include "executor/d3d/d3d12_root_layout.hpp"
#include "harness/executor/d3d12_session_loopback.hpp"
#include "harness/executor/fake_allocator.hpp"
#include "harness/executor/fake_command_list.hpp"
#include "harness/executor/fake_descriptor_heap.hpp"
#include "harness/executor/fake_device.hpp"
#include "harness/executor/fake_resource.hpp"
#include "harness/executor/private_data_object.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::D3dObjectKind;
using av::D3d12RootLayout;
using namespace av::d3d12proto;

namespace {

constexpr std::uint32_t list = 1u;
constexpr std::uint32_t bundle_id = 2u;
constexpr std::uint32_t allocator = 3u;
constexpr std::uint32_t shader_heap_id = 4u;
constexpr std::uint32_t wide_root = 5u;
constexpr std::uint32_t narrow_root = 6u;
constexpr std::uint32_t twin_root = 8u;
constexpr std::uint32_t arguments_id = 9u;
constexpr std::uint32_t rooted_draws = 10u, rooted_dispatches = 11u, plain_draws = 12u;
constexpr std::uint32_t graphics = 0u;
constexpr std::uint32_t compute = 1u;
constexpr std::uint32_t table = 0u, constants = 1u, cbv = 2u, srv = 3u;
constexpr std::uint32_t view_constant = 0u, view_resource = 1u, view_unordered = 2u;
constexpr std::uint32_t wide_constants = 8u;
constexpr std::uint32_t draw_argument = 0u, dispatch_argument = 2u, constant_argument = 5u;
constexpr std::uint32_t draw_bytes = 16u, dispatch_bytes = 12u, word_bytes = 4u;

RootParameter parameter(std::uint32_t type, std::uint32_t values)
{
    RootParameter made = {};
    made.type = type;
    made.values = values;
    return made;
}

class Scene {
public:
    Scene()
    {
        rig.place(device);
        const RootParameter wide[] = {parameter(constants, wide_constants), parameter(cbv, 0u),
                                      parameter(table, 0u), parameter(srv, 0u)};
        const RootParameter narrow[] = {parameter(constants, 1u)};
        CHECK(D3d12RootLayout(wide, 4u, 1u).attach(&wide_signature));
        CHECK(D3d12RootLayout(narrow, 1u, 2u).attach(&narrow_signature));
        CHECK(D3d12RootLayout(wide, 4u, 3u).attach(&twin_signature));
        arguments.desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        arguments.desc.Width = 256u;
        shader_heap.desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        shader_heap.desc.NumDescriptors = 8u;
        shader_heap.desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        bundle.type = D3D12_COMMAND_LIST_TYPE_BUNDLE;
        insert(list, D3dObjectKind::list12, &commands);
        insert(bundle_id, D3dObjectKind::list12, &bundle);
        insert(allocator, D3dObjectKind::allocator12, &alloc);
        insert(shader_heap_id, D3dObjectKind::descriptor_heap12, &shader_heap);
        insert(wide_root, D3dObjectKind::root_signature12, &wide_signature);
        insert(narrow_root, D3dObjectKind::root_signature12, &narrow_signature);
        insert(twin_root, D3dObjectKind::root_signature12, &twin_signature);
        insert(arguments_id, D3dObjectKind::resource12, &arguments);
        const IndirectArgument constant_then_draw[] = {{constant_argument, 0u, 0u, 1u}, {draw_argument, 0u, 0u, 0u}};
        const IndirectArgument constant_then_dispatch[] = {{constant_argument, 0u, 0u, 1u},
                                                           {dispatch_argument, 0u, 0u, 0u}};
        const IndirectArgument draw_only[] = {{draw_argument, 0u, 0u, 0u}};
        CHECK(session().on_CreateCommandSignature12(rooted_draws, wide_root, word_bytes + draw_bytes, 2u,
                                                    constant_then_draw));
        CHECK(session().on_CreateCommandSignature12(rooted_dispatches, narrow_root, word_bytes + dispatch_bytes, 2u,
                                                    constant_then_dispatch));
        CHECK(session().on_CreateCommandSignature12(plain_draws, 0u, draw_bytes, 1u, draw_only));
    }

    void insert(std::uint32_t id, D3dObjectKind kind, IUnknown *object)
    {
        CHECK_STATUS(rig.objects().insert(id, kind, object), av::Status::ok);
    }

    av::D3d12Session &session() { return rig.session(); }

    bool constants_at(std::uint32_t pipeline, std::uint32_t index, std::uint32_t first, std::uint32_t count)
    {
        const std::uint32_t values[wide_constants + 1u] = {};
        return session().on_SetRootConstants12(list, pipeline, index, first, count, values);
    }

    bool indirect(std::uint32_t on, std::uint32_t signature)
    {
        return session().on_ExecuteIndirect12(on, signature, 1u, arguments_id, 0u, 0u, 0u);
    }

    av::FakeDevice                               device;
    av::FakeCommandList                          commands, bundle;
    av::FakeAllocator                            alloc;
    av::FakeDescriptorHeap                       shader_heap;
    av::PrivateDataObject<ID3D12RootSignature>   wide_signature, narrow_signature, twin_signature, unlabelled_signature;
    av::FakeResource                             arguments;
    av::D3d12SessionLoopback                     rig;
};

}

TEST(d3d12_session_recording, root_arguments_on_a_list_with_no_root_signature_never_reach_the_host)
{ Scene scene;
  const std::uint32_t before = scene.commands.recorded;
  CHECK(!scene.constants_at(graphics, 0u, 0u, 1u));
  CHECK(!scene.session().on_SetRootView12(list, graphics, 1u, view_constant, 0u));
  CHECK(!scene.session().on_SetRootDescriptorTable12(list, graphics, 2u, DescriptorRef{shader_heap_id, 0u}));
  CHECK_EQ(scene.commands.recorded, before);
  CHECK(scene.session().invariants_hold()); }

TEST(d3d12_session_recording, a_null_or_unlabelled_root_signature_is_refused_and_binds_nothing)
{ Scene scene;
  constexpr std::uint32_t unlabelled = 7u;
  scene.insert(unlabelled, D3dObjectKind::root_signature12, &scene.unlabelled_signature);
  const std::uint32_t before = scene.commands.recorded;
  CHECK(!scene.session().on_SetRootSignature12(list, graphics, 0u));
  CHECK(!scene.session().on_SetRootSignature12(list, graphics, unlabelled));
  CHECK(!scene.session().on_SetRootSignature12(list, graphics, 99u));
  CHECK_EQ(scene.commands.recorded, before);
  CHECK(!scene.constants_at(graphics, 0u, 0u, 1u));
  CHECK(scene.session().invariants_hold()); }

TEST(d3d12_session_recording, root_constants_must_fit_the_constants_parameter_of_the_bound_signature)
{ Scene scene;
  CHECK(scene.session().on_SetRootSignature12(list, graphics, wide_root));
  CHECK(scene.session().invariants_hold());
  const std::uint32_t before = scene.commands.recorded;
  CHECK(scene.constants_at(graphics, 0u, 0u, wide_constants));
  CHECK(scene.constants_at(graphics, 0u, wide_constants - 1u, 1u));
  CHECK_EQ(scene.commands.recorded, before + 2u);
  CHECK(!scene.constants_at(graphics, 0u, wide_constants - 1u, 2u));
  CHECK(!scene.constants_at(graphics, 0u, 0u, wide_constants + 1u));
  CHECK(!scene.constants_at(graphics, 0u, 0xFFFFFFFFu, 2u));
  CHECK(!scene.constants_at(graphics, 1u, 0u, 1u));
  CHECK(!scene.constants_at(graphics, 4u, 0u, 1u));
  CHECK(!scene.constants_at(graphics, 64u, 0u, 1u));
  CHECK(!scene.constants_at(graphics, 0xFFFFFFFFu, 0u, 1u));
  CHECK_EQ(scene.commands.recorded, before + 2u);
  CHECK(scene.constants_at(graphics, 0u, 0u, 0u));
  CHECK_EQ(scene.commands.recorded, before + 2u); }

TEST(d3d12_session_recording, graphics_and_compute_root_signatures_are_tracked_apart)
{ Scene scene;
  CHECK(scene.session().on_SetRootSignature12(list, compute, narrow_root));
  CHECK(!scene.constants_at(graphics, 0u, 0u, 1u));
  CHECK(scene.constants_at(compute, 0u, 0u, 1u));
  CHECK(!scene.constants_at(compute, 0u, 0u, 2u));
  CHECK(scene.session().on_SetRootSignature12(list, graphics, wide_root));
  CHECK(scene.constants_at(graphics, 0u, 0u, wide_constants));
  CHECK(!scene.constants_at(compute, 0u, 0u, wide_constants)); }

TEST(d3d12_session_recording, root_views_and_tables_must_name_a_parameter_of_their_kind)
{ Scene scene;
  CHECK(scene.session().on_SetRootSignature12(list, graphics, wide_root));
  const std::uint32_t before = scene.commands.recorded;
  CHECK(scene.session().on_SetRootView12(list, graphics, 1u, view_constant, 0u));
  CHECK(scene.session().on_SetRootView12(list, graphics, 3u, view_resource, 0u));
  CHECK(scene.session().on_SetRootDescriptorTable12(list, graphics, 2u, DescriptorRef{shader_heap_id, 0u}));
  CHECK_EQ(scene.commands.recorded, before + 3u);
  CHECK(!scene.session().on_SetRootView12(list, graphics, 1u, view_resource, 0u));
  CHECK(!scene.session().on_SetRootView12(list, graphics, 1u, view_unordered, 0u));
  CHECK(!scene.session().on_SetRootView12(list, graphics, 0u, view_constant, 0u));
  CHECK(!scene.session().on_SetRootView12(list, graphics, 4u, view_constant, 0u));
  CHECK(!scene.session().on_SetRootView12(list, graphics, 1u, 3u, 0u));
  CHECK(!scene.session().on_SetRootView12(list, graphics, 1u, 0xFFFFFFFFu, 0u));
  CHECK(!scene.session().on_SetRootView12(list, compute, 1u, view_constant, 0u));
  CHECK(!scene.session().on_SetRootDescriptorTable12(list, graphics, 0u, DescriptorRef{shader_heap_id, 0u}));
  CHECK(!scene.session().on_SetRootDescriptorTable12(list, graphics, 64u, DescriptorRef{shader_heap_id, 0u}));
  CHECK(!scene.session().on_SetRootDescriptorTable12(list, compute, 2u, DescriptorRef{shader_heap_id, 0u}));
  CHECK_EQ(scene.commands.recorded, before + 3u); }

TEST(d3d12_session_recording, a_reset_list_forgets_its_root_signatures)
{ Scene scene;
  CHECK(scene.session().on_SetRootSignature12(list, graphics, wide_root));
  CHECK(scene.session().on_ResetCommandList12(list, allocator, 0u));
  CHECK(!scene.constants_at(graphics, 0u, 0u, 1u));
  CHECK(scene.session().invariants_hold()); }

TEST(d3d12_session_recording, a_bundle_that_binds_a_root_signature_leaves_it_bound_on_the_caller)
{ Scene scene;
  CHECK(scene.session().on_SetRootSignature12(list, graphics, wide_root));
  CHECK(scene.session().on_SetRootSignature12(bundle_id, graphics, narrow_root));
  CHECK(scene.constants_at(graphics, 0u, 0u, wide_constants));
  CHECK(scene.session().on_ExecuteBundle12(list, bundle_id));
  CHECK(!scene.constants_at(graphics, 0u, 0u, wide_constants));
  CHECK(scene.constants_at(graphics, 0u, 0u, 1u));
  CHECK(scene.session().invariants_hold()); }

TEST(d3d12_session_recording, a_bundle_that_binds_nothing_keeps_the_callers_root_signature)
{ Scene scene;
  CHECK(scene.session().on_SetRootSignature12(list, graphics, wide_root));
  CHECK(scene.session().on_ExecuteBundle12(list, bundle_id));
  CHECK(scene.constants_at(graphics, 0u, 0u, wide_constants)); }

TEST(d3d12_session_recording, an_indirect_draw_that_sets_root_arguments_runs_only_under_the_graphics_root_signature_it_was_made_for)
{ Scene scene;
  const std::uint32_t before = scene.commands.recorded;
  CHECK(!scene.indirect(list, rooted_draws));
  CHECK(scene.session().on_SetRootSignature12(list, graphics, narrow_root));
  CHECK(!scene.indirect(list, rooted_draws));
  CHECK(scene.session().on_SetRootSignature12(list, graphics, twin_root));
  CHECK(!scene.indirect(list, rooted_draws));
  CHECK(scene.session().on_SetRootSignature12(list, compute, wide_root));
  CHECK(!scene.indirect(list, rooted_draws));
  CHECK_EQ(scene.commands.recorded, before + 3u);
  CHECK(scene.session().on_SetRootSignature12(list, graphics, wide_root));
  CHECK(scene.indirect(list, rooted_draws));
  CHECK_EQ(scene.commands.recorded, before + 5u);
  CHECK(scene.session().on_SetRootSignature12(list, graphics, narrow_root));
  CHECK(!scene.indirect(list, rooted_draws));
  CHECK_EQ(scene.commands.recorded, before + 6u);
  CHECK(scene.session().invariants_hold()); }

TEST(d3d12_session_recording, an_indirect_dispatch_that_sets_root_arguments_runs_only_under_the_compute_root_signature_it_was_made_for)
{ Scene scene;
  CHECK(scene.session().on_SetRootSignature12(list, graphics, narrow_root));
  const std::uint32_t before = scene.commands.recorded;
  CHECK(!scene.indirect(list, rooted_dispatches));
  CHECK(scene.session().on_SetRootSignature12(list, compute, wide_root));
  CHECK(!scene.indirect(list, rooted_dispatches));
  CHECK(scene.session().on_SetRootSignature12(list, compute, narrow_root));
  CHECK(scene.indirect(list, rooted_dispatches));
  CHECK_EQ(scene.commands.recorded, before + 3u); }

TEST(d3d12_session_recording, an_indirect_signature_that_sets_no_root_arguments_runs_under_any_root_signature)
{ Scene scene;
  CHECK(scene.indirect(list, plain_draws));
  CHECK(scene.session().on_SetRootSignature12(list, graphics, narrow_root));
  CHECK(scene.indirect(list, plain_draws)); }

TEST(d3d12_session_recording, an_indirect_call_after_a_reset_needs_its_root_signature_bound_again)
{ Scene scene;
  CHECK(scene.session().on_SetRootSignature12(list, graphics, wide_root));
  CHECK(scene.indirect(list, rooted_draws));
  CHECK(scene.session().on_ResetCommandList12(list, allocator, 0u));
  CHECK(!scene.indirect(list, rooted_draws));
  CHECK(scene.session().on_SetRootSignature12(list, graphics, wide_root));
  CHECK(scene.indirect(list, rooted_draws)); }

TEST(d3d12_session_recording, a_bundle_runs_an_indirect_call_that_sets_root_arguments_only_under_a_root_signature_it_binds_itself)
{ Scene scene;
  CHECK(scene.session().on_SetRootSignature12(list, graphics, wide_root));
  CHECK(!scene.indirect(bundle_id, rooted_draws));
  CHECK(scene.session().on_SetRootSignature12(bundle_id, graphics, wide_root));
  CHECK(scene.indirect(bundle_id, rooted_draws));
  CHECK(scene.session().on_SetRootSignature12(list, graphics, narrow_root));
  CHECK(scene.session().on_ExecuteBundle12(list, bundle_id));
  CHECK(scene.indirect(list, rooted_draws)); }

TEST(d3d12_session_recording, a_compute_list_takes_no_graphics_work_and_runs_no_bundle)
{ Scene scene;
  scene.commands.type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
  const std::uint32_t before = scene.commands.recorded;
  CHECK(!scene.session().on_DrawInstanced12(list, 3u, 1u, 0u, 0u));
  CHECK(!scene.session().on_DrawIndexedInstanced12(list, 3u, 1u, 0u, 0, 0u));
  CHECK(!scene.session().on_SetTopology12(list, 4u));
  CHECK(!scene.session().on_SetStencilRef12(list, 1u));
  CHECK(!scene.session().on_SetRootSignature12(list, graphics, wide_root));
  CHECK(!scene.indirect(list, plain_draws));
  CHECK(!scene.session().on_ExecuteBundle12(list, bundle_id));
  CHECK_EQ(scene.commands.recorded, before);
  CHECK(scene.session().on_SetRootSignature12(list, compute, narrow_root));
  CHECK(scene.indirect(list, rooted_dispatches));
  CHECK(scene.session().on_SetDescriptorHeaps12(list, 1u, &shader_heap_id));
  CHECK(scene.session().on_EndEvent12(list));
  CHECK_EQ(scene.commands.recorded, before + 4u);
  CHECK(scene.session().invariants_hold()); }

TEST(d3d12_session_recording, a_copy_list_takes_transfers_and_markers_and_neither_compute_nor_graphics_work)
{ Scene scene;
  scene.commands.type = D3D12_COMMAND_LIST_TYPE_COPY;
  const std::uint32_t before = scene.commands.recorded;
  CHECK(!scene.session().on_Dispatch12(list, 1u, 1u, 1u));
  CHECK(!scene.session().on_SetRootSignature12(list, compute, narrow_root));
  CHECK(!scene.session().on_SetDescriptorHeaps12(list, 1u, &shader_heap_id));
  CHECK(!scene.indirect(list, plain_draws));
  CHECK(!scene.session().on_DrawInstanced12(list, 3u, 1u, 0u, 0u));
  CHECK(!scene.session().on_ExecuteBundle12(list, bundle_id));
  CHECK_EQ(scene.commands.recorded, before);
  CHECK(scene.session().on_EndEvent12(list));
  CHECK(scene.session().on_ResourceBarrier12(list, 0u, nullptr));
  CHECK_EQ(scene.commands.recorded, before + 1u);
  CHECK(scene.session().invariants_hold()); }

TEST(d3d12_session_recording, a_bundle_takes_graphics_and_compute_work_and_plays_on_a_direct_list_alone)
{ Scene scene;
  CHECK(scene.session().on_SetTopology12(bundle_id, 4u));
  CHECK(scene.session().on_DrawInstanced12(bundle_id, 3u, 1u, 0u, 0u));
  CHECK(scene.session().on_SetRootSignature12(bundle_id, compute, narrow_root));
  CHECK(scene.session().on_ExecuteBundle12(list, bundle_id));
  CHECK_EQ(scene.commands.bundle_executions, 1u);
  scene.commands.type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
  CHECK(!scene.session().on_ExecuteBundle12(list, bundle_id));
  scene.commands.type = D3D12_COMMAND_LIST_TYPE_COPY;
  CHECK(!scene.session().on_ExecuteBundle12(list, bundle_id));
  CHECK_EQ(scene.commands.bundle_executions, 1u); }

TEST(d3d12_session_recording, a_bundle_whose_allocator_was_reset_is_played_again_only_after_it_is_reset)
{ Scene scene;
  CHECK(scene.session().on_ResetCommandList12(bundle_id, allocator, 0u));
  CHECK(scene.session().on_DrawInstanced12(bundle_id, 3u, 1u, 0u, 0u));
  CHECK(scene.session().on_ResetCommandAllocator12(allocator));
  CHECK(!scene.session().on_ExecuteBundle12(list, bundle_id));
  CHECK(!scene.session().on_DrawInstanced12(bundle_id, 3u, 1u, 0u, 0u));
  CHECK_EQ(scene.commands.bundle_executions, 0u);
  CHECK(scene.session().on_ResetCommandList12(bundle_id, allocator, 0u));
  CHECK(scene.session().on_ExecuteBundle12(list, bundle_id));
  CHECK_EQ(scene.commands.bundle_executions, 1u);
  CHECK(scene.session().invariants_hold()); }
