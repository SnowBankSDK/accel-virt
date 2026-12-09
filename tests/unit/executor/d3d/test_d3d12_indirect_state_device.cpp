#include "fixtures/d3d12/triangle_ps.hpp"
#include "fixtures/d3d12/triangle_vs.hpp"
#include "executor/d3d/d3d_backend.hpp"
#include "executor/host_memory_source.hpp"
#include "executor/owned_fd.hpp"
#include "executor/sharing/host_shares.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/d3d12_host_device.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "executor/source_memory.hpp"
#include "harness/executor/d3d12_answers.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/d3d12/d3d12_dispatch_client.h"
#include "proto/resources/host_memory_request.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <string>

namespace {

using namespace av::d3d12proto;

constexpr std::uint32_t size = 64u;
constexpr std::uint32_t row_pitch = size * 4u;
constexpr std::uint32_t format_b8g8r8a8 = 87u;
constexpr std::uint32_t format_r32g32 = 16u;
constexpr std::uint32_t format_r32g32b32a32 = 2u;
constexpr std::uint32_t format_r16_uint = 57u;
constexpr std::uint64_t heap_bytes = 64u * 1024u;
constexpr std::uint64_t readback_address = 0x100000000ull;
constexpr std::uint64_t upload_address = 0x200000000ull;
constexpr std::size_t region_bytes = 16u << 20u;
constexpr std::size_t lent_bytes = 8u << 20u;
constexpr std::uint32_t state_render_target = 0x4u;
constexpr std::uint32_t state_copy_dest = 0x400u;
constexpr std::uint32_t state_copy_source = 0x800u;
constexpr std::uint32_t state_generic_read = 0xac3u;
constexpr std::uint32_t regions = 3u;
constexpr std::uint32_t clear_colour = 0xff0000ffu;

constexpr std::uint64_t vertices_at = 0u;
constexpr std::uint64_t indices_at = 1024u;
constexpr std::uint64_t tints_at = 2048u;
constexpr std::uint64_t arguments_at = 4096u;
constexpr std::uint64_t counts_at = 8192u;

constexpr std::uint32_t argument_draw_indexed = 1u;
constexpr std::uint32_t argument_vertex_buffer_view = 3u;
constexpr std::uint32_t argument_index_buffer_view = 4u;
constexpr std::uint64_t local_indices_at = 1536u;
constexpr std::uint32_t argument_constant = 5u;
constexpr std::uint32_t argument_constant_buffer_view = 6u;
constexpr std::uint32_t parameter_constants = 1u;
constexpr std::uint32_t parameter_cbv = 2u;
constexpr std::uint32_t visibility_pixel = 5u;

enum : std::uint32_t {
    queue = 1u, allocator, list, target, rtv_heap, readback_heap, readback, upload_heap, upload, root, pipeline,
    signature, bundle_allocator, bundle
};

constexpr std::uint32_t list_type_bundle = 1u;

constexpr std::uint64_t no_root_view = ~std::uint64_t{0};
constexpr std::uint64_t white_tint = upload_address + tints_at + 256u * regions;
// Inside no range the guest placed a resource at.
constexpr std::uint64_t unplaced_address = 0x7000000000ull;
// A tint of zeros multiplies the white vertices to transparent black.
constexpr std::uint32_t zeros_colour = 0u;

struct Vertex {
    float x, y;
    float r, g, b, a;
};

struct Tint {
    float r, g, b, a;
    std::uint32_t colour;
};

constexpr Tint tints[regions + 1u] = {
    {1.0f, 0.0f, 0.0f, 1.0f, 0xffff0000u},
    {0.0f, 1.0f, 0.0f, 1.0f, 0xff00ff00u},
    {1.0f, 1.0f, 0.0f, 1.0f, 0xffffff00u},
    {1.0f, 1.0f, 1.0f, 1.0f, 0xffffffffu},
};

struct DrawIndexed {
    std::uint32_t index_count, instance_count, first_index;
    std::int32_t base_vertex;
    std::uint32_t first_instance;
};

const char *const wanted_gpu = std::getenv("AV_TEST_HOST_GPU");

bool is_wanted(av::LoaderHostApis &apis, std::uint32_t index)
{
    if (wanted_gpu == nullptr) return true;
    std::uint8_t uuid[16] = {};
    apis.gpu_uuid(index, uuid);
    char text[33] = {};
    for (std::uint32_t at = 0u; at < 16u; at++) std::snprintf(text + 2u * at, 3u, "%02x", uuid[at]);
    return std::strcmp(text, wanted_gpu) == 0;
}

constexpr const char *without_generated_commands = "deviceGeneratedCommands";
constexpr const char *without_sparse_residency = "deviceGeneratedCommands,sparseResidencyBuffer";

class Withheld {
public:
    explicit Withheld(const char *features)
    {
        if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
        setenv("AV_TEST_HOST_WITHOUT", features, 1);
    }
    ~Withheld() { unsetenv("AV_TEST_HOST_WITHOUT"); }
};

const av::HostMemoryRequest upload_memory(av::HostMemoryRequest::Kind::upload, 0u);
const av::HostMemoryRequest readback_memory(av::HostMemoryRequest::Kind::readback, 0u);

ResourceDesc buffer_of(std::uint64_t bytes)
{
    ResourceDesc desc = {};
    desc.width = bytes;
    desc.dimension = 1u;
    desc.height = 1u;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.sample_count = 1u;
    desc.layout = 1u;
    return desc;
}

bool imports(av::D3d12HostDevice &device, av::D3dLoopback &wire)
{
    const std::uint64_t memory = wire.open_memory(readback_memory, heap_bytes);
    const av::SourceMemory *const held = wire.source_memory(memory);
    av::OwnedFd shared;
    const bool exported = held != nullptr && held->share(shared);
    ID3D12Heap *const imported = exported ? device.import_dmabuf_heap(held->pointer(), shared.fd(), held->size()) : nullptr;
    wire.close_memory(memory);
    if (imported == nullptr) return false;
    imported->Release();
    return true;
}

class Rig {
public:
    explicit Rig(av::D3dLoopback &wire) : wire_(wire) {}

