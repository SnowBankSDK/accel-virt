#include "fixtures/d3d12/fill_cs.hpp"
#include "fixtures/d3d12/triangle_ps.hpp"
#include "fixtures/d3d12/triangle_vs.hpp"
#include "executor/d3d/d3d_backend.hpp"
#include "executor/host_memory_source.hpp"
#include "executor/owned_fd.hpp"
#include "executor/sharing/host_shares.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/d3d12_capabilities.hpp"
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
#include <vector>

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
constexpr std::uint64_t bases_at = 3072u;
constexpr std::uint64_t arguments_at = 4096u;
constexpr std::uint64_t counts_at = 8192u;
constexpr std::uint64_t predicate_at = 8448u;

constexpr std::uint32_t argument_draw_indexed = 1u;
constexpr std::uint32_t argument_dispatch = 2u;
constexpr std::uint32_t argument_vertex_buffer_view = 3u;
constexpr std::uint32_t argument_index_buffer_view = 4u;
constexpr std::uint64_t local_indices_at = 1536u;
constexpr std::uint32_t argument_constant = 5u;
constexpr std::uint32_t argument_constant_buffer_view = 6u;
constexpr std::uint32_t argument_unordered_access_view = 8u;
constexpr std::uint32_t parameter_constants = 1u;
constexpr std::uint32_t parameter_cbv = 2u;
constexpr std::uint32_t parameter_uav = 4u;
constexpr std::uint32_t predication_op_equal_zero = 0u;
constexpr std::uint32_t predication_op_not_equal_zero = 1u;
constexpr std::uint32_t visibility_all = 0u;
constexpr std::uint32_t visibility_pixel = 5u;

