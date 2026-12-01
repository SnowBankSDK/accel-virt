#include "executor/shim/d3d12_newer_interfaces.hpp"
#include "harness/executor/d3d12_session_loopback.hpp"
#include "harness/executor/fake_command_list.hpp"
#include "harness/executor/fake_device.hpp"
#include "harness/executor/fake_resource.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

using av::D3dObjectKind;
using namespace av::d3d12proto;

namespace {

constexpr std::uint32_t list = 1u;
constexpr std::uint32_t buffer = 4u;
constexpr std::uint32_t state = 20u;
constexpr std::uint32_t nobody = 77u;
constexpr std::uint32_t heap_default = 1u;
constexpr std::uint32_t heap_upload = 2u;
constexpr std::uint32_t dimension_buffer = 1u;
constexpr std::uint32_t layout_row_major = 1u;
constexpr std::uint64_t buffer_bytes = 1024u;
constexpr std::uint64_t guest_address = 0x300000000ull;
constexpr std::uint64_t host_address = 0x7000u;
constexpr std::uint64_t record_bytes = 64u;
constexpr std::uint32_t failed = 0x80004005u;
constexpr std::uint32_t no_size = 0xFFFFFFFFu;

ResourceDesc buffer_of(std::uint64_t bytes)
{
    ResourceDesc desc = {};
    desc.width = bytes;
    desc.dimension = dimension_buffer;
    desc.height = 1u;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.sample_count = 1u;
    desc.layout = layout_row_major;
    return desc;
}

std::uint32_t references_of(IUnknown *object)
{
    object->AddRef();
    return object->Release();
}

class FakeStateObject final : public ID3D12StateObjectProperties {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **object) override
    {
        if (iid != __uuidof(ID3D12StateObjectProperties)) {
            *object = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        *object = static_cast<ID3D12StateObjectProperties *>(this);
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override { return --references; }
    void *STDMETHODCALLTYPE GetShaderIdentifier(const char16_t *name) override
    {
        remember(name);
        return std::memcmp(asked, u"raygen", sizeof u"raygen") == 0 ? identifier : nullptr;
    }
    UINT64 STDMETHODCALLTYPE GetShaderStackSize(const char16_t *name) override
    {
        remember(name);
        return shader_stack;
    }
    UINT64 STDMETHODCALLTYPE GetPipelineStackSize() override { return pipeline_stack; }
    void STDMETHODCALLTYPE   SetPipelineStackSize(UINT64 bytes) override { set_stack = bytes; }

    ULONG         references = 1u;
    std::uint32_t identifier[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
    char16_t      asked[16] = {};
    UINT64        shader_stack = 0u;
    UINT64        pipeline_stack = 0u;
    UINT64        set_stack = 0u;

private:
    void remember(const char16_t *name)
    {
        std::uint32_t at = 0u;
        for (; name[at] != u'\0' && at + 1u < 16u; at++) asked[at] = name[at];
        asked[at] = u'\0';
    }
};

class Scene {
public:
    Scene()
    {
        rig.place(device);
        written.gpu_address = host_address;
        device.committed = &written;
        CHECK_STATUS(rig.objects().insert(list, D3dObjectKind::list12, &commands), av::Status::ok);
        CHECK_STATUS(rig.objects().insert(state, D3dObjectKind::state_object12, &properties), av::Status::ok);
        CHECK(session().on_CreateCommittedResourceAsync12(buffer, HeapProperties{heap_default, 0u, 0u, 0u}, 0u,
                                                          buffer_of(buffer_bytes), 0u, ClearValue{}, guest_address));
    }

    av::D3d12Session &session() { return rig.session(); }

    av::FakeDevice           device;
    av::FakeCommandList      commands;
    av::FakeResource         written;
    FakeStateObject          properties;
    av::D3d12SessionLoopback rig;
};

const RayTable raygen_record = {guest_address, record_bytes, 0u};
const RayTable none = {};

}

TEST(d3d12_session_on_CreateCommittedResourceAsync12, a_buffer_the_host_makes_is_kept_under_its_id)
{ Scene scene;
  CHECK(scene.rig.objects().find(buffer, D3dObjectKind::resource12) == &scene.written);
  CHECK_EQ(references_of(&scene.written), 2u);
  CHECK(scene.session().invariants_hold()); }

TEST(d3d12_session_on_CreateCommittedResourceAsync12, a_buffer_the_host_refuses_is_remembered_until_the_guest_destroys_it)
{ Scene scene;
  scene.device.committed = nullptr;
  CHECK(scene.session().on_CreateCommittedResourceAsync12(9u, HeapProperties{heap_default, 0u, 0u, 0u}, 0u,
                                                          buffer_of(buffer_bytes), 0u, ClearValue{}, 0x400000000ull));
  CHECK(scene.rig.objects().find(9u, D3dObjectKind::resource12) == nullptr);
  CHECK(scene.session().on_Destroy12(9u));
  CHECK(!scene.session().on_Destroy12(9u)); }

TEST(d3d12_session_on_CreateCommittedResourceAsync12, a_create_with_no_device_or_outside_the_default_heap_is_refused_and_not_remembered)
{ av::D3d12SessionLoopback lonely;
  CHECK(!lonely.session().on_CreateCommittedResourceAsync12(9u, HeapProperties{heap_default, 0u, 0u, 0u}, 0u,
                                                            buffer_of(buffer_bytes), 0u, ClearValue{}, 0u));
  CHECK(!lonely.session().on_Destroy12(9u));
  Scene scene;
  CHECK(!scene.session().on_CreateCommittedResourceAsync12(9u, HeapProperties{heap_upload, 0u, 0u, 0u}, 0u,
                                                           buffer_of(buffer_bytes), 0u, ClearValue{}, 0u));
  CHECK(!scene.session().on_Destroy12(9u)); }

TEST(d3d12_session_on_StateObjectIdentifier12, a_named_shader_answers_the_host_identifier_and_an_unknown_one_answers_none)
{ Scene scene;
  ShaderIdentifier identifier = {};
  std::uint32_t    found = 9u;
  const char16_t   raygen[] = u"raygen";
  CHECK(scene.session().on_StateObjectIdentifier12(state, reinterpret_cast<const std::uint8_t *>(raygen),
                                                   sizeof raygen - sizeof(char16_t), found, identifier));
  CHECK_EQ(found, 1u);
  CHECK_EQ(std::memcmp(identifier.value, scene.properties.identifier, sizeof identifier.value), 0);
  CHECK_EQ(std::memcmp(scene.properties.asked, u"raygen", sizeof u"raygen"), 0);
  const char16_t miss[] = u"miss";
  CHECK(scene.session().on_StateObjectIdentifier12(state, reinterpret_cast<const std::uint8_t *>(miss),
                                                   sizeof miss - sizeof(char16_t), found, identifier));
  CHECK_EQ(found, 0u);
  CHECK_EQ(identifier.value[0], 0u);
  CHECK_EQ(scene.properties.references, 1u); }

TEST(d3d12_session_on_StateObjectIdentifier12, an_unknown_object_or_an_empty_or_odd_name_is_refused)
{ Scene scene;
  ShaderIdentifier identifier = {};
  std::uint32_t    found = 9u;
  const char16_t   raygen[] = u"raygen";
  const auto      *bytes = reinterpret_cast<const std::uint8_t *>(raygen);
  CHECK(!scene.session().on_StateObjectIdentifier12(nobody, bytes, 12u, found, identifier));
  CHECK_EQ(found, 0u);
  CHECK(!scene.session().on_StateObjectIdentifier12(list, bytes, 12u, found, identifier));
  CHECK(!scene.session().on_StateObjectIdentifier12(state, bytes, 0u, found, identifier));
  CHECK(!scene.session().on_StateObjectIdentifier12(state, bytes, 11u, found, identifier));
  CHECK(!scene.session().on_StateObjectIdentifier12(state, nullptr, 12u, found, identifier));
  CHECK_EQ(scene.properties.asked[0], u'\0'); }

TEST(d3d12_session_on_StateObjectStackSize12, no_name_asks_the_pipeline_and_a_name_asks_that_shader)
{ Scene scene;
  scene.properties.pipeline_stack = 512u;
  scene.properties.shader_stack = 96u;
  std::uint32_t size = 0u;
  CHECK(scene.session().on_StateObjectStackSize12(state, nullptr, 0u, size));
  CHECK_EQ(size, 512u);
  const char16_t hit[] = u"hit";
  CHECK(scene.session().on_StateObjectStackSize12(state, reinterpret_cast<const std::uint8_t *>(hit),
                                                  sizeof hit - sizeof(char16_t), size));
  CHECK_EQ(size, 96u);
  CHECK_EQ(std::memcmp(scene.properties.asked, u"hit", sizeof u"hit"), 0); }

TEST(d3d12_session_on_StateObjectStackSize12, a_size_past_32_bits_or_the_invalid_marker_answers_the_invalid_marker)
{ Scene scene;
  std::uint32_t size = 0u;
  scene.properties.pipeline_stack = no_size;
  CHECK(scene.session().on_StateObjectStackSize12(state, nullptr, 0u, size));
  CHECK_EQ(size, no_size);
  scene.properties.pipeline_stack = ~UINT64{0};
  CHECK(scene.session().on_StateObjectStackSize12(state, nullptr, 0u, size));
  CHECK_EQ(size, no_size);
  scene.properties.pipeline_stack = no_size - 1u;
  CHECK(scene.session().on_StateObjectStackSize12(state, nullptr, 0u, size));
  CHECK_EQ(size, no_size - 1u); }

TEST(d3d12_session_on_StateObjectStackSize12, an_unknown_object_or_an_odd_name_is_refused)
{ Scene scene;
  std::uint32_t size = 7u;
  const char16_t hit[] = u"hit";
  CHECK(!scene.session().on_StateObjectStackSize12(nobody, nullptr, 0u, size));
  CHECK(!scene.session().on_StateObjectStackSize12(state, reinterpret_cast<const std::uint8_t *>(hit), 3u, size));
  CHECK_EQ(size, 7u); }

TEST(d3d12_session_on_SetPipelineStackSize12, reaches_the_state_object_it_names_only)
{ Scene scene;
  CHECK(scene.session().on_SetPipelineStackSize12(state, 4096u));
  CHECK(scene.properties.set_stack == 4096u);
  CHECK(!scene.session().on_SetPipelineStackSize12(nobody, 8u));
  CHECK(!scene.session().on_SetPipelineStackSize12(buffer, 8u));
  CHECK(scene.properties.set_stack == 4096u);
  CHECK_EQ(scene.properties.references, 1u); }

TEST(d3d12_session_on_SetStateObject12, the_list_sets_the_state_object_and_keeps_it_alive_after_the_guest_destroys_it)
{ Scene scene;
  CHECK(scene.session().on_SetStateObject12(list, state));
  CHECK(static_cast<void *>(scene.commands.state_object) == static_cast<void *>(&scene.properties));
  CHECK_EQ(scene.properties.references, 2u);
  CHECK(scene.session().on_Destroy12(state));
  CHECK_EQ(scene.properties.references, 1u);
  CHECK(scene.session().on_Destroy12(list));
  CHECK_EQ(scene.properties.references, 0u); }

TEST(d3d12_session_on_SetStateObject12, an_unknown_list_or_object_records_nothing)
{ Scene scene;
  CHECK(!scene.session().on_SetStateObject12(nobody, state));
  CHECK(!scene.session().on_SetStateObject12(list, nobody));
  CHECK(!scene.session().on_SetStateObject12(list, buffer));
  scene.commands.extended = false;
  CHECK(!scene.session().on_SetStateObject12(list, state));
  CHECK_EQ(scene.commands.recorded, 0u);
  CHECK_EQ(scene.properties.references, 1u); }

TEST(d3d12_session_on_DispatchRays12, rays_dispatch_through_the_host_address_of_their_tables)
{ Scene scene;
  scene.rig.trace_rays(1u);
  const RayTable miss = {guest_address + 128u, 128u, 64u};
  CHECK(scene.session().on_DispatchRays12(list, raygen_record, miss, none, none, 8u, 4u, 2u));
  CHECK_EQ(scene.commands.ray_dispatches, 1u);
  const av::d3d12new::DispatchRaysDesc &rays = scene.commands.last_rays;
  CHECK(rays.raygen.start == host_address);
  CHECK(rays.raygen.size == record_bytes);
  CHECK(rays.miss.start == host_address + 128u);
  CHECK(rays.miss.size == 128u);
  CHECK(rays.miss.stride == 64u);
  CHECK(rays.hit.start == 0u);
  CHECK(rays.callable.size == 0u);
  CHECK_EQ(rays.width, 8u);
  CHECK_EQ(rays.height, 4u);
  CHECK_EQ(rays.depth, 2u);
  CHECK_EQ(references_of(&scene.written), 3u);
  CHECK(scene.session().invariants_hold()); }

TEST(d3d12_session_on_DispatchRays12, a_host_without_raytracing_dispatches_no_rays)
{ Scene scene;
  CHECK(!scene.session().on_DispatchRays12(list, raygen_record, none, none, none, 1u, 1u, 1u));
  CHECK_EQ(scene.commands.ray_dispatches, 0u);
  av::D3d12SessionLoopback lonely;
  CHECK(!lonely.session().on_DispatchRays12(list, raygen_record, none, none, none, 1u, 1u, 1u)); }

TEST(d3d12_session_on_DispatchRays12, no_rays_too_many_rays_or_a_table_that_does_not_hold_is_refused)
{ Scene scene;
  scene.rig.trace_rays(1u);
  CHECK(!scene.session().on_DispatchRays12(nobody, raygen_record, none, none, none, 1u, 1u, 1u));
  CHECK(!scene.session().on_DispatchRays12(list, none, none, none, none, 1u, 1u, 1u));
  CHECK(!scene.session().on_DispatchRays12(list, raygen_record, none, none, none, 0u, 1u, 1u));
  CHECK(!scene.session().on_DispatchRays12(list, raygen_record, none, none, none, 1u, 0u, 1u));
  CHECK(!scene.session().on_DispatchRays12(list, raygen_record, none, none, none, 1u, 1u, 0u));
  CHECK(!scene.session().on_DispatchRays12(list, raygen_record, none, none, none, 1u << 15u, 1u << 15u, 2u));
  CHECK(!scene.session().on_DispatchRays12(list, raygen_record, none, none, none, 1u << 16u, 1u << 15u, 1u));
  CHECK(scene.session().on_DispatchRays12(list, raygen_record, none, none, none, 1u << 15u, 1u << 15u, 1u));
  CHECK_EQ(scene.commands.ray_dispatches, 1u);
  const RayTable misaligned = {guest_address + 32u, record_bytes, 0u};
  CHECK(!scene.session().on_DispatchRays12(list, misaligned, none, none, none, 1u, 1u, 1u));
  const RayTable small_record = {guest_address, 16u, 0u};
  CHECK(!scene.session().on_DispatchRays12(list, small_record, none, none, none, 1u, 1u, 1u));
  const RayTable odd_stride = {guest_address, 128u, 48u};
  CHECK(!scene.session().on_DispatchRays12(list, raygen_record, odd_stride, none, none, 1u, 1u, 1u));
  const RayTable past_buffer = {guest_address + buffer_bytes - 64u, 128u, 64u};
  CHECK(!scene.session().on_DispatchRays12(list, raygen_record, none, past_buffer, none, 1u, 1u, 1u));
  const RayTable unmapped = {0x500000000ull, 64u, 64u};
  CHECK(!scene.session().on_DispatchRays12(list, raygen_record, none, none, unmapped, 1u, 1u, 1u));
  CHECK_EQ(scene.commands.ray_dispatches, 1u); }

TEST(d3d12_session_on_CopyAccelerationStructure12, a_copy_of_nothing_built_or_misaligned_or_of_an_unknown_mode_is_refused)
{ Scene scene;
  CHECK(!scene.session().on_CopyAccelerationStructure12(list, guest_address + 256u, guest_address, 0u));
  scene.rig.trace_rays(1u);
  CHECK(!scene.session().on_CopyAccelerationStructure12(nobody, guest_address + 256u, guest_address, 0u));
  CHECK(!scene.session().on_CopyAccelerationStructure12(list, guest_address + 256u, guest_address, 2u));
  CHECK(!scene.session().on_CopyAccelerationStructure12(list, guest_address + 128u, guest_address, 0u));
  CHECK(!scene.session().on_CopyAccelerationStructure12(list, guest_address + 256u, guest_address + 64u, 1u));
  CHECK(!scene.session().on_CopyAccelerationStructure12(list, guest_address + 256u, guest_address, 0u));
  CHECK(!scene.session().on_CopyAccelerationStructure12(list, guest_address + 256u, guest_address, 1u));
  CHECK_EQ(scene.commands.recorded, 0u); }

TEST(d3d12_session_on_EmitAccelerationStructurePostbuild12, sizes_of_nothing_built_or_into_a_bad_destination_are_refused)
{ Scene scene;
  const std::uint64_t sources[2] = {guest_address, guest_address + 256u};
  CHECK(!scene.session().on_EmitAccelerationStructurePostbuild12(list, 0u, guest_address + 512u, 1u, sources));
  scene.rig.trace_rays(1u);
  CHECK(!scene.session().on_EmitAccelerationStructurePostbuild12(nobody, 0u, guest_address + 512u, 1u, sources));
  CHECK(!scene.session().on_EmitAccelerationStructurePostbuild12(list, 1u, guest_address + 512u, 1u, sources));
  CHECK(!scene.session().on_EmitAccelerationStructurePostbuild12(list, 0u, guest_address + 512u, 0u, sources));
  CHECK(!scene.session().on_EmitAccelerationStructurePostbuild12(list, 0u, guest_address + 512u, 1u, nullptr));
  CHECK(!scene.session().on_EmitAccelerationStructurePostbuild12(list, 0u, guest_address + 4u, 1u, sources));
  CHECK(!scene.session().on_EmitAccelerationStructurePostbuild12(list, 3u, 0x500000000ull, 1u, sources));
  CHECK(!scene.session().on_EmitAccelerationStructurePostbuild12(list, 3u, guest_address + 512u, 2u, sources));
  CHECK_EQ(scene.commands.recorded, 0u); }

TEST(d3d12_session_on_BuildAccelerationStructure12, a_host_device_without_raytracing_builds_nothing)
{ Scene scene;
  scene.rig.trace_rays(1u);
  CHECK(!scene.session().on_BuildAccelerationStructure12(list, 1u, 0u, 0u, 0u, guest_address, 0u, guest_address + 256u,
                                                         0u, 0u, nullptr, 0u, nullptr));
  CHECK(!scene.session().on_BuildAccelerationStructure12(nobody, 1u, 0u, 0u, 0u, guest_address, 0u, guest_address + 256u,
                                                         0u, 0u, nullptr, 0u, nullptr));
  CHECK_EQ(scene.commands.recorded, 0u);
  CHECK_EQ(references_of(&scene.written), 2u); }

TEST(d3d12_session_on_AccelerationStructurePrebuild12, a_host_device_without_raytracing_answers_failure_and_no_sizes)
{ Scene scene;
  scene.rig.trace_rays(1u);
  std::uint32_t hresult = 0u;
  std::uint64_t result_bytes = 9u, scratch_bytes = 9u, update_bytes = 9u;
  CHECK(!scene.session().on_AccelerationStructurePrebuild12(1u, 0u, 0u, 0u, 0u, nullptr, hresult, result_bytes,
                                                            scratch_bytes, update_bytes));
  CHECK_EQ(hresult, failed);
  CHECK(result_bytes == 0u);
  CHECK(scratch_bytes == 0u);
  CHECK(update_bytes == 0u);
  av::D3d12SessionLoopback lonely;
  hresult = 0u;
  CHECK(!lonely.session().on_AccelerationStructurePrebuild12(1u, 0u, 0u, 0u, 0u, nullptr, hresult, result_bytes,
                                                             scratch_bytes, update_bytes));
  CHECK_EQ(hresult, failed); }

TEST(d3d12_session_on_CreateStateObject12, a_host_device_without_raytracing_makes_no_state_object)
{ Scene scene;
  scene.rig.trace_rays(1u);
  std::uint32_t hresult = 0u;
  CHECK(!scene.session().on_CreateStateObject12(21u, 0u, 0u, 0u, nullptr, 0u, nullptr, 0u, nullptr, nullptr, 0u,
                                                nullptr, 0u, hresult));
  CHECK_EQ(hresult, failed);
  CHECK(scene.rig.objects().find(21u, D3dObjectKind::state_object12) == nullptr);
  av::D3d12SessionLoopback lonely;
  hresult = 0u;
  CHECK(!lonely.session().on_CreateStateObject12(21u, 0u, 0u, 0u, nullptr, 0u, nullptr, 0u, nullptr, nullptr, 0u,
                                                 nullptr, 0u, hresult));
  CHECK_EQ(hresult, failed); }