    void make(std::uint32_t parameter_type, const IndirectArgument &state_argument, std::uint32_t command_bytes)
    {
        const IndirectArgument arguments[1] = {state_argument};
        make(parameter_type, arguments, 1u, command_bytes);
    }

    void make(std::uint32_t parameter_type, const IndirectArgument *state_arguments, std::uint32_t state_count,
              std::uint32_t command_bytes)
    {
        std::uint32_t hresult = 1u;
        CHECK(av_d3d12_OpenDevice12(wire_, 0u, &hresult));
        CHECK_EQ(hresult, 0u);
        CHECK(av_d3d12_CreateCommandQueue12(wire_, queue, 0u, 0u, 0u));
        CHECK(av_d3d12_CreateCommandAllocator12(wire_, allocator, 0u));
        CHECK(av_d3d12_CreateCommandList12(wire_, list, allocator, 0u, 0u));
        CHECK(av_d3d12_CloseCommandList12(wire_, list));

        ResourceDesc texture = {};
        texture.width = size;
        texture.dimension = 3u;
        texture.height = size;
        texture.depth_or_array = 1u;
        texture.mip_levels = 1u;
        texture.format = format_b8g8r8a8;
        texture.sample_count = 1u;
        texture.flags = 0x1u;
        CHECK(av_d3d12_CreateCommittedResource12(wire_, target, HeapProperties{1u, 0u, 0u, 0u}, 0u, texture,
                                                  state_render_target, ClearValue{}, 0u));
        CHECK(av_d3d12_CreateDescriptorHeap12(wire_, rtv_heap, 2u, 1u, 0u));
        ViewDesc view = {};
        view.resource = target;
        CHECK(av_d3d12_CreateRenderTargetView12(wire_, DescriptorRef{rtv_heap, 0u}, 0u, view));

        readback_memory_ = wire_.open_memory(readback_memory, heap_bytes);
        CHECK(readback_memory_ != 0u);
        CHECK(av_d3d12_CreateHeap12(wire_, readback_heap, HeapProperties{3u, 0u, 0u, 0u}, 0u, heap_bytes, 0u,
                                     readback_memory_, 0u));
        CHECK(av_d3d12_CreatePlacedResource12(wire_, readback, readback_heap, 0u, buffer_of(row_pitch * size),
                                               state_copy_dest, ClearValue{}, readback_address));

        upload_memory_ = wire_.open_memory(upload_memory, heap_bytes);
        CHECK(upload_memory_ != 0u);
        CHECK(av_d3d12_CreateHeap12(wire_, upload_heap, HeapProperties{2u, 0u, 0u, 0u}, 0u, heap_bytes, 0u,
                                     upload_memory_, 0u));
        CHECK(av_d3d12_CreatePlacedResource12(wire_, upload, upload_heap, 0u, buffer_of(heap_bytes), state_generic_read,
                                               ClearValue{}, upload_address));

        Vertex vertices[4u * regions] = {};
        std::uint16_t indices[6u * regions] = {};
        for (std::uint32_t k = 0u; k < regions; k++) {
            const float x0 = -1.0f + 2.0f * float(k) / float(regions), x1 = -1.0f + 2.0f * float(k + 1u) / float(regions);
            vertices[4u * k + 0u] = {x0, -1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
            vertices[4u * k + 1u] = {x0, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
            vertices[4u * k + 2u] = {x1, -1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
            vertices[4u * k + 3u] = {x1, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
            const std::uint16_t first = static_cast<std::uint16_t>(4u * k);
            const std::uint16_t quad[6] = {first, static_cast<std::uint16_t>(first + 1u), static_cast<std::uint16_t>(first + 2u),
                                           static_cast<std::uint16_t>(first + 2u), static_cast<std::uint16_t>(first + 1u),
                                           static_cast<std::uint16_t>(first + 3u)};
            std::memcpy(indices + 6u * k, quad, sizeof(quad));
        }
        std::memcpy(wire_.memory(upload_memory_, vertices_at), vertices, sizeof(vertices));
        std::memcpy(wire_.memory(upload_memory_, indices_at), indices, sizeof(indices));
        for (std::uint32_t k = 0u; k <= regions; k++)
            std::memcpy(wire_.memory(upload_memory_, local_indices_at + 16u * k), indices, 6u * sizeof(std::uint16_t));
        for (std::uint32_t k = 0u; k <= regions; k++) {
            const float tint[4] = {tints[k].r, tints[k].g, tints[k].b, tints[k].a};
            std::memcpy(wire_.memory(upload_memory_, tints_at + 256u * k), tint, sizeof(tint));
        }

        const RootParameter tint = {parameter_type, visibility_pixel, 0u, 0u, parameter_type == parameter_constants ? 4u : 0u,
                                    0u, 0u, 0u};
        CHECK(av_d3d12_CreateRootSignature12(wire_, root, 0x1u, 1u, &tint, 0u, nullptr, 0u, nullptr));

        GraphicsState state = {};
        for (RenderTargetBlend &blend : state.targets) {
            blend.src_blend = blend.src_blend_alpha = 2u;
            blend.dest_blend = blend.dest_blend_alpha = 1u;
            blend.blend_op = blend.blend_op_alpha = 1u;
            blend.logic_op = 4u;
            blend.write_mask = 0xfu;
        }
        state.sample_mask = 0xffffffffu;
        state.rasterizer.fill_mode = 3u;
        state.rasterizer.cull_mode = 1u;
        state.rasterizer.depth_clip = 1u;
        state.depth_stencil.depth_func = 2u;
        state.topology_type = 3u;
        state.render_targets = 1u;
        state.rtv_formats[0] = format_b8g8r8a8;
        state.sample_count = 1u;
        const InputElement elements[2] = {{0u, 0u, format_r32g32, 0u, 0u, 0u}, {0u, 8u, format_r32g32b32a32, 0u, 0u, 1u}};
        SignatureEntry signatures[8] = {};
        std::uint32_t count = 0u;
        for (const SignatureEntry &entry : triangle_vs::signatures) signatures[count++] = entry;
        for (const SignatureEntry &entry : triangle_ps::signatures) signatures[count++] = entry;
        CHECK(av_d3d12_CreateGraphicsPipeline12(wire_, pipeline, root, state, 2u, elements, count, signatures, 0u,
                                                 nullptr, 0u, nullptr, 0xFFFFFFFFu, triangle_vs::program,
                                                 triangle_vs::program_bytes, nullptr, 0u, nullptr, 0u, nullptr, 0u,
                                                 triangle_ps::program, triangle_ps::program_bytes, nullptr, 0u, nullptr,
                                                 0u, nullptr, 0u));

        IndirectArgument taken[4] = {};
        for (std::uint32_t i = 0u; i < state_count; i++) taken[i] = state_arguments[i];
        taken[state_count] = {argument_draw_indexed, 0u, 0u, 0u};
        command_bytes_ = command_bytes;
        // A signature that sets no root argument takes no root signature.
        CHECK(av_d3d12_CreateCommandSignature12(wire_, signature, state_count == 0u ? 0u : root, command_bytes,
                                                 state_count + 1u, taken));
        CHECK_EQ(wire_.refused(), 0u);
    }

    void command(std::uint32_t index, const void *state, std::uint32_t state_bytes)
    {
        command(index, state, state_bytes, DrawIndexed{6u, 1u, 6u * (index % regions), 0, 0u});
    }

    void command(std::uint32_t index, const void *state, std::uint32_t state_bytes, const DrawIndexed &draw)
    {
        std::uint8_t *const at = wire_.memory(upload_memory_, arguments_at + std::uint64_t{command_bytes_} * index);
        if (state_bytes != 0u) std::memcpy(at, state, state_bytes);
        std::memcpy(at + state_bytes, &draw, sizeof(draw));
    }

    void count(std::uint32_t value) { std::memcpy(wire_.memory(upload_memory_, counts_at), &value, sizeof(value)); }

    // A recording command the session refuses removes the device, which Finish12 answers.
    bool bundle_records_indirect()
    {
        CHECK(av_d3d12_CreateCommandAllocator12(wire_, bundle_allocator, list_type_bundle));
        CHECK(av_d3d12_CreateCommandList12(wire_, bundle, bundle_allocator, list_type_bundle, 0u));
        CHECK(av_d3d12_SetRootSignature12(wire_, bundle, 0u, root));
        CHECK(av_d3d12_SetPipelineState12(wire_, bundle, pipeline));
        std::uint32_t removed = 1u;
        CHECK(av_d3d12_Finish12(wire_, &removed));
        CHECK_EQ(removed, 0u);
        CHECK(av_d3d12_ExecuteIndirect12(wire_, bundle, signature, regions, upload, arguments_at, 0u, 0u));
        CHECK(av_d3d12_Finish12(wire_, &removed));
        const bool recorded = removed == 0u;
        CHECK(av_d3d12_CloseCommandList12(wire_, bundle));
        CHECK(av_d3d12_Destroy12(wire_, bundle));
        CHECK(av_d3d12_Destroy12(wire_, bundle_allocator));
        CHECK(av_d3d12_Finish12(wire_, &removed));
        CHECK_EQ(wire_.refused(), 0u);
        return recorded;
    }

    // root_view is the address the list sets its root constant buffer view to, or no_root_view to leave it unset.
    void execute(std::uint32_t max_commands, bool counted, std::uint64_t root_view)
    {
        CHECK(av_d3d12_ResetCommandAllocator12(wire_, allocator));
        CHECK(av_d3d12_ResetCommandList12(wire_, list, allocator, 0u));
        CHECK(av_d3d12_ClearRenderTargetView12(wire_, list, DescriptorRef{rtv_heap, 0u}, Float4{{0.0f, 0.0f, 1.0f, 1.0f}},
                                                0u, nullptr));
        const DescriptorRef targets[1] = {{rtv_heap, 0u}};
        CHECK(av_d3d12_SetRenderTargets12(wire_, list, 1u, targets, 0u, DescriptorRef{}));
        const Viewport viewport = {0.0f, 0.0f, float(size), float(size), 0.0f, 1.0f};
        CHECK(av_d3d12_SetViewports12(wire_, list, 1u, &viewport));
        const Rect scissor = {0, 0, int(size), int(size)};
        CHECK(av_d3d12_SetScissorRects12(wire_, list, 1u, &scissor));
        CHECK(av_d3d12_SetRootSignature12(wire_, list, 0u, root));
        CHECK(av_d3d12_SetPipelineState12(wire_, list, pipeline));
        if (root_view != no_root_view) CHECK(av_d3d12_SetRootView12(wire_, list, 0u, 0u, 0u, root_view));
        const VertexBufferView binding = {upload_address + vertices_at, 4u * regions * sizeof(Vertex), sizeof(Vertex)};
        CHECK(av_d3d12_SetVertexBuffers12(wire_, list, 0u, 1u, &binding));
        CHECK(av_d3d12_SetIndexBuffer12(wire_, list, upload_address + indices_at, 6u * regions * 2u, format_r16_uint));
        CHECK(av_d3d12_SetTopology12(wire_, list, 4u));
        CHECK(av_d3d12_ExecuteIndirect12(wire_, list, signature, max_commands, upload, arguments_at, counted ? upload : 0u,
                                          counted ? counts_at : 0u));

        const Barrier to_copy = {0u, 0u, target, 0xffffffffu, state_render_target, state_copy_source, 0u, 0u};
        CHECK(av_d3d12_ResourceBarrier12(wire_, list, 1u, &to_copy));
        CopyLocation into = {};
        into.resource = readback;
        into.type = 1u;
        into.format = format_b8g8r8a8;
        into.width = size;
        into.height = size;
        into.depth = 1u;
        into.row_pitch = row_pitch;
        CopyLocation from = {};
        from.resource = target;
        CHECK(av_d3d12_CopyTextureRegion12(wire_, list, into, 0u, 0u, 0u, from, 0u, Box{}));
        const Barrier back = {0u, 0u, target, 0xffffffffu, state_copy_source, state_render_target, 0u, 0u};
        CHECK(av_d3d12_ResourceBarrier12(wire_, list, 1u, &back));
        CHECK(av_d3d12_CloseCommandList12(wire_, list));
        const std::uint32_t lists[1] = {list};
        CHECK(av_d3d12_ExecuteCommandLists12(wire_, queue, 1u, lists));
        std::uint32_t removed = 1u;
        CHECK(av_d3d12_Finish12(wire_, &removed));
        CHECK_EQ(removed, 0u);
        CHECK_EQ(wire_.refused(), 0u);
    }

    std::uint32_t region(std::uint32_t k) const
    {
        std::uint32_t value = 0u;
        const std::uint32_t x = (2u * k + 1u) * size / (2u * regions);
        std::memcpy(&value, wire_.memory(readback_memory_, (size / 2u) * row_pitch + x * 4u), sizeof(value));
        return value;
    }

private:
    av::D3dLoopback &wire_;
    std::uint64_t    readback_memory_ = 0u;
    std::uint64_t    upload_memory_ = 0u;
    std::uint32_t    command_bytes_ = 0u;
};

template <typename Judge>
void on_each_gpu(Judge judge, const char *withheld_features = without_generated_commands)
{
    Withheld withheld(withheld_features);
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    apis.open();
    std::uint32_t judged = 0u;
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++) {
        av::D3d11HostDevice *const device11 = apis.d3d11_device(index);
        av::D3d12HostDevice *const device12 = apis.d3d12_device(index);
        av::HostMemorySource *const source = apis.memory_source(index);
        if (device11 == nullptr || device12 == nullptr || source == nullptr || !is_wanted(apis, index)) continue;
        source->honour_guest_pat();
        av::D3dBackend backend(rig.log);
        av::SessionShares session;
        session.bind(*apis.shares(index), 1u, backend);
        CHECK(backend.initialize(session, rig.imports, device11, device12));
        {
            av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
            if (imports(*device12, wire) && device12->translates_indirect_addresses()) {
                Rig made(wire);
                judge(made);
                CHECK(backend.invariants_hold());
                judged++;
            }
        }
        backend.shut_down();
    }
    if (judged == 0u) std::fprintf(stderr, "no GPU here runs vkd3d-proton over guest heaps: nothing judged\n");
}

void judge_regions(const Rig &rig, std::uint32_t drawn)
{
    for (std::uint32_t k = 0u; k < regions; k++) {
        const std::uint32_t found = rig.region(k);
        const std::uint32_t expected = k < drawn ? tints[k].colour : clear_colour;
        CHECK_EQ(found, expected);
        if (found != expected) std::fprintf(stderr, "region %u is 0x%08x, expected 0x%08x\n", k, found, expected);
    }
}

void constants_of(std::uint32_t k, float (&out)[4])
{
    out[0] = tints[k].r;
    out[1] = tints[k].g;
    out[2] = tints[k].b;
    out[3] = tints[k].a;
}

}

TEST(d3d12_indirect_state_device, indexed_draws_set_their_own_root_constants_without_device_generated_commands)
{
    on_each_gpu([](Rig &rig) {
        rig.make(parameter_constants, {argument_constant, 0u, 0u, 4u}, 16u + 20u);
        for (std::uint32_t k = 0u; k < regions; k++) {
            float constants[4];
            constants_of(k, constants);
            rig.command(k, constants, sizeof(constants));
        }
        rig.execute(regions, false, no_root_view);
        judge_regions(rig, regions);
    });
}

TEST(d3d12_indirect_state_device, a_count_buffer_limits_the_indexed_draws_that_set_root_constants)
{
    on_each_gpu([](Rig &rig) {
        rig.make(parameter_constants, {argument_constant, 0u, 0u, 4u}, 16u + 20u);
        for (std::uint32_t k = 0u; k <= regions; k++) {
            float constants[4];
            constants_of(k, constants);
            rig.command(k, constants, sizeof(constants));
        }
        rig.count(2u);
        rig.execute(regions + 1u, true, no_root_view);
        judge_regions(rig, 2u);
        rig.count(7u);
        rig.execute(regions, true, no_root_view);
        judge_regions(rig, regions);
    });
}

TEST(d3d12_indirect_state_device, indexed_draws_set_their_own_root_constant_buffer_view_without_device_generated_commands)
{
    on_each_gpu([](Rig &rig) {
        rig.make(parameter_cbv, {argument_constant_buffer_view, 0u, 0u, 0u}, 8u + 20u);
        for (std::uint32_t k = 0u; k < regions; k++) {
            const std::uint64_t view = upload_address + tints_at + 256u * k;
            rig.command(k, &view, sizeof(view));
        }
        rig.execute(regions, false, white_tint);
        judge_regions(rig, regions);
    });
}

TEST(d3d12_indirect_state_device, a_count_buffer_limits_the_indexed_draws_that_set_a_root_constant_buffer_view)
{
    on_each_gpu([](Rig &rig) {
        rig.make(parameter_cbv, {argument_constant_buffer_view, 0u, 0u, 0u}, 8u + 20u);
        for (std::uint32_t k = 0u; k <= regions; k++) {
            const std::uint64_t view = upload_address + tints_at + 256u * k;
            rig.command(k, &view, sizeof(view));
        }
        rig.count(1u);
        rig.execute(regions + 1u, true, white_tint);
        judge_regions(rig, 1u);
    });
}

namespace {

struct ViewsAndConstants {
    std::uint64_t vertex_address;
    std::uint32_t vertex_bytes, vertex_stride;
    std::uint64_t index_address;
    std::uint32_t index_bytes, index_format;
    float tint[4];
};

constexpr IndirectArgument views_and_constants[3] = {
    {argument_vertex_buffer_view, 0u, 0u, 0u},
    {argument_index_buffer_view, 0u, 0u, 0u},
    {argument_constant, 0u, 0u, 4u},
};

void views_command(Rig &rig, std::uint32_t k)
{
    ViewsAndConstants state = {};
    const std::uint32_t region = k % regions;
    state.vertex_address = upload_address + vertices_at + 4u * sizeof(Vertex) * region;
    state.vertex_bytes = 4u * sizeof(Vertex);
    state.vertex_stride = sizeof(Vertex);
    state.index_address = upload_address + local_indices_at + 16u * k;
    state.index_bytes = 6u * sizeof(std::uint16_t);
    state.index_format = format_r16_uint;
    constants_of(k, state.tint);
    rig.command(k, &state, sizeof(state), DrawIndexed{6u, 1u, 0u, 0, 0u});
}

}

TEST(d3d12_indirect_state_device, indexed_draws_set_their_own_vertex_and_index_buffer_views_and_root_constants)
{
    on_each_gpu([](Rig &rig) {
        rig.make(parameter_constants, views_and_constants, 3u, sizeof(ViewsAndConstants) + 20u);
        for (std::uint32_t k = 0u; k < regions; k++) views_command(rig, k);
        rig.execute(regions, false, no_root_view);
        judge_regions(rig, regions);
    });
}

TEST(d3d12_indirect_state_device, a_count_buffer_limits_the_indexed_draws_that_set_vertex_and_index_buffer_views)
{
    on_each_gpu([](Rig &rig) {
        rig.make(parameter_constants, views_and_constants, 3u, sizeof(ViewsAndConstants) + 20u);
        for (std::uint32_t k = 0u; k <= regions; k++) views_command(rig, k);
        rig.count(2u);
        rig.execute(regions + 1u, true, no_root_view);
        judge_regions(rig, 2u);
    });
}

TEST(d3d12_indirect_state_device, a_bundle_records_no_indirect_call_whose_addresses_need_translating)
{
    on_each_gpu([](Rig &rig) {
        rig.make(parameter_cbv, {argument_constant_buffer_view, 0u, 0u, 0u}, 8u + 20u);
        for (std::uint32_t k = 0u; k < regions; k++) {
            const std::uint64_t view = upload_address + tints_at + 256u * k;
            rig.command(k, &view, sizeof(view));
        }
        CHECK(!rig.bundle_records_indirect());
    });
}

namespace {

void judge_colours(const Rig &rig, const std::uint32_t (&expected)[regions])
{
    for (std::uint32_t k = 0u; k < regions; k++) {
        const std::uint32_t found = rig.region(k);
        CHECK_EQ(found, expected[k]);
        if (found != expected[k]) std::fprintf(stderr, "region %u is 0x%08x, expected 0x%08x\n", k, found, expected[k]);
    }
}

void draws_only(Rig &rig)
{
    rig.make(parameter_cbv, nullptr, 0u, sizeof(DrawIndexed));
    for (std::uint32_t k = 0u; k < regions; k++) rig.command(k, nullptr, 0u);
}

void null_and_unplaced_views(Rig &rig)
{
    rig.make(parameter_cbv, {argument_constant_buffer_view, 0u, 0u, 0u}, 8u + 20u);
    const std::uint64_t views[regions] = {upload_address + tints_at, 0u, unplaced_address};
    for (std::uint32_t k = 0u; k < regions; k++) rig.command(k, &views[k], sizeof(views[k]));
}

}

TEST(d3d12_indirect_state_device, a_draw_whose_root_constant_buffer_view_was_never_set_reads_zeros)
{
    for (const char *withheld : {without_generated_commands, without_sparse_residency})
        on_each_gpu([](Rig &rig) {
            draws_only(rig);
            rig.execute(regions, false, no_root_view);
            judge_colours(rig, {zeros_colour, zeros_colour, zeros_colour});
        }, withheld);
}

TEST(d3d12_indirect_state_device, a_draw_whose_root_constant_buffer_view_is_set_to_zero_reads_zeros)
{
    for (const char *withheld : {without_generated_commands, without_sparse_residency})
        on_each_gpu([](Rig &rig) {
            draws_only(rig);
            rig.execute(regions, false, 0u);
            judge_colours(rig, {zeros_colour, zeros_colour, zeros_colour});
            rig.execute(regions, false, white_tint);
            judge_colours(rig, {tints[regions].colour, tints[regions].colour, tints[regions].colour});
        }, withheld);
}

TEST(d3d12_indirect_state_device, root_constant_buffer_view_arguments_of_zero_or_naming_no_memory_read_zeros)
{
    for (const char *withheld : {without_generated_commands, without_sparse_residency})
        on_each_gpu([](Rig &rig) {
            null_and_unplaced_views(rig);
            rig.count(regions);
            rig.execute(regions, true, white_tint);
            judge_colours(rig, {tints[0].colour, zeros_colour, zeros_colour});
        }, withheld);
}

namespace {

using RootDescriptorVas = UINT (*)(ID3D12GraphicsCommandList *, BOOL, UINT64 *, UINT);
using NullRootDescriptorVas = HRESULT (*)(ID3D12Device *, UINT64 *, UINT64 *);

constexpr std::uint32_t root_parameters = 3u;

// What vkd3d-proton binds for each raw VA root descriptor of a native list, read without the GPU running anything.
class BoundRootDescriptors {
public:
    BoundRootDescriptors()
    {
        const std::string core = std::string(std::getenv("AV_D3D_PATH")) + "/libvkd3d-proton-d3d12core.so";
        library_ = dlopen(core.c_str(), RTLD_NOW | RTLD_NOLOAD);
        if (library_ == nullptr) return;
        bound_ = reinterpret_cast<RootDescriptorVas>(dlsym(library_, "vkd3d_proton_get_root_descriptor_vas"));
        nulls_ = reinterpret_cast<NullRootDescriptorVas>(dlsym(library_, "vkd3d_proton_get_null_root_descriptor_vas"));
    }
    ~BoundRootDescriptors()
    {
        if (library_ != nullptr) dlclose(library_);
    }

    bool present() const { return bound_ != nullptr && nulls_ != nullptr; }

    void nulls(ID3D12Device *device, std::uint64_t &read, std::uint64_t &write) const
    {
        UINT64 read_va = 0u, write_va = 0u;
        CHECK_EQ(nulls_(device, &read_va, &write_va), S_OK);
        read = read_va;
        write = write_va;
    }

    void bound(ID3D12GraphicsCommandList *list, bool compute, std::uint64_t (&vas)[root_parameters]) const
    {
        UINT64 found[root_parameters] = {};
        CHECK_EQ(bound_(list, compute ? TRUE : FALSE, found, root_parameters), root_parameters);
        for (std::uint32_t i = 0u; i < root_parameters; i++) vas[i] = found[i];
    }

private:
    void                 *library_ = nullptr;
    RootDescriptorVas     bound_ = nullptr;
    NullRootDescriptorVas nulls_ = nullptr;
};

void judge_null_root_descriptors(av::D3d12HostDevice &host, const BoundRootDescriptors &exports)
{
    ID3D12Device *const device = host.device();
    D3D12_ROOT_PARAMETER1 parameters[root_parameters] = {};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    for (D3D12_ROOT_PARAMETER1 &parameter : parameters) parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc = {};
    desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
    desc.Desc_1_1.NumParameters = root_parameters;
    desc.Desc_1_1.pParameters = parameters;
    ID3D12RootSignature *const root_signature = host.root_signature(&desc);
    CHECK(root_signature != nullptr);
    ID3D12CommandAllocator *allocator = nullptr;
    ID3D12GraphicsCommandList *list = nullptr;
    CHECK_EQ(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
                                            reinterpret_cast<void **>(&allocator)), S_OK);
    CHECK_EQ(device->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr,
                                       __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void **>(&list)), S_OK);
    if (root_signature == nullptr || list == nullptr) return;

    std::uint64_t read = 0u, write = 0u;
    exports.nulls(device, read, write);
    CHECK(read != 0u);
    CHECK(write != 0u);
    CHECK(read != write);

    constexpr std::uint64_t placed = 0x10000u;
    for (const bool compute : {false, true}) {
        std::uint64_t vas[root_parameters] = {};
        if (compute) list->SetComputeRootSignature(root_signature);
        else list->SetGraphicsRootSignature(root_signature);
        exports.bound(list, compute, vas);
        CHECK(vas[0] == read);
        CHECK(vas[1] == read);
        CHECK(vas[2] == write);

        if (compute) {
            list->SetComputeRootConstantBufferView(0u, placed);
            list->SetComputeRootShaderResourceView(1u, 0u);
            list->SetComputeRootUnorderedAccessView(2u, placed + 256u);
        } else {
            list->SetGraphicsRootConstantBufferView(0u, placed);
            list->SetGraphicsRootShaderResourceView(1u, 0u);
            list->SetGraphicsRootUnorderedAccessView(2u, placed + 256u);
        }
        exports.bound(list, compute, vas);
        CHECK(vas[0] == placed);
        CHECK(vas[1] == read);
        CHECK(vas[2] == placed + 256u);

        if (compute) {
            list->SetComputeRootConstantBufferView(0u, 0u);
            list->SetComputeRootUnorderedAccessView(2u, 0u);
        } else {
            list->SetGraphicsRootConstantBufferView(0u, 0u);
            list->SetGraphicsRootUnorderedAccessView(2u, 0u);
        }
        exports.bound(list, compute, vas);
        CHECK(vas[0] == read);
        CHECK(vas[2] == write);
    }
    list->Close();
    list->Release();
    allocator->Release();
    root_signature->Release();
}

}

TEST(d3d12_indirect_state_device, a_null_or_never_set_raw_root_descriptor_binds_the_device_s_null_range_never_address_zero)
{
    for (const char *withheld : {without_generated_commands, without_sparse_residency}) {
        Withheld held(withheld);
        av::ExecutorLogRig rig;
        av::LoaderHostApis apis(rig.log);
        apis.open();
        const BoundRootDescriptors exports;
        CHECK(exports.present());
        std::uint32_t judged = 0u;
        for (std::uint32_t index = 0u; exports.present() && index < apis.gpu_count(); index++) {
            av::D3d12HostDevice *const device12 = apis.d3d12_device(index);
            if (device12 == nullptr || device12->device() == nullptr || !is_wanted(apis, index)) continue;
            judge_null_root_descriptors(*device12, exports);
            judged++;
        }
        if (judged == 0u) std::fprintf(stderr, "no GPU here runs vkd3d-proton: nothing judged\n");
    }
}