enum : std::uint32_t {
    queue = 1u, allocator, list, target, rtv_heap, readback_heap, readback, upload_heap, upload, root, pipeline,
    signature, bundle_allocator, bundle, written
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

struct Groups {
    std::uint32_t x, y, z;
};

// The root constant buffer view, root unordered access view and group counts of one indirect dispatch; the arguments
// are packed, the padding only makes the stride a multiple of eight.
struct ViewDispatch {
    std::uint64_t view, output;
    Groups groups;
    std::uint32_t padding;
};

// The base as a root constant and the group counts of one indirect dispatch.
struct ConstantDispatch {
    std::uint32_t base;
    Groups groups;
};

constexpr std::uint64_t written_address = 0x300000000ull;
constexpr std::uint32_t written_bytes = 256u * regions;
constexpr std::uint32_t flag_unordered_access = 0x4u;
constexpr std::uint32_t state_unordered_access = 0x8u;
constexpr std::uint32_t view_unordered_access = 2u;
constexpr Groups one_group = {1u, 1u, 1u};

// fill_cs writes base + 3 * thread for each of its 64 threads.
constexpr std::uint32_t fill_threads = 64u;
// The most groups D3D12 defines in each dimension of a dispatch (D3D11.3 18.6.5).
constexpr std::uint32_t most_groups = 65535u;

std::uint32_t base_of(std::uint32_t k) { return 1000u * (k + 1u); }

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

constexpr std::uint32_t execute_indirect_tier_1_1 = 11u;

// The two ways vkd3d-proton runs ExecuteIndirect: device generated commands where the host device has them, and its
// own emulation where they are withheld. Each row runs on both, so neither can break unseen on a host that takes the
// other.
enum class IndirectPath { generated, emulated };

// Where a null root descriptor points: a sparse range never bound, or dense zeros on a device without sparse
// residency.
enum class NullRange { sparse, dense };

// How vkd3d-proton skips predicated work: conditional rendering where the host device has it, its own compute pass
// where it is withheld.
enum class Predication { conditional_rendering, compute };

// What a predicate set on the list makes of the work after it.
enum class Predicate { unset, passes, fails };

const char *name_of(IndirectPath path)
{
    return path == IndirectPath::generated ? "device generated commands" : "emulated without device generated commands";
}

class Withheld {
public:
    Withheld(IndirectPath path, NullRange null_range, Predication predication = Predication::conditional_rendering)
    {
        if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
        char features[96] = {};
        std::snprintf(features, sizeof(features), "%s,%s,%s",
                      path == IndirectPath::emulated ? "deviceGeneratedCommands" : "",
                      null_range == NullRange::dense ? "sparseResidencyBuffer" : "",
                      predication == Predication::compute ? "conditionalRendering" : "");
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
    Rig(av::D3dLoopback &wire, IndirectPath path) : wire_(wire), path_(path) {}

    IndirectPath path() const { return path_; }

    void make(std::uint32_t parameter_type, const IndirectArgument &state_argument, std::uint32_t command_bytes)
    {
        const IndirectArgument arguments[1] = {state_argument};
        make(parameter_type, arguments, 1u, command_bytes);
    }

    void make(std::uint32_t parameter_type, const IndirectArgument *state_arguments, std::uint32_t state_count,
              std::uint32_t command_bytes)
    {
        open();
        make_geometry();

        const RootParameter tint = {parameter_type, visibility_pixel, 0u, 0u, parameter_type == parameter_constants ? 4u : 0u,
                                    0u, 0u, 0u};
        CHECK(av_d3d12_CreateRootSignature12(wire_, root, 0x1u, 1u, &tint, 0u, nullptr, 0u, nullptr));
        make_pipeline();

        IndirectArgument taken[4] = {};
        for (std::uint32_t i = 0u; i < state_count; i++) taken[i] = state_arguments[i];
        taken[state_count] = {argument_draw_indexed, 0u, 0u, 0u};
        command_bytes_ = command_bytes;
        // A signature that sets no root argument takes no root signature.
        CHECK(av_d3d12_CreateCommandSignature12(wire_, signature, state_count == 0u ? 0u : root, command_bytes,
                                                 state_count + 1u, taken));
        CHECK_EQ(wire_.refused(), 0u);
    }

    // fill_cs dispatches. With root views each sets the root constant buffer view holding the base it writes and the
    // root unordered access view it writes through; without, each sets the base as a root constant and all write
    // through the view the list sets.
    void make_dispatches(bool root_views)
    {
        make_fill(root_views);
        const IndirectArgument by_views[3] = {{argument_constant_buffer_view, 0u, 0u, 0u},
                                              {argument_unordered_access_view, 1u, 0u, 0u},
                                              {argument_dispatch, 0u, 0u, 0u}};
        const IndirectArgument by_constant[2] = {{argument_constant, 0u, 0u, 1u}, {argument_dispatch, 0u, 0u, 0u}};
        root_views_ = root_views;
        command_bytes_ = root_views ? sizeof(ViewDispatch) : sizeof(ConstantDispatch);
        CHECK(av_d3d12_CreateCommandSignature12(wire_, signature, root, command_bytes_, root_views ? 3u : 2u,
                                                 root_views ? by_views : by_constant));
        for (std::uint32_t k = 0u; k < regions; k++) {
            const std::uint32_t base = base_of(k);
            std::memcpy(wire_.memory(upload_memory_, bases_at + 256u * k), &base, sizeof(base));
        }
        CHECK_EQ(wire_.refused(), 0u);
    }

    // fill_cs dispatches that set no state: the list sets the base as a root constant and the view all write through.
    void make_dispatches_without_state()
    {
        make_fill(false);
        const IndirectArgument groups_only[1] = {{argument_dispatch, 0u, 0u, 0u}};
        command_bytes_ = sizeof(Groups);
        CHECK(av_d3d12_CreateCommandSignature12(wire_, signature, 0u, command_bytes_, 1u, groups_only));
        CHECK_EQ(wire_.refused(), 0u);
    }

    // The group counts of the dispatch without state at index.
    void groups_command(std::uint32_t index, Groups groups)
    {
        std::memcpy(wire_.memory(upload_memory_, arguments_at + std::uint64_t{command_bytes_} * index), &groups,
                    sizeof(groups));
    }

    // Each group of a dispatch without state writes the next 64 words from base, so a dispatch of x groups writes
    // regions 0 to x - 1.
    void dispatch_without_state(std::uint32_t base, std::uint32_t max_commands, bool counted)
    {
        CHECK(av_d3d12_ResetCommandAllocator12(wire_, allocator));
        CHECK(av_d3d12_ResetCommandList12(wire_, list, allocator, 0u));
        CHECK(av_d3d12_SetRootSignature12(wire_, list, 1u, root));
        CHECK(av_d3d12_SetPipelineState12(wire_, list, pipeline));
        CHECK(av_d3d12_SetRootConstants12(wire_, list, 1u, 0u, 0u, 1u, &base));
        CHECK(av_d3d12_SetRootView12(wire_, list, 1u, 1u, view_unordered_access, written_address));
        execute_indirect(max_commands, counted);
        read_written();
    }

    // The predicate the list sets around each ExecuteIndirect after this.
    void predicate(Predicate predicate) { predicate_ = predicate; }

    // Dispatch index writes base_of(k) into region k, or region 0 when the list sets the view.
    void dispatch_command(std::uint32_t index, std::uint32_t k, Groups groups)
    {
        std::uint8_t *const at = static_cast<std::uint8_t *>(wire_.memory(upload_memory_, arguments_at)) +
                                 std::uint64_t{command_bytes_} * index;
        if (root_views_) {
            const ViewDispatch command = {upload_address + bases_at + 256u * k, written_address + 256u * k, groups, 0u};
            std::memcpy(at, &command, sizeof(command));
        } else {
            const ConstantDispatch command = {base_of(k), groups};
            std::memcpy(at, &command, sizeof(command));
        }
    }

    void dispatch(std::uint32_t max_commands, bool counted)
    {
        CHECK(av_d3d12_ResetCommandAllocator12(wire_, allocator));
        CHECK(av_d3d12_ResetCommandList12(wire_, list, allocator, 0u));
        CHECK(av_d3d12_SetRootSignature12(wire_, list, 1u, root));
        CHECK(av_d3d12_SetPipelineState12(wire_, list, pipeline));
        if (!root_views_) CHECK(av_d3d12_SetRootView12(wire_, list, 1u, 1u, view_unordered_access, written_address));
        execute_indirect(max_commands, counted);
        read_written();
    }

    // What fill_cs wrote at the first and last thread of region k.
    void judge_written(std::uint32_t k, std::uint32_t base) const
    {
        for (const std::uint32_t at : {0u, fill_threads - 1u}) {
            std::uint32_t value = 0u;
            std::memcpy(&value, wire_.memory(readback_memory_, 256u * k + 4u * at), sizeof(value));
            CHECK_EQ(value, base + 3u * at);
            if (value != base + 3u * at)
                std::fprintf(stderr, "region %u holds 0x%08x at %u, expected 0x%08x\n", k, value, at, base + 3u * at);
        }
    }

    // Region k holds nothing a group of fill_cs writing first at the region's first word writes there.
    void judge_unwritten(std::uint32_t k, std::uint32_t first) const
    {
        for (const std::uint32_t at : {0u, fill_threads - 1u}) {
            std::uint32_t value = 0u;
            std::memcpy(&value, wire_.memory(readback_memory_, 256u * k + 4u * at), sizeof(value));
            const std::uint32_t dispatched = first + 3u * at;
            CHECK(value != dispatched);
            if (value == dispatched) std::fprintf(stderr, "region %u holds 0x%08x at %u, written by a group\n", k, value, at);
        }
    }

private:
    // ExecuteIndirect of signature, inside the predicate this rig sets: a predicate of 0 that passes when not equal to
    // zero runs nothing, one that passes when equal runs everything.
    void execute_indirect(std::uint32_t max_commands, bool counted)
    {
        if (predicate_ != Predicate::unset)
            CHECK(av_d3d12_SetPredication12(wire_, list, upload, predicate_at,
                                            predicate_ == Predicate::passes ? predication_op_not_equal_zero
                                                                            : predication_op_equal_zero));
        CHECK(av_d3d12_ExecuteIndirect12(wire_, list, signature, max_commands, upload, arguments_at, counted ? upload : 0u,
                                          counted ? counts_at : 0u));
        if (predicate_ != Predicate::unset) CHECK(av_d3d12_SetPredication12(wire_, list, 0u, 0u, 0u));
    }

    void make_fill(bool root_views)
    {
        open();
        ResourceDesc output = buffer_of(written_bytes);
        output.flags = flag_unordered_access;
        CHECK(av_d3d12_CreateCommittedResource12(wire_, written, HeapProperties{1u, 0u, 0u, 0u}, 0u, output,
                                                  state_unordered_access, ClearValue{}, written_address));
        const RootParameter parameters[2] = {
            {root_views ? parameter_cbv : parameter_constants, visibility_all, 0u, 0u, root_views ? 0u : 1u, 0u, 0u, 0u},
            {parameter_uav, visibility_all, 0u, 0u, 0u, 0u, 0u, 0u}};
        CHECK(av_d3d12_CreateRootSignature12(wire_, root, 0u, 2u, parameters, 0u, nullptr, 0u, nullptr));
        CHECK(av_d3d12_CreateComputePipeline12(wire_, pipeline, root, fill_cs::program, fill_cs::program_bytes, nullptr,
                                                0u));
    }

    void read_written()
    {
        const Barrier to_copy = {0u, 0u, written, 0xffffffffu, state_unordered_access, state_copy_source, 0u, 0u};
        CHECK(av_d3d12_ResourceBarrier12(wire_, list, 1u, &to_copy));
        CHECK(av_d3d12_CopyBufferRegion12(wire_, list, readback, 0u, written, 0u, written_bytes));
        const Barrier back = {0u, 0u, written, 0xffffffffu, state_copy_source, state_unordered_access, 0u, 0u};
        CHECK(av_d3d12_ResourceBarrier12(wire_, list, 1u, &back));
        std::memset(wire_.memory(readback_memory_, 0u), 0xcd, written_bytes);
        submit();
    }

    void open()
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
        const std::uint64_t predicate = 0u;
        std::memcpy(wire_.memory(upload_memory_, predicate_at), &predicate, sizeof(predicate));
    }

