#include "executor/d3d/d3d12_root_layout.hpp"
#include "harness/executor/d3d12_session_loopback.hpp"
#include "harness/executor/fake_allocator.hpp"
#include "harness/executor/fake_command_list.hpp"
#include "harness/executor/fake_descriptor_heap.hpp"
#include "harness/executor/fake_device.hpp"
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
constexpr std::uint32_t graphics = 0u;
constexpr std::uint32_t compute = 1u;
constexpr std::uint32_t table = 0u, constants = 1u, cbv = 2u, srv = 3u;
constexpr std::uint32_t view_constant = 0u, view_resource = 1u, view_unordered = 2u;
constexpr std::uint32_t wide_constants = 8u;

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
        CHECK(D3d12RootLayout(wide, 4u).attach(&wide_signature));
        CHECK(D3d12RootLayout(narrow, 1u).attach(&narrow_signature));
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

    av::FakeDevice                               device;
    av::FakeCommandList                          commands, bundle;
    av::FakeAllocator                            alloc;
    av::FakeDescriptorHeap                       shader_heap;
    av::PrivateDataObject<ID3D12RootSignature>   wide_signature, narrow_signature, unlabelled_signature;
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