    void make_geometry()
    {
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
    }

    void make_pipeline()
    {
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
    }

    void submit()
    {
        CHECK(av_d3d12_CloseCommandList12(wire_, list));
        const std::uint32_t lists[1] = {list};
        CHECK(av_d3d12_ExecuteCommandLists12(wire_, queue, 1u, lists));
        std::uint32_t removed = 1u;
        CHECK(av_d3d12_Finish12(wire_, &removed));
        CHECK_EQ(removed, 0u);
        CHECK_EQ(wire_.refused(), 0u);
    }

public:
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
        execute_indirect(max_commands, counted);
        if (after_view_ != no_root_view) {
            CHECK(av_d3d12_SetRootView12(wire_, list, 0u, 0u, 0u, after_view_));
            CHECK(av_d3d12_DrawIndexedInstanced12(wire_, list, 6u, 1u, 6u * (regions - 1u), 0, 0u));
        }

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
        submit();
    }

    // After the indirect call, a direct draw of the last region with the root constant buffer view set to view.
    void draw_after(std::uint64_t view) { after_view_ = view; }

    std::uint32_t region(std::uint32_t k) const
    {
        std::uint32_t value = 0u;
        const std::uint32_t x = (2u * k + 1u) * size / (2u * regions);
        std::memcpy(&value, wire_.memory(readback_memory_, (size / 2u) * row_pitch + x * 4u), sizeof(value));
        return value;
    }

private:
    av::D3dLoopback &wire_;
    IndirectPath     path_;
    std::uint64_t    readback_memory_ = 0u;
    std::uint64_t    upload_memory_ = 0u;
    std::uint32_t    command_bytes_ = 0u;
    std::uint64_t    after_view_ = no_root_view;
    bool             root_views_ = false;
    Predicate        predicate_ = Predicate::unset;
};

template <typename Judge>
void on_each_gpu(IndirectPath path, NullRange null_range, Predication predication, Judge judge)
{
    Withheld withheld(path, null_range, predication);
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    apis.open();
    std::uint32_t judged = 0u;
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++) {
        av::D3d11HostDevice *const device11 = apis.d3d11_device(index);
        av::D3d12HostDevice *const device12 = apis.d3d12_device(index);
        av::HostMemorySource *const source = apis.memory_source(index);
        if (device11 == nullptr || device12 == nullptr || source == nullptr || !is_wanted(apis, index)) continue;
        const bool generates = device12->capabilities().caps().execute_indirect_tier >= execute_indirect_tier_1_1;
        if (path == IndirectPath::emulated) CHECK(!generates);
        if (generates != (path == IndirectPath::generated)) continue;
        source->honour_guest_pat();
        av::D3dBackend backend(rig.log);
        av::SessionShares session;
        session.bind(*apis.shares(index), 1u, backend);
        CHECK(backend.initialize(session, rig.imports, device11, device12));
        {
            av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
            if (imports(*device12, wire) && device12->translates_indirect_addresses()) {
                Rig made(wire, path);
                judge(made);
                CHECK(backend.invariants_hold());
                judged++;
            }
        }
        backend.shut_down();
    }
    if (judged == 0u)
        std::fprintf(stderr, "no GPU here runs vkd3d-proton over guest heaps with %s: nothing judged on that path\n",
                     name_of(path));
}

template <typename Judge>
void on_each_gpu(IndirectPath path, NullRange null_range, Judge judge)
{
    on_each_gpu(path, null_range, Predication::conditional_rendering, judge);
}

template <typename Judge>
void on_each_gpu_and_predication(Judge judge)
{
    for (const Predication predication : {Predication::conditional_rendering, Predication::compute}) {
        on_each_gpu(IndirectPath::generated, NullRange::sparse, predication, judge);
        on_each_gpu(IndirectPath::emulated, NullRange::sparse, predication, judge);
    }
}

template <typename Judge>
void on_each_gpu(Judge judge)
{
    on_each_gpu(IndirectPath::generated, NullRange::sparse, judge);
    on_each_gpu(IndirectPath::emulated, NullRange::sparse, judge);
}

template <typename Judge>
void on_each_gpu_and_null_range(Judge judge)
{
    for (const NullRange null_range : {NullRange::sparse, NullRange::dense}) {
        on_each_gpu(IndirectPath::generated, null_range, judge);
        on_each_gpu(IndirectPath::emulated, null_range, judge);
    }
}

void judge_regions(const Rig &rig, std::uint32_t drawn)
{
    for (std::uint32_t k = 0u; k < regions; k++) {
        const std::uint32_t found = rig.region(k);
        const std::uint32_t expected = k < drawn ? tints[k].colour : clear_colour;
        CHECK_EQ(found, expected);
        if (found != expected)
            std::fprintf(stderr, "%s: region %u is 0x%08x, expected 0x%08x\n", name_of(rig.path()), k, found, expected);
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

TEST(d3d12_indirect_state_device, indexed_draws_set_their_own_root_constants)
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

// Commands further apart than their arguments: device generated commands read each at the application's stride
// whether the list batches the call or not.
TEST(d3d12_indirect_state_device, indexed_draws_with_a_padded_stride_set_their_own_root_constants)
{
    on_each_gpu([](Rig &rig) {
        rig.make(parameter_constants, {argument_constant, 0u, 0u, 4u}, 16u + 20u + 12u);
        for (std::uint32_t k = 0u; k < regions; k++) {
            float constants[4];
            constants_of(k, constants);
            rig.command(k, constants, sizeof(constants));
        }
        rig.execute(regions, false, no_root_view);
        judge_regions(rig, regions);
    });
}

TEST(d3d12_indirect_state_device, indexed_draws_set_their_own_root_constant_buffer_view)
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
    on_each_gpu_and_null_range([](Rig &rig) {
        draws_only(rig);
        rig.execute(regions, false, no_root_view);
        judge_colours(rig, {zeros_colour, zeros_colour, zeros_colour});
    });
}

TEST(d3d12_indirect_state_device, a_draw_whose_root_constant_buffer_view_is_set_to_zero_reads_zeros)
{
    on_each_gpu_and_null_range([](Rig &rig) {
        draws_only(rig);
        rig.execute(regions, false, 0u);
        judge_colours(rig, {zeros_colour, zeros_colour, zeros_colour});
        rig.execute(regions, false, white_tint);
        judge_colours(rig, {tints[regions].colour, tints[regions].colour, tints[regions].colour});
    });
}

TEST(d3d12_indirect_state_device, root_constant_buffer_view_arguments_of_zero_or_naming_no_memory_read_zeros)
{
    on_each_gpu_and_null_range([](Rig &rig) {
        null_and_unplaced_views(rig);
        rig.count(regions);
        rig.execute(regions, true, white_tint);
        judge_colours(rig, {tints[0].colour, zeros_colour, zeros_colour});
    });
}

TEST(d3d12_indirect_state_device, a_draw_after_indexed_draws_that_set_their_own_root_constant_buffer_view_reads_the_view_the_list_set)
{
    on_each_gpu([](Rig &rig) {
        rig.make(parameter_cbv, {argument_constant_buffer_view, 0u, 0u, 0u}, 8u + 20u);
        for (std::uint32_t k = 0u; k + 1u < regions; k++) {
            const std::uint64_t view = upload_address + tints_at + 256u * k;
            rig.command(k, &view, sizeof(view));
        }
        rig.draw_after(white_tint);
        rig.execute(regions - 1u, false, white_tint);
        judge_colours(rig, {tints[0].colour, tints[1].colour, tints[regions].colour});
    });
}


TEST(d3d12_indirect_state_device, dispatches_set_their_own_root_constant_buffer_and_unordered_access_views)
{
    on_each_gpu([](Rig &rig) {
        rig.make_dispatches(true);
        for (std::uint32_t k = 0u; k < regions; k++) rig.dispatch_command(k, k, one_group);
        rig.dispatch(regions, false);
        for (std::uint32_t k = 0u; k < regions; k++) rig.judge_written(k, base_of(k));
    });
}

TEST(d3d12_indirect_state_device, a_count_buffer_limits_the_dispatches_that_set_their_own_root_views)
{
    on_each_gpu([](Rig &rig) {
        rig.make_dispatches(true);
        for (std::uint32_t k = 0u; k < regions; k++) rig.dispatch_command(k, k, one_group);
        rig.count(2u);
        rig.dispatch(regions, true);
        rig.judge_written(0u, base_of(0u));
        rig.judge_written(1u, base_of(1u));
        rig.judge_unwritten(2u, base_of(2u));
    });
}

TEST(d3d12_indirect_state_device, a_dispatch_of_more_than_65535_groups_in_any_dimension_dispatches_nothing)
{
    on_each_gpu([](Rig &rig) {
        rig.make_dispatches(false);
        rig.dispatch_command(0u, 0u, one_group);
        rig.dispatch_command(1u, 1u, Groups{1u, most_groups + 1u, 1u});
        rig.dispatch_command(2u, 2u, Groups{1u, 1u, most_groups + 1u});
        rig.dispatch(regions, false);
        rig.judge_written(0u, base_of(0u));
    });
}

// Without conditional rendering the emulation of device generated commands ran nothing under any predicate.
TEST(d3d12_indirect_state_device, a_predicate_skips_or_runs_every_draw_that_sets_its_own_root_constants)
{
    on_each_gpu_and_predication([](Rig &rig) {
        rig.make(parameter_constants, {argument_constant, 0u, 0u, 4u}, 16u + 20u);
        for (std::uint32_t k = 0u; k < regions; k++) {
            float constants[4];
            constants_of(k, constants);
            rig.command(k, constants, sizeof(constants));
        }
        rig.predicate(Predicate::fails);
        rig.execute(regions, false, no_root_view);
        judge_regions(rig, 0u);
        rig.predicate(Predicate::passes);
        rig.execute(regions, false, no_root_view);
        judge_regions(rig, regions);
    });
}

TEST(d3d12_indirect_state_device, a_predicate_skips_or_runs_every_dispatch_that_sets_its_own_root_views)
{
    on_each_gpu_and_predication([](Rig &rig) {
        rig.make_dispatches(true);
        for (std::uint32_t k = 0u; k < regions; k++) rig.dispatch_command(k, k, one_group);
        rig.predicate(Predicate::fails);
        rig.dispatch(regions, false);
        for (std::uint32_t k = 0u; k < regions; k++) rig.judge_unwritten(k, base_of(k));
        rig.predicate(Predicate::passes);
        rig.dispatch(regions, false);
        for (std::uint32_t k = 0u; k < regions; k++) rig.judge_written(k, base_of(k));
    });
}

// A signature of group counts alone sets no state, so vkd3d-proton dispatches it without device generated commands
// or its emulation: every way it takes bounds the counts the same way.
TEST(d3d12_indirect_state_device, a_dispatch_without_state_of_more_than_65535_groups_in_any_dimension_dispatches_nothing)
{
    on_each_gpu([](Rig &rig) {
        rig.make_dispatches_without_state();
        rig.groups_command(0u, one_group);
        rig.groups_command(1u, Groups{2u, 1u, 1u});
        rig.groups_command(2u, Groups{regions, most_groups + 1u, 1u});
        rig.groups_command(3u, Groups{regions, 1u, most_groups + 1u});
        rig.count(4u);
        for (const bool counted : {false, true}) {
            const std::uint32_t base = base_of(counted ? 1u : 0u);
            rig.dispatch_without_state(base, 4u, counted);
            rig.judge_written(0u, base);
            rig.judge_written(1u, base + 3u * fill_threads);
            rig.judge_unwritten(2u, base + 6u * fill_threads);
        }
    });
}

TEST(d3d12_indirect_state_device, a_count_buffer_limits_the_dispatches_without_state)
{
    on_each_gpu([](Rig &rig) {
        rig.make_dispatches_without_state();
        rig.groups_command(0u, one_group);
        rig.groups_command(1u, Groups{2u, 1u, 1u});
        rig.groups_command(2u, Groups{regions, 1u, 1u});
        rig.count(2u);
        rig.dispatch_without_state(base_of(0u), regions, true);
        rig.judge_written(0u, base_of(0u));
        rig.judge_written(1u, base_of(0u) + 3u * fill_threads);
        rig.judge_unwritten(2u, base_of(0u) + 6u * fill_threads);
    });
}

// Without conditional rendering vkd3d-proton evaluated the predicate into a copy of the first command alone and read
// the others past it.
TEST(d3d12_indirect_state_device, a_predicate_skips_or_runs_every_dispatch_without_state)
{
    on_each_gpu_and_predication([](Rig &rig) {
        rig.make_dispatches_without_state();
        rig.groups_command(0u, one_group);
        rig.groups_command(1u, Groups{2u, 1u, 1u});
        rig.groups_command(2u, Groups{regions, most_groups + 1u, 1u});
        rig.predicate(Predicate::fails);
        rig.dispatch_without_state(base_of(0u), regions, false);
        for (std::uint32_t k = 0u; k < regions; k++) rig.judge_unwritten(k, base_of(0u) + 3u * fill_threads * k);
        rig.predicate(Predicate::passes);
        rig.dispatch_without_state(base_of(0u), regions, false);
        rig.judge_written(0u, base_of(0u));
        rig.judge_written(1u, base_of(0u) + 3u * fill_threads);
        rig.judge_unwritten(2u, base_of(0u) + 6u * fill_threads);
    });
}

namespace {

using RootDescriptorVas = UINT (*)(ID3D12GraphicsCommandList *, BOOL, UINT64 *, UINT);
using NullRootDescriptorVas = HRESULT (*)(ID3D12Device *, UINT64 *, UINT64 *);

constexpr std::uint32_t root_parameters = 3u;

// The vkd3d-proton core the loader already mapped, whose test exports read its state.
class Vkd3dCore {
public:
    Vkd3dCore()
    {
        const std::string core = std::string(std::getenv("AV_D3D_PATH")) + "/libvkd3d-proton-d3d12core.so";
        library_ = dlopen(core.c_str(), RTLD_NOW | RTLD_NOLOAD);
    }
    ~Vkd3dCore()
    {
        if (library_ != nullptr) dlclose(library_);
    }
    Vkd3dCore(const Vkd3dCore &) = delete;
    Vkd3dCore &operator=(const Vkd3dCore &) = delete;

    void *symbol(const char *name) const { return library_ != nullptr ? dlsym(library_, name) : nullptr; }

private:
    void *library_ = nullptr;
};

// What vkd3d-proton binds for each raw VA root descriptor of a native list, read without the GPU running anything.
class BoundRootDescriptors {
public:
    BoundRootDescriptors()
        : bound_(reinterpret_cast<RootDescriptorVas>(core_.symbol("vkd3d_proton_get_root_descriptor_vas"))),
          nulls_(reinterpret_cast<NullRootDescriptorVas>(core_.symbol("vkd3d_proton_get_null_root_descriptor_vas")))
    {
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
    Vkd3dCore             core_;
    RootDescriptorVas     bound_;
    NullRootDescriptorVas nulls_;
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
    for (const IndirectPath path : {IndirectPath::generated, IndirectPath::emulated})
    for (const NullRange null_range : {NullRange::sparse, NullRange::dense}) {
        Withheld held(path, null_range);
        av::ExecutorLogRig rig;
        av::LoaderHostApis apis(rig.log);
        apis.open();
        const BoundRootDescriptors exports;
        std::uint32_t judged = 0u;
        for (std::uint32_t index = 0u; index < apis.gpu_count(); index++) {
            av::D3d12HostDevice *const device12 = apis.d3d12_device(index);
            if (device12 == nullptr || device12->device() == nullptr || !is_wanted(apis, index)) continue;
            CHECK(exports.present());
            if (exports.present()) judge_null_root_descriptors(*device12, exports);
            judged++;
        }
        if (judged == 0u) std::fprintf(stderr, "no GPU here runs vkd3d-proton: nothing judged\n");
    }
}

namespace {

using IndirectRootCbvMasks = UINT (*)(ID3D12PipelineState *, UINT64 *, UINT);
using UsesDescriptorHeap = BOOL (*)(ID3D12Device *);

constexpr UINT most_masks = 4u;

// The pipelines vkd3d-proton built for a PSO to read root constant buffer views through the copies of their
// addresses that device generated commands keep, by the root CBVs each reads that way, read without the GPU running
// anything.
class IndirectRootCbvPipelines {
public:
    IndirectRootCbvPipelines()
        : masks_(reinterpret_cast<IndirectRootCbvMasks>(core_.symbol("vkd3d_proton_get_indirect_root_cbv_masks"))),
          heap_(reinterpret_cast<UsesDescriptorHeap>(core_.symbol("vkd3d_proton_uses_descriptor_heap")))
    {
    }

    bool present() const { return masks_ != nullptr && heap_ != nullptr; }

    bool heap(ID3D12Device *device) const { return heap_(device) != FALSE; }

    // The masks in the order the pipelines were built; none but expected may exist.
    void judge(ID3D12PipelineState *state, const std::uint64_t *expected, UINT count) const
    {
        UINT64 found[most_masks] = {};
        CHECK_EQ(masks_(state, found, most_masks), count);
        for (UINT i = 0u; i < count && i < most_masks; i++) CHECK_EQ(found[i], expected[i]);
    }

private:
    Vkd3dCore            core_;
    IndirectRootCbvMasks masks_;
    UsesDescriptorHeap   heap_;
};

ID3D12RootSignature *root_of(av::D3d12HostDevice &host, D3D12_ROOT_PARAMETER_TYPE second, D3D12_SHADER_VISIBILITY visibility)
{
    D3D12_ROOT_PARAMETER1 parameters[2] = {};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[1].ParameterType = second;
    parameters[1].Descriptor.ShaderRegister = second == D3D12_ROOT_PARAMETER_TYPE_CBV ? 1u : 0u;
    for (D3D12_ROOT_PARAMETER1 &parameter : parameters) parameter.ShaderVisibility = visibility;
    D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc = {};
    desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
    desc.Desc_1_1.NumParameters = 2u;
    desc.Desc_1_1.pParameters = parameters;
    desc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    return host.root_signature(&desc);
}

ID3D12PipelineState *graphics_pipeline_of(ID3D12Device *device, ID3D12RootSignature *root,
                                          D3D12_SHADER_BYTECODE vs = {triangle_vs::container, triangle_vs::container_bytes},
                                          D3D12_SHADER_BYTECODE ps = {triangle_ps::container, triangle_ps::container_bytes})
{
    const D3D12_INPUT_ELEMENT_DESC elements[2] = {
        {"POSITION", 0u, DXGI_FORMAT_R32G32_FLOAT, 0u, 0u, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u},
        {"COLOR", 0u, DXGI_FORMAT_R32G32B32A32_FLOAT, 0u, 8u, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0u}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
    desc.pRootSignature = root;
    desc.VS = vs;
    desc.PS = ps;
    desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    desc.SampleMask = ~0u;
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    desc.RasterizerState.DepthClipEnable = TRUE;
    desc.InputLayout = {elements, 2u};
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.NumRenderTargets = 1u;
    desc.RTVFormats[0] = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1u;
    ID3D12PipelineState *state = nullptr;
    CHECK_EQ(device->CreateGraphicsPipelineState(&desc, __uuidof(ID3D12PipelineState), reinterpret_cast<void **>(&state)),
             S_OK);
    return state;
}

ID3D12PipelineState *compute_pipeline_of(ID3D12Device *device, ID3D12RootSignature *root)
{
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {};
    desc.pRootSignature = root;
    desc.CS = {fill_cs::container, fill_cs::container_bytes};
    ID3D12PipelineState *state = nullptr;
    CHECK_EQ(device->CreateComputePipelineState(&desc, __uuidof(ID3D12PipelineState), reinterpret_cast<void **>(&state)),
             S_OK);
    return state;
}

// A signature of the root arguments in parameters, by root parameter index, then action.
ID3D12CommandSignature *signature_of(ID3D12Device *device, ID3D12RootSignature *root, D3D12_INDIRECT_ARGUMENT_TYPE kind,
                                     const UINT *parameters, UINT count, D3D12_INDIRECT_ARGUMENT_TYPE action)
{
    D3D12_INDIRECT_ARGUMENT_DESC arguments[3] = {};
    for (UINT i = 0u; i < count; i++) {
        arguments[i].Type = kind;
        arguments[i].ConstantBufferView.RootParameterIndex = parameters[i];
    }
    arguments[count].Type = action;
    D3D12_COMMAND_SIGNATURE_DESC desc = {};
    desc.ByteStride = 8u * count + 20u;
    desc.NumArgumentDescs = count + 1u;
    desc.pArgumentDescs = arguments;
    ID3D12CommandSignature *signature = nullptr;
    CHECK_EQ(device->CreateCommandSignature(&desc, count == 0u ? nullptr : root, __uuidof(ID3D12CommandSignature),
                                            reinterpret_cast<void **>(&signature)), S_OK);
    return signature;
}

// A signature of one indexed draw whose commands are stride bytes apart.
HRESULT draws_signature_of(ID3D12Device *device, UINT stride)
{
    D3D12_INDIRECT_ARGUMENT_DESC argument = {};
    argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
    D3D12_COMMAND_SIGNATURE_DESC desc = {};
    desc.ByteStride = stride;
    desc.NumArgumentDescs = 1u;
    desc.pArgumentDescs = &argument;
    ID3D12CommandSignature *signature = nullptr;
    const HRESULT hr = device->CreateCommandSignature(&desc, nullptr, __uuidof(ID3D12CommandSignature),
                                                      reinterpret_cast<void **>(&signature));
    if (signature != nullptr) signature->Release();
    return hr;
}

ID3D12Resource *arguments_of(ID3D12Device *device)
{
    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = heap_bytes;
    desc.Height = 1u;
    desc.DepthOrArraySize = 1u;
    desc.MipLevels = 1u;
    desc.SampleDesc.Count = 1u;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *resource = nullptr;
    CHECK_EQ(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                             __uuidof(ID3D12Resource), reinterpret_cast<void **>(&resource)), S_OK);
    return resource;
}

// Records draws, dispatches and indirect calls without submitting them: a pipeline reading root constant buffer
// views indirectly is built at recording, for exactly the root CBVs an indirect call's signature sets.
void judge_indirect_root_cbv_pipelines(av::D3d12HostDevice &host, const IndirectRootCbvPipelines &exports)
{
    ID3D12Device *const device = host.device();
    ID3D12RootSignature *const graphics_root = root_of(host, D3D12_ROOT_PARAMETER_TYPE_CBV, D3D12_SHADER_VISIBILITY_PIXEL);
    ID3D12RootSignature *const compute_root = root_of(host, D3D12_ROOT_PARAMETER_TYPE_UAV, D3D12_SHADER_VISIBILITY_ALL);
    CHECK(graphics_root != nullptr);
    CHECK(compute_root != nullptr);
    if (graphics_root == nullptr || compute_root == nullptr) return;
    ID3D12PipelineState *const graphics = graphics_pipeline_of(device, graphics_root);
    ID3D12PipelineState *const compute = compute_pipeline_of(device, compute_root);
    const UINT first[1] = {0u}, second[1] = {1u}, both[2] = {0u, 1u};
    ID3D12CommandSignature *const draws = signature_of(device, graphics_root, D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW,
                                                       nullptr, 0u, D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED);
    ID3D12CommandSignature *const second_view = signature_of(device, graphics_root,
        D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW, second, 1u, D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED);
    ID3D12CommandSignature *const both_views = signature_of(device, graphics_root,
        D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW, both, 2u, D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED);
    ID3D12CommandSignature *const dispatch_view = signature_of(device, compute_root,
        D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW, first, 1u, D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH);
    ID3D12CommandSignature *const dispatch_output = signature_of(device, compute_root,
        D3D12_INDIRECT_ARGUMENT_TYPE_UNORDERED_ACCESS_VIEW, second, 1u, D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH);
    ID3D12Resource *const arguments = arguments_of(device);
    ID3D12CommandAllocator *allocator = nullptr;
    ID3D12GraphicsCommandList *list = nullptr;
    CHECK_EQ(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
                                            reinterpret_cast<void **>(&allocator)), S_OK);
    CHECK_EQ(device->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr,
                                       __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void **>(&list)), S_OK);
    if (graphics == nullptr || compute == nullptr || draws == nullptr || second_view == nullptr || both_views == nullptr ||
        dispatch_view == nullptr || dispatch_output == nullptr || arguments == nullptr || list == nullptr)
        return;

    // Only the descriptor heap path reads a root CBV from push data, so only it builds these pipelines.
    const bool heap = exports.heap(device);
    const std::uint64_t second_mask[1] = {0x2u}, then_both[2] = {0x2u, 0x3u}, first_mask[1] = {0x1u};
    const D3D12_INDEX_BUFFER_VIEW indices = {arguments->GetGPUVirtualAddress(), 1024u, DXGI_FORMAT_R16_UINT};
    list->SetGraphicsRootSignature(graphics_root);
    list->SetPipelineState(graphics);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->IASetIndexBuffer(&indices);
    list->DrawIndexedInstanced(3u, 1u, 0u, 0, 0u);
    list->ExecuteIndirect(draws, 1u, arguments, 0u, nullptr, 0u);
    exports.judge(graphics, nullptr, 0u);
    list->ExecuteIndirect(second_view, 1u, arguments, 0u, nullptr, 0u);
    list->DrawIndexedInstanced(3u, 1u, 0u, 0, 0u);
    exports.judge(graphics, second_mask, heap ? 1u : 0u);
    list->ExecuteIndirect(both_views, 1u, arguments, 0u, nullptr, 0u);
    exports.judge(graphics, then_both, heap ? 2u : 0u);

    list->SetComputeRootSignature(compute_root);
    list->SetPipelineState(compute);
    list->Dispatch(1u, 1u, 1u);
    list->ExecuteIndirect(dispatch_output, 1u, arguments, 0u, nullptr, 0u);
    exports.judge(compute, nullptr, 0u);
    list->ExecuteIndirect(dispatch_view, 1u, arguments, 0u, nullptr, 0u);
    exports.judge(compute, first_mask, heap ? 1u : 0u);
    CHECK_EQ(list->Close(), S_OK);

    list->Release();
    allocator->Release();
    arguments->Release();
    for (ID3D12CommandSignature *signature : {draws, second_view, both_views, dispatch_view, dispatch_output})
        signature->Release();
    compute->Release();
    graphics->Release();
    compute_root->Release();
    graphics_root->Release();
}

}

TEST(d3d12_indirect_state_device, only_indirect_calls_that_set_root_constant_buffer_views_build_a_pipeline_reading_them_through_memory)
{
    for (const IndirectPath path : {IndirectPath::generated, IndirectPath::emulated}) {
        Withheld held(path, NullRange::sparse);
        av::ExecutorLogRig rig;
        av::LoaderHostApis apis(rig.log);
        apis.open();
        const IndirectRootCbvPipelines exports;
        std::uint32_t judged = 0u;
        for (std::uint32_t index = 0u; index < apis.gpu_count(); index++) {
            av::D3d12HostDevice *const device12 = apis.d3d12_device(index);
            if (device12 == nullptr || device12->device() == nullptr || !is_wanted(apis, index)) continue;
            CHECK(exports.present());
            if (exports.present()) judge_indirect_root_cbv_pipelines(*device12, exports);
            judged++;
        }
        if (judged == 0u) std::fprintf(stderr, "no GPU here runs vkd3d-proton: nothing judged\n");
    }
}

namespace {

using PipelineBytecode = UINT (*)(ID3D12PipelineState *, const void **, UINT);

constexpr UINT most_stages = 5u;

// A shader's bytecode as the application holds it: its own copy, which Direct3D 12 lets it free once the pipeline
// state made from it exists.
class ApplicationBytecode {
public:
    ApplicationBytecode(const void *bytes, std::size_t count)
        : bytes_(static_cast<const unsigned char *>(bytes), static_cast<const unsigned char *>(bytes) + count)
    {
    }

    D3D12_SHADER_BYTECODE shader() const { return {bytes_.data(), bytes_.size()}; }

    bool holds(const void *pointer) const
    {
        const auto *const at = static_cast<const unsigned char *>(pointer);
        return at >= bytes_.data() && at < bytes_.data() + bytes_.size();
    }

private:
    std::vector<unsigned char> bytes_;
};

// A pipeline state reading a root CBV, which builds a pipeline reading it through memory for an indirect call on the
// descriptor heap path and variants for the emulated path elsewhere, both after its creation.
void judge_held_bytecode(av::D3d12HostDevice &host, PipelineBytecode bytecode_of)
{
    const ApplicationBytecode vs(triangle_vs::container, triangle_vs::container_bytes);
    const ApplicationBytecode ps(triangle_ps::container, triangle_ps::container_bytes);
    ID3D12RootSignature *const root = root_of(host, D3D12_ROOT_PARAMETER_TYPE_CBV, D3D12_SHADER_VISIBILITY_PIXEL);
    CHECK(root != nullptr);
    if (root == nullptr) return;
    ID3D12PipelineState *const state = graphics_pipeline_of(host.device(), root, vs.shader(), ps.shader());
    CHECK(state != nullptr);
    if (state != nullptr) {
        const void *held[most_stages] = {};
        const UINT count = bytecode_of(state, held, most_stages);
        CHECK(count <= 2u);
        for (UINT i = 0u; i < count && i < most_stages; i++) {
            CHECK(held[i] != nullptr);
            CHECK(!vs.holds(held[i]));
            CHECK(!ps.holds(held[i]));
        }
        state->Release();
    }
    root->Release();
}

}

// Direct3D 12 lets the application free a shader's bytecode once the pipeline state made from it exists, and
// vkd3d-proton kept the application's pointer in the state wherever it held SPIR-V or a module at creation: a state
// building indirect variants on a device with device generated commands, whose module identifier the driver missed,
// was left with neither once created and compiled its first pipeline reading root CBVs through memory from that
// pointer (a heap use after free in 2 of 12 runs of this file under load on NVIDIA). The state keeps a copy of the
// bytecode it may compile from and nothing of the application's.
TEST(d3d12_indirect_state_device, a_pipeline_state_holds_no_pointer_into_the_bytecode_the_application_made_it_from)
{
    for (const IndirectPath path : {IndirectPath::generated, IndirectPath::emulated}) {
        Withheld held(path, NullRange::sparse);
        av::ExecutorLogRig rig;
        av::LoaderHostApis apis(rig.log);
        apis.open();
        const Vkd3dCore core;
        const auto bytecode_of = reinterpret_cast<PipelineBytecode>(core.symbol("vkd3d_proton_get_pipeline_bytecode"));
        std::uint32_t judged = 0u;
        for (std::uint32_t index = 0u; index < apis.gpu_count(); index++) {
            av::D3d12HostDevice *const device12 = apis.d3d12_device(index);
            if (device12 == nullptr || device12->device() == nullptr || !is_wanted(apis, index)) continue;
            CHECK(bytecode_of != nullptr);
            if (bytecode_of != nullptr) judge_held_bytecode(*device12, bytecode_of);
            judged++;
        }
        if (judged == 0u) std::fprintf(stderr, "no GPU here runs vkd3d-proton: nothing judged\n");
    }
}

// D3D12 refuses a command signature whose stride is not a multiple of 4 bytes; vkd3d-proton took one and rounded it up
// for device generated commands, which then read each command from the wrong place.
TEST(d3d12_indirect_state_device, a_command_signature_whose_stride_is_not_a_multiple_of_four_bytes_is_refused)
{
    for (const IndirectPath path : {IndirectPath::generated, IndirectPath::emulated}) {
        Withheld held(path, NullRange::sparse);
        av::ExecutorLogRig rig;
        av::LoaderHostApis apis(rig.log);
        apis.open();
        std::uint32_t judged = 0u;
        for (std::uint32_t index = 0u; index < apis.gpu_count(); index++) {
            av::D3d12HostDevice *const device12 = apis.d3d12_device(index);
            if (device12 == nullptr || device12->device() == nullptr || !is_wanted(apis, index)) continue;
            ID3D12Device *const device = device12->device();
            CHECK_EQ(draws_signature_of(device, sizeof(D3D12_DRAW_INDEXED_ARGUMENTS)), S_OK);
            CHECK_EQ(draws_signature_of(device, sizeof(D3D12_DRAW_INDEXED_ARGUMENTS) + 4u), S_OK);
            for (const UINT stride : {22u, 23u, 25u, 26u, 27u})
                CHECK_EQ(draws_signature_of(device, stride), E_INVALIDARG);
            judged++;
        }
        if (judged == 0u) std::fprintf(stderr, "no GPU here runs vkd3d-proton: nothing judged\n");
    }
}

