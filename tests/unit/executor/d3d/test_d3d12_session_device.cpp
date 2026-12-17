#include "core/log/log_cadence.hpp"
#include "executor/d3d/shared_surfaces.hpp"
#include "fixtures/d3d12/triangle_ps.hpp"
#include "fixtures/d3d12/triangle_vs.hpp"
#include "core/log/driver_log.hpp"
#include "executor/d3d/d3d12_block_heaps.hpp"
#include "executor/d3d/d3d12_queue_progress.hpp"
#include "executor/d3d/d3d_backend.hpp"
#include "executor/eventfd_wake.hpp"
#include "executor/host_ram_ledger.hpp"
#include "harness/platform/mock_platform.hpp"
#include "executor/host_memory_source.hpp"
#include "executor/owned_fd.hpp"
#include "executor/import_table.hpp"
#include "executor/imported_blob.hpp"
#include "proto/submission/blob_role.hpp"
#include "executor/source_memory.hpp"
#include "executor/vram_gate.hpp"
#include "executor/vram_ledger.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/d3d12_host_device.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/shim/d3d_runtime.hpp"
#include "executor/sharing/host_shares.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/sharing/shared_payload.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "harness/executor/d3d12_answers.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/lease_rig.hpp"
#include "harness/executor/local_import.hpp"
#include "executor/shim/host_heap.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/d3d/d3d_dispatch_client.h"
#include "proto/generated/d3d12/d3d12_dispatch_client.h"
#include "proto/d3d/descriptor_heap_rules.hpp"
#include "proto/d3d/heap_slice_support.hpp"
#include "proto/resources/host_memory_request.hpp"
#include "proto/resources/surface_point.hpp"

#include <cstdint>
#include <initializer_list>
#include <cstdio>
#include "proto/d3d/caps12_layout.hpp"

#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>
#include <unistd.h>

namespace {

using namespace av::d3d12proto;

constexpr std::uint32_t format_b8g8r8a8 = 87u;
constexpr std::uint32_t format_r32g32 = 16u;
constexpr std::uint32_t format_r32g32b32a32 = 2u;
constexpr std::uint32_t size = 64u;
constexpr std::uint32_t row_pitch = size * 4u;
constexpr std::uint32_t heap_default = 1u;
constexpr std::uint32_t heap_upload = 2u;
constexpr std::uint32_t heap_readback = 3u;
constexpr std::uint32_t state_render_target = 0x4u;
constexpr std::uint32_t state_copy_dest = 0x400u;
constexpr std::uint32_t state_copy_source = 0x800u;
constexpr std::uint32_t state_generic_read = 0xac3u;
constexpr std::uint32_t flag_render_target = 0x1u;
constexpr std::uint32_t descriptors_rtv = 2u;
constexpr std::uint32_t dimension_buffer = 1u;
constexpr std::uint32_t dimension_texture2d = 3u;
constexpr std::uint32_t layout_row_major = 1u;
constexpr std::uint32_t topology_type_triangle = 3u;
constexpr std::uint32_t topology_triangles = 4u;
constexpr std::uint32_t visibility_pixel = 5u;
constexpr std::uint32_t root_cbv = 2u;
constexpr std::uint32_t allow_input_layout = 0x1u;
constexpr std::uint32_t driver_internal_error = 0x887A0020u;

constexpr std::size_t   region_bytes = 16u << 20u;
constexpr std::size_t   lent_bytes = 8u << 20u;
constexpr std::uint64_t heap_bytes = 64u * 1024u;
constexpr std::uint64_t readback_address = 0x100000000ull;
constexpr std::uint64_t upload_address = 0x200000000ull;

const av::HostMemoryRequest upload_memory(av::HostMemoryRequest::Kind::upload, 0u);
const av::HostMemoryRequest readback_memory(av::HostMemoryRequest::Kind::readback, 0u);

enum Id : std::uint32_t {
    queue = 1, allocator, list, target, rtv_heap, readback_heap, readback, upload_heap, vertices, constants,
    root, pipeline, signature, arguments, counts, shown, shown_rtv
};

struct HeapMemory {
    std::uint64_t readback;
    std::uint64_t upload;
};
HeapMemory heaps = {};
std::uint8_t *readback_native = nullptr;
std::uint8_t *upload_native = nullptr;

struct Vertex {
    float x, y;
    float r, g, b, a;
};

bool wanted_gpu(av::LoaderHostApis &apis, std::uint32_t index)
{
    const char *const wanted = std::getenv("AV_TEST_HOST_GPU");
    if (wanted == nullptr) return true;
    std::uint8_t candidate[16] = {};
    apis.gpu_uuid(index, candidate);
    char text[33] = {};
    for (std::uint32_t at = 0u; at < 16u; at++) std::snprintf(text + 2u * at, 3u, "%02x", candidate[at]);
    return std::strcmp(text, wanted) == 0;
}

bool host_devices(av::LoaderHostApis &apis, av::D3d11HostDevice *&device11, av::D3d12HostDevice *&device12,
                  av::HostShares *&shares, av::HostMemorySource *&source)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    apis.open();
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++) {
        if (!wanted_gpu(apis, index)) continue;
        device11 = apis.d3d11_device(index);
        device12 = apis.d3d12_device(index);
        shares = apis.shares(index);
        source = apis.memory_source(index);
        if (source != nullptr) source->honour_guest_pat();
        if (device11 != nullptr && device12 != nullptr && source != nullptr) return true;
    }
    std::fprintf(stderr, "no GPU here runs vkd3d-proton: nothing judged\n");
    return false;
}

bool metered_gpu(av::LoaderHostApis &apis, std::uint32_t &index)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    apis.open();
    for (index = 0u; index < apis.gpu_count(); index++)
        if (wanted_gpu(apis, index) && apis.d3d12_device(index) != nullptr && apis.vram_ledger(index) != nullptr)
            return true;
    std::fprintf(stderr, "no GPU here runs vkd3d-proton: nothing judged\n");
    return false;
}

av::SessionShares *shared_as(av::SessionShares &session, av::HostShares *shares, av::D3dBackend &backend)
{
    session.bind(*shares, 1u, backend);
    return &session;
}

bool imports(av::D3d12HostDevice &device, av::D3dLoopback &wire)
{
    const std::uint64_t        memory = wire.open_memory(readback_memory, heap_bytes);
    const av::SourceMemory *const held = wire.source_memory(memory);
    av::OwnedFd                shared;
    const bool                 exported = held != nullptr && held->share(shared);
    ID3D12Heap *const imported =
        exported ? device.import_dmabuf_heap(held->pointer(), shared.fd(), held->size()) : nullptr;
    wire.close_memory(memory);
    if (imported == nullptr) {
        std::fprintf(stderr, "this vkd3d-proton opens no heap over a dma-buf (third_party/vkd3d-proton is not accel-virt's fork): nothing judged\n");
        return false;
    }
    imported->Release();
    return true;
}

HeapProperties heap_of(std::uint32_t type)
{
    return HeapProperties{type, 0u, 0u, 0u};
}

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

// Asks the executor for heaps the host places for as long as one test runs: the setting and the views of
// those heaps are the process's, and a later test must find neither.
class HostPlacedHeaps {
public:
    explicit HostPlacedHeaps(bool wanted) : set_(wanted)
    {
        if (set_) setenv("AV_HEAP_PLACEMENT", "native", 1);
    }
    ~HostPlacedHeaps()
    {
        if (!set_) return;
        unsetenv("AV_HEAP_PLACEMENT");
        readback_native = nullptr;
        upload_native = nullptr;
    }
    HostPlacedHeaps(const HostPlacedHeaps &) = delete;
    HostPlacedHeaps &operator=(const HostPlacedHeaps &) = delete;

private:
    bool set_;
};

bool place_heap(av::D3dLoopback &wire, std::uint32_t id, std::uint32_t type, std::uint8_t *&view)
{
    std::uint32_t hresult = 1u;
    std::uint64_t placed = 0u;
    if (!av_d3d12_CreateHeap12(wire, id, heap_of(type), 0u, heap_bytes, 0u, 0u, 0u, &hresult, &placed)) return false;
    if (hresult != 0u || placed != id) return false;
    view = wire.take_placed_heap(placed, heap_bytes);
    return view != nullptr;
}

void make_frame(av::D3dLoopback &wire, bool native = false)
{
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    Caps12        caps = {};
    std::uint8_t  formats[4096] = {};
    std::uint64_t formats_size = 0u;
    hresult = 1u;
    CHECK(av_d3d12_QueryCaps12(wire, &hresult, &caps, formats, sizeof formats, &formats_size));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(caps.layout, av::caps12_layout);
    CHECK(caps.feature_level >= 0xb000u);
    CHECK(caps.descriptor_sizes[descriptors_rtv] != 0u);
    CHECK(formats_size != 0u);
    CHECK(caps.max_gpu_va_bits_per_resource >= 31u && caps.max_gpu_va_bits_per_resource <= 64u);
    CHECK(caps.max_view_heap_size >= 1000000u);
    CHECK(caps.max_sampler_heap_size >= av::DescriptorHeapRules::runtime_fewest_samplers);
    CHECK(caps.max_sampler_heap_size_with_static_samplers >= 2048u);
    CHECK_EQ(caps.no_output_sample_counts & av::DescriptorHeapRules::runtime_no_output_sample_counts,
             av::DescriptorHeapRules::runtime_no_output_sample_counts);
    CHECK(caps.execute_indirect_tier >= 10u);
    CHECK(av_d3d12_CreateCommandQueue12(wire, queue, 0u, 0u, 0u));
    CHECK(av_d3d12_CreateCommandAllocator12(wire, allocator, 0u));
    CHECK(av_d3d12_CreateCommandList12(wire, list, allocator, 0u, 0u));

    ResourceDesc texture = {};
    texture.width = size;
    texture.dimension = dimension_texture2d;
    texture.height = size;
    texture.depth_or_array = 1u;
    texture.mip_levels = 1u;
    texture.format = format_b8g8r8a8;
    texture.sample_count = 1u;
    texture.flags = flag_render_target;
    std::uint64_t bytes = 0u, alignment = 0u;
    CHECK(av_d3d12_ResourceAllocation12(wire, texture, &bytes, &alignment));
    CHECK(bytes >= std::uint64_t{size} * size * 4u);
    CHECK(alignment != 0u && (alignment & (alignment - 1u)) == 0u);
    ResourceDesc refused = texture;
    refused.dimension = 9u;
    CHECK(av_d3d12_ResourceAllocation12(wire, refused, &bytes, &alignment));
    CHECK_EQ(bytes, ~std::uint64_t{0});
    CHECK(caps.wave_lane_min >= 4u && caps.wave_lane_min <= caps.wave_lane_max);
    CHECK(caps.total_lanes >= caps.wave_lane_max);
    CHECK(av_d3d12_CreateCommittedResource12(wire, target, heap_of(heap_default), 0u, texture, state_render_target,
                                              ClearValue{}, 0u));
    CHECK(av_d3d12_CreateDescriptorHeap12(wire, rtv_heap, descriptors_rtv, 1u, 0u));
    ViewDesc view = {};
    view.resource = target;
    CHECK(av_d3d12_CreateRenderTargetView12(wire, DescriptorRef{rtv_heap, 0u}, 0u, view));

    if (native) {
        CHECK(place_heap(wire, readback_heap, heap_readback, readback_native));
        std::memset(readback_native, 0xcd, heap_bytes);
    } else {
        heaps.readback = wire.open_memory(readback_memory, heap_bytes);
        CHECK(heaps.readback != 0u);
        std::memset(wire.memory(heaps.readback), 0xcd, heap_bytes);
        CHECK(av_d3d12_CreateHeap12(wire, readback_heap, heap_of(heap_readback), 0u, heap_bytes, 0u, heaps.readback, 0u));
    }
    CHECK(av_d3d12_CreatePlacedResource12(wire, readback, readback_heap, 0u, buffer_of(row_pitch * size),
                                           state_copy_dest, ClearValue{}, readback_address));
}

void read_frame(av::D3dLoopback &wire)
{
    const Barrier to_copy = {0u, 0u, target, 0xffffffffu, state_render_target, state_copy_source, 0u, 0u};
    CHECK(av_d3d12_ResourceBarrier12(wire, list, 1u, &to_copy));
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
    CHECK(av_d3d12_CopyTextureRegion12(wire, list, into, 0u, 0u, 0u, from, 0u, Box{}));
    const Barrier back = {0u, 0u, target, 0xffffffffu, state_copy_source, state_render_target, 0u, 0u};
    CHECK(av_d3d12_ResourceBarrier12(wire, list, 1u, &back));
    CHECK(av_d3d12_CloseCommandList12(wire, list));
    const std::uint32_t lists[1] = {list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, queue, 1u, lists));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
}

std::uint32_t pixel(const av::D3dLoopback &wire, std::uint32_t x, std::uint32_t y)
{
    std::uint32_t value = 0u;
    const std::uint8_t *const at = readback_native != nullptr ? readback_native + y * row_pitch + x * 4u
                                                              : wire.memory(heaps.readback, y * row_pitch + x * 4u);
    std::memcpy(&value, at, sizeof(value));
    return value;
}

void make_triangle(av::D3dLoopback &wire, bool whole_containers, bool native = false,
                   const std::uint8_t *cached = nullptr, std::uint64_t cached_size = 0u)
{
    if (native) {
        CHECK(place_heap(wire, upload_heap, heap_upload, upload_native));
    } else {
        heaps.upload = wire.open_memory(upload_memory, heap_bytes);
        CHECK(heaps.upload != 0u);
        CHECK(av_d3d12_CreateHeap12(wire, upload_heap, heap_of(heap_upload), 0u, heap_bytes, 0u, heaps.upload, 0u));
    }
    const Vertex triangle[3] = {{-1.0f, -1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                {-1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                {0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f}};
    std::uint8_t *const upload_view = native ? upload_native : wire.memory(heaps.upload);
    std::memcpy(upload_view, triangle, sizeof(triangle));
    const float tint[4] = {0.5f, 0.5f, 0.5f, 1.0f};
    std::memcpy(upload_view + 256u, tint, sizeof(tint));
    CHECK(av_d3d12_CreatePlacedResource12(wire, vertices, upload_heap, 0u, buffer_of(256u), state_generic_read,
                                           ClearValue{}, upload_address));
    CHECK(av_d3d12_CreatePlacedResource12(wire, constants, upload_heap, 256u, buffer_of(256u), state_generic_read,
                                           ClearValue{}, upload_address + 256u));

    const RootParameter tint_view = {root_cbv, visibility_pixel, 0u, 0u, 0u, 0u, 0u, 0u};
    CHECK(av_d3d12_CreateRootSignature12(wire, root, allow_input_layout, 1u, &tint_view, 0u, nullptr, 0u, nullptr));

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
    state.topology_type = topology_type_triangle;
    state.render_targets = 1u;
    state.rtv_formats[0] = format_b8g8r8a8;
    state.sample_count = 1u;
    const InputElement elements[2] = {{0u, 0u, format_r32g32, 0u, 0u, 0u}, {0u, 8u, format_r32g32b32a32, 0u, 0u, 1u}};
    SignatureEntry signatures[8] = {};
    std::uint32_t  count = 0u;
    for (const SignatureEntry &entry : triangle_vs::signatures) signatures[count++] = entry;
    for (const SignatureEntry &entry : triangle_ps::signatures) signatures[count++] = entry;
    const void *const vs = whole_containers ? static_cast<const void *>(triangle_vs::container)
                                            : static_cast<const void *>(triangle_vs::program);
    const void *const ps = whole_containers ? static_cast<const void *>(triangle_ps::container)
                                            : static_cast<const void *>(triangle_ps::program);
    const std::uint64_t vs_bytes = whole_containers ? triangle_vs::container_bytes : triangle_vs::program_bytes;
    const std::uint64_t ps_bytes = whole_containers ? triangle_ps::container_bytes : triangle_ps::program_bytes;
    CHECK(av_d3d12_CreateGraphicsPipeline12(wire, pipeline, root, state, 2u, elements, whole_containers ? 0u : count,
                                             signatures, 0u, nullptr, 0u, nullptr, 0xFFFFFFFFu, vs, vs_bytes, nullptr, 0u, nullptr, 0u, nullptr, 0u, ps,
                                             ps_bytes, nullptr, 0u, nullptr, 0u, cached, cached_size));
}

void bind_triangle(av::D3dLoopback &wire)
{
    CHECK(av_d3d12_ClearRenderTargetView12(wire, list, DescriptorRef{rtv_heap, 0u}, Float4{{0.0f, 0.0f, 1.0f, 1.0f}},
                                            0u, nullptr));
    const DescriptorRef targets[1] = {{rtv_heap, 0u}};
    CHECK(av_d3d12_SetRenderTargets12(wire, list, 1u, targets, 0u, DescriptorRef{}));
    const Viewport viewport = {0.0f, 0.0f, float(size), float(size), 0.0f, 1.0f};
    CHECK(av_d3d12_SetViewports12(wire, list, 1u, &viewport));
    const Rect scissor = {0, 0, int(size), int(size)};
    CHECK(av_d3d12_SetScissorRects12(wire, list, 1u, &scissor));
    CHECK(av_d3d12_SetRootSignature12(wire, list, 0u, root));
    CHECK(av_d3d12_SetPipelineState12(wire, list, pipeline));
    CHECK(av_d3d12_SetRootView12(wire, list, 0u, 0u, 0u, upload_address + 256u));
    const VertexBufferView binding = {upload_address, 3u * sizeof(Vertex), sizeof(Vertex)};
    CHECK(av_d3d12_SetVertexBuffers12(wire, list, 0u, 1u, &binding));
    CHECK(av_d3d12_SetTopology12(wire, list, topology_triangles));
}

void draw_triangle(av::D3dLoopback &wire)
{
    bind_triangle(wire);
    CHECK(av_d3d12_DrawInstanced12(wire, list, 3u, 1u, 0u, 0u));
}

void judge_triangle(const av::D3dLoopback &wire)
{
    const std::uint32_t tinted = pixel(wire, 4u, size / 2u);
    CHECK_EQ(tinted & 0xff00ffffu, 0xff000000u);
    CHECK((tinted >> 16u & 0xffu) >= 0x7fu && (tinted >> 16u & 0xffu) <= 0x80u);
    CHECK_EQ(pixel(wire, size - 4u, size / 2u), 0xff0000ffu);
}

}

TEST(d3d12_session_device, every_gpu_dxvk_opens_a_device_on_opens_a_vkd3d_proton_device_too)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    apis.open();
    const char *const wanted = std::getenv("AV_TEST_HOST_GPU");
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++) {
        std::uint8_t uuid[16] = {};
        apis.gpu_uuid(index, uuid);
        char text[33] = {};
        for (std::uint32_t at = 0u; at < 16u; at++) std::snprintf(text + 2u * at, 3u, "%02x", uuid[at]);
        if (wanted != nullptr && std::strcmp(text, wanted) != 0) continue;
        if (apis.d3d11_device(index) == nullptr) continue;
        CHECK(apis.d3d12_device(index) != nullptr);
    }
}

TEST(d3d12_session_device, a_device_of_the_host_runtime_holds_one_account_of_the_gate_while_it_lives_and_gives_every_byte_back_when_destroyed)
{
    constexpr std::uint32_t descriptor_count = 64u;
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t      index = 0u;
    if (!metered_gpu(apis, index)) return;
    av::VramLedger *const    vram = apis.vram_ledger(index);
    av::HostRamLedger *const host = apis.host_ram_ledger();
    av::D3dRuntime           runtime;
    CHECK(runtime.open());
    std::uint8_t uuid[16] = {};
    apis.gpu_uuid(index, uuid);
    const av::VramGate &gate = apis.vram_gate();
    const std::uint32_t live_at_start = gate.live();
    const std::uint64_t leaked_at_start = gate.leaked();
    const std::uint64_t leaked_host_at_start = gate.leaked_host();
    const std::uint64_t vram_at_start = vram->used();
    const std::uint64_t host_at_start = host->used();
    D3D12_HEAP_DESC heap_desc = {};
    heap_desc.SizeInBytes = heap_bytes;
    heap_desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
    heap_desc.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
    D3D12_RESOURCE_DESC buffer = {};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = heap_bytes;
    buffer.Height = 1u;
    buffer.DepthOrArraySize = 1u;
    buffer.MipLevels = 1u;
    buffer.SampleDesc.Count = 1u;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES upload = {};
    upload.Type = D3D12_HEAP_TYPE_UPLOAD;
    const D3D12_DESCRIPTOR_HEAP_DESC table_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, descriptor_count,
                                                   D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0u};
    void *made = nullptr;
    CHECK(SUCCEEDED(runtime.create_device12(uuid, made)) && made != nullptr);
    if (made != nullptr) {
        ID3D12Device *const device = static_cast<ID3D12Device *>(made);
        CHECK_EQ(gate.live(), live_at_start + 1u);
        ID3D12Heap           *heap = nullptr;
        ID3D12Resource       *placed = nullptr;
        ID3D12Resource       *committed = nullptr;
        ID3D12DescriptorHeap *table = nullptr;
        CHECK(SUCCEEDED(device->CreateHeap(&heap_desc, __uuidof(ID3D12Heap), reinterpret_cast<void **>(&heap))));
        CHECK(heap != nullptr && SUCCEEDED(device->CreatePlacedResource(heap, 0u, &buffer, D3D12_RESOURCE_STATE_COMMON,
                                                                         nullptr, __uuidof(ID3D12Resource),
                                                                         reinterpret_cast<void **>(&placed))));
        CHECK(SUCCEEDED(device->CreateCommittedResource(&upload, D3D12_HEAP_FLAG_NONE, &buffer,
                                                        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                        __uuidof(ID3D12Resource),
                                                        reinterpret_cast<void **>(&committed))));
        CHECK(SUCCEEDED(device->CreateDescriptorHeap(&table_desc, __uuidof(ID3D12DescriptorHeap),
                                                     reinterpret_cast<void **>(&table))));
        CHECK(vram->used() + host->used() > vram_at_start + host_at_start);
        if (table != nullptr) table->Release();
        if (committed != nullptr) committed->Release();
        if (placed != nullptr) placed->Release();
        if (heap != nullptr) heap->Release();
        device->Release();
    }
    CHECK_EQ(gate.live(), live_at_start);
    CHECK_EQ(gate.leaked(), leaked_at_start);
    CHECK_EQ(gate.leaked_host(), leaked_host_at_start);
    CHECK_EQ(vram->used(), vram_at_start);
    CHECK_EQ(host->used(), host_at_start);
    CHECK_EQ(rig.sink.holding("closed with bytes still charged"), 0u);
}

TEST(d3d12_session_device, a_cleared_target_reads_back_through_guest_memory)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    if (!imports(*device12, wire)) {
        backend.shut_down();
        return;
    }
    make_frame(wire);

    CHECK(av_d3d12_ClearRenderTargetView12(wire, list, DescriptorRef{rtv_heap, 0u}, Float4{{1.0f, 0.0f, 0.0f, 1.0f}},
                                            0u, nullptr));
    read_frame(wire);
    CHECK_EQ(pixel(wire, 0u, 0u), 0xffff0000u);
    CHECK_EQ(pixel(wire, size - 1u, size - 1u), 0xffff0000u);
    CHECK_EQ(wire.refused(), 0u);

    CHECK(av_d3d12_ResetCommandAllocator12(wire, allocator));
    CHECK(av_d3d12_ResetCommandList12(wire, list, allocator, 0u));
    CHECK(av_d3d12_ClearRenderTargetView12(wire, list, DescriptorRef{rtv_heap, 0u}, Float4{{0.0f, 1.0f, 0.0f, 1.0f}},
                                            0u, nullptr));
    read_frame(wire);
    CHECK_EQ(pixel(wire, size / 2u, size / 2u), 0xff00ff00u);

    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK(av_d3d12_CloseCommandList12(wire, 77u));
    CHECK(av_d3d12_ClearRenderTargetView12(wire, list, DescriptorRef{rtv_heap, 5u}, Float4{}, 0u, nullptr));
    CHECK(av_d3d12_SetRootView12(wire, list, 0u, 0u, 0u, 0x999u));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, driver_internal_error);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d12_session_device, a_triangle_drawn_from_ddi_dxil_reads_back_where_it_was_drawn)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    for (int whole = 0; whole < 2; whole++) {
        av::D3dBackend backend(rig.log);
        av::SessionShares session;
        CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
        av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
        if (!imports(*device12, wire)) {
            backend.shut_down();
            return;
        }
        make_frame(wire);
        make_triangle(wire, whole != 0);
        CHECK_EQ(wire.refused(), 0u);
        draw_triangle(wire);
        read_frame(wire);
        judge_triangle(wire);
        std::uint32_t removed = 1u;
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, 0u);
        CHECK_EQ(wire.refused(), 0u);
        CHECK(backend.invariants_hold());
        backend.shut_down();
    }
}

TEST(d3d12_session_device, a_pipeline_made_from_the_blob_another_session_kept_draws_the_same_and_a_stale_blob_still_draws)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    std::vector<std::uint8_t> blob(std::size_t{1} << 20);
    std::uint64_t             blob_size = 0u;
    {
        av::D3dBackend    backend(rig.log);
        av::SessionShares session;
        CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
        av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
        if (!imports(*device12, wire)) {
            backend.shut_down();
            return;
        }
        make_frame(wire);
        make_triangle(wire, false);
        std::uint32_t answered = 1u;
        CHECK(av_d3d12_PipelineBlob12(wire, pipeline, &answered, blob.data(), blob.size(), &blob_size));
        CHECK_EQ(answered, 0u);
        CHECK(blob_size != 0u && blob_size <= blob.size());
        std::uint32_t unknown = 0u;
        std::uint64_t unknown_size = 1u;
        CHECK(av_d3d12_PipelineBlob12(wire, 0x7777u, &unknown, blob.data() + blob_size, 16u, &unknown_size));
        CHECK(unknown != 0u);
        CHECK_EQ(unknown_size, 0u);
        CHECK_EQ(wire.refused(), 0u);
        backend.shut_down();
    }
    for (int stale = 0; stale < 2; stale++) {
        std::vector<std::uint8_t> given(blob.begin(), blob.begin() + static_cast<std::ptrdiff_t>(blob_size));
        if (stale != 0)
            for (std::size_t at = given.size() / 4u; at < given.size(); at += 7u) given[at] ^= 0xA5u;
        av::D3dBackend    backend(rig.log);
        av::SessionShares session;
        CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
        av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
        CHECK(imports(*device12, wire));
        make_frame(wire);
        make_triangle(wire, false, false, given.data(), given.size());
        CHECK_EQ(wire.refused(), 0u);
        draw_triangle(wire);
        read_frame(wire);
        judge_triangle(wire);
        std::uint32_t removed = 1u;
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, 0u);
        CHECK(backend.invariants_hold());
        backend.shut_down();
    }
}

// The host APIs opened while one lives run under the Khronos validation layer, which writes its errors to a file.
class ValidationLog {
public:
    ValidationLog()
    {
        const int made = mkstemp(path_);
        if (made >= 0) close(made);
        setenv("VK_INSTANCE_LAYERS", "VK_LAYER_KHRONOS_validation", 1);
        setenv("VK_KHRONOS_VALIDATION_DEBUG_ACTION", "VK_DBG_LAYER_ACTION_LOG_MSG", 1);
        setenv("VK_KHRONOS_VALIDATION_REPORT_FLAGS", "error", 1);
        setenv("VK_KHRONOS_VALIDATION_LOG_FILENAME", path_, 1);
    }
    ~ValidationLog()
    {
        unsetenv("VK_INSTANCE_LAYERS");
        unsetenv("VK_KHRONOS_VALIDATION_DEBUG_ACTION");
        unsetenv("VK_KHRONOS_VALIDATION_REPORT_FLAGS");
        unsetenv("VK_KHRONOS_VALIDATION_LOG_FILENAME");
        unlink(path_);
    }
    ValidationLog(const ValidationLog &) = delete;
    ValidationLog &operator=(const ValidationLog &) = delete;

    // Whether the layer was loaded into this process, which it is only where it is installed.
    bool loaded() const { return holds("/proc/self/maps", "VkLayer_khronos_validation") != 0u; }

    // The errors the layer wrote naming vuid.
    std::uint32_t errors(const char *vuid) const { return holds(path_, vuid); }

private:
    std::uint32_t holds(const char *path, const char *text) const
    {
        std::FILE *const file = std::fopen(path, "rb");
        if (file == nullptr) return 0u;
        std::vector<char> read;
        char chunk[4096];
        for (std::size_t got; (got = std::fread(chunk, 1u, sizeof(chunk), file)) != 0u;) read.insert(read.end(), chunk, chunk + got);
        std::fclose(file);
        read.push_back('\0');
        std::uint32_t found = 0u;
        for (const char *at = std::strstr(read.data(), text); at != nullptr; at = std::strstr(at + 1, text)) found++;
        return found;
    }

    char path_[32] = "/tmp/av-validation-XXXXXX";
};

// A heap over guest memory imports a dma-buf and a native heap exports one. The buffer vkd3d-proton binds to all of a
// heap's memory must name the handle type the memory came or leaves by (VUID-VkBindBufferMemoryInfo-memory-02985 and
// -02726), and named none: a driver may lay out or place such a buffer differently from one over memory it allocated.
TEST(d3d12_session_device, the_buffer_over_a_heap_imported_from_or_exported_as_a_dma_buf_names_that_handle_type)
{
    const ValidationLog validation;
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    if (!validation.loaded()) {
        std::fprintf(stderr, "the Khronos validation layer is not installed: nothing judged\n");
        return;
    }
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12, nullptr, nullptr, source));
    {
        av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
        CHECK(imports(*device12, wire));
    }
    if (device12->exports_heaps()) {
        D3D12_HEAP_DESC desc = {};
        desc.SizeInBytes = heap_bytes;
        desc.Properties.Type = D3D12_HEAP_TYPE_CUSTOM;
        desc.Properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_BACK;
        desc.Properties.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
        desc.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
        av::OwnedFd descriptor;
        ID3D12Heap *const exported = device12->create_exported_heap(desc, descriptor);
        CHECK(exported != nullptr);
        if (exported != nullptr) exported->Release();
    }
    backend.shut_down();
    CHECK_EQ(validation.errors("memory-02985"), 0u);
    CHECK_EQ(validation.errors("memory-02726"), 0u);
    CHECK_EQ(validation.errors("VUID-VkBufferCreateInfo-pNext-00920"), 0u);
}

TEST(d3d12_session_device, native_upload_and_readback_heaps_are_host_memory_the_guest_maps_and_a_triangle_drawn_from_them_reads_back)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    if (!device12->exports_heaps()) {
        std::fprintf(stderr, "this vkd3d-proton exports no heap (tools/vkd3d-proton-patches): nothing judged\n");
        return;
    }
    setenv("AV_HEAP_PLACEMENT", "native", 1);
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12, nullptr, nullptr, source));
    unsetenv("AV_HEAP_PLACEMENT");
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    std::uint32_t placement = 0u;
    CHECK(av_d3d12_QueryHeapPlacement12(wire, &placement));
    CHECK_EQ(placement, 1u);
    std::uint32_t slices = 7u;
    CHECK(av_d3d12_QueryHeapSlices12(wire, &slices));
    CHECK_EQ(slices, static_cast<std::uint32_t>(av::HeapSliceSupport::none));
    readback_native = nullptr;
    upload_native = nullptr;
    make_frame(wire, true);
    make_triangle(wire, false, true);
    CHECK_EQ(wire.refused(), 0u);
    CHECK_EQ(source->placed(), 0u);
    draw_triangle(wire);
    read_frame(wire);
    judge_triangle(wire);
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
    readback_native = nullptr;
    upload_native = nullptr;
}

TEST(d3d12_session_device, a_native_heap_the_guest_never_maps_is_dropped_with_its_heap_and_a_host_that_imports_places_nothing)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    if (!device12->exports_heaps()) return;
    for (int native = 0; native < 2; native++) {
        setenv("AV_HEAP_PLACEMENT", native != 0 ? "native" : "import", 1);
        av::D3dBackend backend(rig.log);
        av::SessionShares session;
        CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12, nullptr, nullptr, source));
        unsetenv("AV_HEAP_PLACEMENT");
        av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
        std::uint32_t placement = 7u;
        CHECK(av_d3d12_QueryHeapPlacement12(wire, &placement));
        CHECK_EQ(placement, native != 0 ? 1u : 0u);
        std::uint32_t hresult = 1u;
        std::uint64_t placed = 9u;
        CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
        if (native != 0) {
            CHECK(av_d3d12_CreateHeap12(wire, upload_heap, heap_of(heap_upload), 0u, heap_bytes, 0u, 0u, 0u, &hresult, &placed));
            CHECK_EQ(hresult, 0u);
            CHECK_EQ(placed, std::uint64_t{upload_heap});
            CHECK_EQ(source->placed(), 1u);
            CHECK(av_d3d12_Destroy12(wire, upload_heap));
            CHECK_EQ(source->placed(), 0u);
        }
        backend.shut_down();
    }
}

TEST(d3d12_session_device, a_session_on_a_host_that_imports_no_heap_refuses_a_heap_over_guest_memory_and_keeps_working)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    if (!device12->exports_heaps()) return;
    setenv("AV_HEAP_PLACEMENT", "native", 1);
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12, nullptr, nullptr, source));
    unsetenv("AV_HEAP_PLACEMENT");
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    readback_native = nullptr;
    upload_native = nullptr;
    make_frame(wire, true);
    std::uint32_t hresult = 1u;
    const std::uint64_t memory = wire.open_memory(readback_memory, heap_bytes);
    CHECK(memory != 0u);
    std::uint64_t placed = 9u;
    constexpr std::uint32_t refused_heap = 60u;
    CHECK(av_d3d12_CreateHeap12(wire, refused_heap, heap_of(heap_readback), 0u, heap_bytes, 0u, memory, 0u, &hresult,
                                &placed));
    CHECK_EQ(hresult, static_cast<std::uint32_t>(E_OUTOFMEMORY));
    CHECK_EQ(placed, std::uint64_t{0});
    CHECK(rig.sink.holding("over guest memory is refused") != 0u);
    make_triangle(wire, false, true);
    draw_triangle(wire);
    read_frame(wire);
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
    readback_native = nullptr;
    upload_native = nullptr;
}

TEST(d3d12_session_device, a_guest_that_keeps_asking_for_heaps_the_host_refuses_is_logged_a_few_times_and_then_rarely)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    if (!device12->exports_heaps()) return;
    setenv("AV_HEAP_PLACEMENT", "native", 1);
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12, nullptr, nullptr, source));
    unsetenv("AV_HEAP_PLACEMENT");
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    readback_native = nullptr;
    upload_native = nullptr;
    make_frame(wire, true);
    const std::uint64_t memory = wire.open_memory(readback_memory, heap_bytes);
    CHECK(memory != 0u);
    constexpr std::uint32_t asks = 300u;
    const std::uint32_t     before = rig.sink.lines();
    for (std::uint32_t ask = 0u; ask < asks; ask++) {
        std::uint32_t hresult = 1u;
        std::uint64_t placed = 9u;
        CHECK(av_d3d12_CreateHeap12(wire, 600u + ask, heap_of(heap_readback), 0u, heap_bytes, 0u, memory, 0u,
                                    &hresult, &placed));
        CHECK_EQ(hresult, static_cast<std::uint32_t>(E_OUTOFMEMORY));
    }
    const std::uint32_t told = rig.sink.lines() - before;
    CHECK(told >= av::LogCadence::spoken_first);
    CHECK(told <= av::LogCadence::spoken_first + asks / av::LogCadence::then_every);
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    backend.shut_down();
    readback_native = nullptr;
    upload_native = nullptr;
}

namespace {

constexpr std::uint64_t arguments_at = 512u, counts_at = 768u, argument_bytes = 256u;
constexpr std::uint32_t draw_bytes = 16u;
constexpr IndirectArgument draw_argument = {0u, 0u, 0u, 0u};

void make_indirect(av::D3dLoopback &wire)
{
    make_frame(wire);
    make_triangle(wire, false);
    const std::uint32_t draw[4] = {3u, 1u, 0u, 0u};
    std::memcpy(wire.memory(heaps.upload, arguments_at), draw, sizeof draw);
    const std::uint32_t one = 1u;
    std::memcpy(wire.memory(heaps.upload, counts_at), &one, sizeof one);
    CHECK(av_d3d12_CreatePlacedResource12(wire, arguments, upload_heap, arguments_at, buffer_of(argument_bytes),
                                           state_generic_read, ClearValue{}, upload_address + arguments_at));
    CHECK(av_d3d12_CreatePlacedResource12(wire, counts, upload_heap, counts_at, buffer_of(argument_bytes),
                                           state_generic_read, ClearValue{}, upload_address + counts_at));
    CHECK(av_d3d12_CreateCommandSignature12(wire, signature, 0u, draw_bytes, 1u, &draw_argument));
}

using Misuse = void (*)(av::D3dLoopback &wire);

constexpr Misuse misuses[] = {
    [](av::D3dLoopback &wire) {
        const IndirectArgument taken[2] = {{5u, 0u, 0u, 1u}, draw_argument};
        CHECK(av_d3d12_CreateCommandSignature12(wire, signature + 1u, root, 20u, 2u, taken));
    },
    [](av::D3dLoopback &wire) {
        const IndirectArgument taken[2] = {{6u, 1u, 0u, 0u}, draw_argument};
        CHECK(av_d3d12_CreateCommandSignature12(wire, signature + 1u, root, 24u, 2u, taken));
    },
    [](av::D3dLoopback &wire) {
        const IndirectArgument taken[2] = {{6u, 0u, 0u, 0u}, draw_argument};
        CHECK(av_d3d12_CreateCommandSignature12(wire, signature + 1u, pipeline, 24u, 2u, taken));
    },
    [](av::D3dLoopback &wire) {
        CHECK(av_d3d12_ExecuteIndirect12(wire, list, signature, argument_bytes / draw_bytes + 1u, arguments, 0u,
                                          0u, 0u));
    },
    [](av::D3dLoopback &wire) {
        CHECK(av_d3d12_ExecuteIndirect12(wire, list, signature, 1u, arguments, 0u, counts, 2u));
    },
    [](av::D3dLoopback &wire) {
        CHECK(av_d3d12_ExecuteIndirect12(wire, list, signature, 1u, arguments, 0u, counts, argument_bytes));
    },
    [](av::D3dLoopback &wire) {
        CHECK(av_d3d12_ExecuteIndirect12(wire, list, signature, 1u, arguments, 0u, pipeline, 0u));
    },
    [](av::D3dLoopback &wire) {
        CHECK(av_d3d12_ExecuteIndirect12(wire, list, signature, 1u, target, 0u, 0u, 0u));
    },
    [](av::D3dLoopback &wire) {
        CHECK(av_d3d12_ExecuteIndirect12(wire, list, signature, 1u, arguments, 0u, target, 0u));
    },
    [](av::D3dLoopback &wire) {
        CHECK(av_d3d12_ExecuteIndirect12(wire, list, pipeline, 1u, arguments, 0u, 0u, 0u));
    },
};

}

TEST(d3d12_session_device, a_triangle_drawn_indirectly_reads_back_where_it_was_drawn)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    if (!imports(*device12, wire)) {
        backend.shut_down();
        return;
    }
    make_indirect(wire);
    bind_triangle(wire);
    CHECK(av_d3d12_ExecuteIndirect12(wire, list, signature, 4u, arguments, 0u, counts, 0u));
    read_frame(wire);
    judge_triangle(wire);
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

namespace {

constexpr IndirectArgument vertex_view_argument = {3u, 0u, 0u, 0u};
constexpr std::uint32_t view_command_bytes = 32u;

void indirect_through_a_vertex_view(av::D3dLoopback &wire, std::uint64_t view_address, bool &translated)
{
    make_frame(wire);
    make_triangle(wire, false);
    struct Command {
        std::uint64_t address;
        std::uint32_t size, stride;
        std::uint32_t draw[4];
    } command = {view_address, 3u * sizeof(Vertex), sizeof(Vertex), {3u, 1u, 0u, 0u}};
    std::memcpy(wire.memory(heaps.upload, arguments_at), &command, sizeof command);
    CHECK(av_d3d12_CreatePlacedResource12(wire, arguments, upload_heap, arguments_at, buffer_of(argument_bytes),
                                           state_generic_read, ClearValue{}, upload_address + arguments_at));
    const IndirectArgument taken[2] = {vertex_view_argument, draw_argument};
    translated = av_d3d12_CreateCommandSignature12(wire, signature, 0u, view_command_bytes, 2u, taken);
}

}

TEST(d3d12_session_device, a_vertex_buffer_view_in_an_argument_buffer_reaches_the_host_translated)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    if (!imports(*device12, wire) || !device12->translates_indirect_addresses()) {
        std::fprintf(stderr, "this vkd3d-proton translates no indirect addresses: nothing judged\n");
        backend.shut_down();
        return;
    }
    bool made = false;
    indirect_through_a_vertex_view(wire, upload_address, made);
    CHECK(made);
    bind_triangle(wire);
    const VertexBufferView emptied = {upload_address, 0u, sizeof(Vertex)};
    CHECK(av_d3d12_SetVertexBuffers12(wire, list, 0u, 1u, &emptied));
    CHECK(av_d3d12_ExecuteIndirect12(wire, list, signature, 1u, arguments, 0u, 0u, 0u));
    read_frame(wire);
    judge_triangle(wire);
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
}

TEST(d3d12_session_device, a_vertex_buffer_view_naming_no_buffer_draws_nothing_and_leaves_the_device_healthy)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    if (!imports(*device12, wire) || !device12->translates_indirect_addresses()) {
        backend.shut_down();
        return;
    }
    bool made = false;
    indirect_through_a_vertex_view(wire, 0x7ead00000000ull, made);
    CHECK(made);
    bind_triangle(wire);
    CHECK(av_d3d12_ExecuteIndirect12(wire, list, signature, 1u, arguments, 0u, 0u, 0u));
    read_frame(wire);
    CHECK_EQ(pixel(wire, 4u, size / 2u), 0xff0000ffu);
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    backend.shut_down();
}

TEST(d3d12_session_device, each_indirect_misuse_removes_a_healthy_device)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    for (const Misuse misuse : misuses) {
        av::D3dBackend backend(rig.log);
        av::SessionShares session;
        CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
        av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
        if (!imports(*device12, wire)) {
            backend.shut_down();
            return;
        }
        make_indirect(wire);
        std::uint32_t removed = 1u;
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, 0u);
        misuse(wire);
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, driver_internal_error);
        backend.shut_down();
    }
}

namespace {

constexpr std::uint32_t named_heap = 40u;

using HeapMisuse = void (*)(av::D3dLoopback &wire);

std::uint32_t answered = 0u;

const HeapMisuse heap_misuses[] = {
    [](av::D3dLoopback &wire) {
        static_cast<void>(av_d3d12_CreateHeap12(wire, named_heap, heap_of(heap_upload), 0u, heap_bytes, 0u, 0x1234u, 0u, &answered));
    },
    [](av::D3dLoopback &wire) {
        static_cast<void>(av_d3d12_CreateHeap12(wire, named_heap, heap_of(heap_readback), 0u, heap_bytes, 0u, 0u, 0u, &answered));
    },
    [](av::D3dLoopback &wire) {
        static_cast<void>(av_d3d12_CreateHeap12(wire, named_heap, heap_of(heap_readback), 0u, heap_bytes + 4096u, 0u,
                                    heaps.readback, 0u, &answered));
    },
    [](av::D3dLoopback &wire) {
        static_cast<void>(av_d3d12_CreateHeap12(wire, named_heap, heap_of(0u), 0u, heap_bytes, 0u, heaps.readback, 0u, &answered));
    },
    [](av::D3dLoopback &wire) {
        static_cast<void>(av_d3d12_CreateHeap12(wire, named_heap, heap_of(5u), 0u, heap_bytes, 0u, heaps.readback, 0u, &answered));
    },
    [](av::D3dLoopback &wire) {
        static_cast<void>(av_d3d12_CreateHeap12(wire, named_heap, heap_of(heap_readback), 0u, 0u, 0u, heaps.readback, 0u, &answered));
    },
    [](av::D3dLoopback &wire) {
        const std::uint64_t gone = wire.open_memory(upload_memory, heap_bytes);
        CHECK(gone != 0u);
        wire.close_memory(gone);
        static_cast<void>(av_d3d12_CreateHeap12(wire, named_heap, heap_of(heap_upload), 0u, heap_bytes, 0u, gone, 0u, &answered));
    },
};

}

TEST(d3d12_session_device, each_cpu_visible_heap_over_memory_it_cannot_have_removes_a_healthy_device)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    for (const HeapMisuse misuse : heap_misuses) {
        av::D3dBackend backend(rig.log);
        av::SessionShares session;
        CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
        av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
        if (!imports(*device12, wire)) {
            backend.shut_down();
            return;
        }
        make_frame(wire);
        std::uint32_t removed = 1u;
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, 0u);
        misuse(wire);
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, driver_internal_error);
        backend.shut_down();
    }
}

TEST(d3d12_session_device, a_heap_over_memory_vkd3d_cannot_open_answers_out_of_memory_and_keeps_the_device)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    alignas(4096) static std::uint8_t bytes[heap_bytes];
    av::LocalImport unexported(bytes, sizeof bytes, 99u);
    unexported.memory().bind(*source);
    std::uint64_t unexported_handle = 0u;
    av::ImportedBlob *taken = nullptr;
    CHECK_STATUS(rig.imports.take(99u, unexported.memory(), taken), av::Status::ok);
    CHECK(backend.adopt(unexported.memory(), av::BlobRole(), unexported_handle));
    CHECK_STATUS(rig.imports.name(*taken, unexported_handle), av::Status::ok);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    hresult = 1u;
    CHECK(av_d3d12_CreateHeap12(wire, named_heap, heap_of(heap_upload), 0u, heap_bytes, 0u, unexported_handle, 0u,
                                &hresult));
    CHECK_EQ(hresult, static_cast<std::uint32_t>(E_OUTOFMEMORY));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    backend.abandon(unexported.memory(), unexported_handle);
    CHECK(rig.imports.forget(99u) == &unexported.memory());
    backend.shut_down();
}

TEST(d3d12_session_device, a_heap_is_its_own_memory_and_outlives_the_guest_s_hold_on_it)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    if (!imports(*device12, wire)) {
        backend.shut_down();
        return;
    }
    make_frame(wire);
    const std::uint64_t memory = wire.open_memory(upload_memory, 2u * heap_bytes);
    CHECK(memory != 0u);
    CHECK(av_d3d12_CreateHeap12(wire, upload_heap, heap_of(heap_upload), 0u, heap_bytes, 0u, memory, 0u));
    CHECK(av_d3d12_CreatePlacedResource12(wire, vertices, upload_heap, 0u, buffer_of(256u), state_generic_read,
                                           ClearValue{}, upload_address));
    std::uint32_t words[64];
    for (std::uint32_t at = 0u; at < 64u; at++) words[at] = 0xa000u + at;
    std::memcpy(wire.memory(memory), words, sizeof words);
    wire.close_memory(memory);
    CHECK(wire.memory(memory) == nullptr);
    CHECK(av_d3d12_CopyBufferRegion12(wire, list, readback, 0u, vertices, 0u, sizeof words));
    CHECK(av_d3d12_CloseCommandList12(wire, list));
    const std::uint32_t lists[1] = {list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, queue, 1u, lists));
    std::uint32_t drained = 1u;
    CHECK(av_d3d12_Finish12(wire, &drained));
    CHECK_EQ(drained, 0u);
    CHECK_EQ(std::memcmp(wire.memory(heaps.readback), words, sizeof words), 0);
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d12_session_device, a_copy_that_reads_what_an_earlier_copy_of_the_list_wrote_to_the_same_buffer_reads_it)
{
    constexpr std::uint32_t copied_into = 600u, word_count = 256u;
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares session;
    const bool native = device12->exports_heaps() && std::getenv("AV_TEST_IMPORTED_HEAPS") == nullptr;
    const HostPlacedHeaps placement(native);
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12, nullptr, nullptr,
                             native ? source : nullptr));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    make_frame(wire, native);
    std::uint8_t       *written = nullptr;
    const std::uint64_t memory = native ? 0u : wire.open_memory(upload_memory, heap_bytes);
    if (native) {
        CHECK(place_heap(wire, upload_heap, heap_upload, written));
    } else {
        CHECK(memory != 0u);
        written = wire.memory(memory);
        CHECK(av_d3d12_CreateHeap12(wire, upload_heap, heap_of(heap_upload), 0u, heap_bytes, 0u, memory, 0u));
    }
    std::uint32_t words[word_count];
    for (std::uint32_t at = 0u; at < word_count; at++) words[at] = at * 2654435761u;
    std::memcpy(written, words, sizeof words);
    CHECK(av_d3d12_CreatePlacedResource12(wire, vertices, upload_heap, 0u, buffer_of(sizeof words), state_generic_read,
                                           ClearValue{}, upload_address));
    CHECK(av_d3d12_CreateCommittedResource12(wire, copied_into, heap_of(heap_default), 0u, buffer_of(sizeof words),
                                              state_copy_dest, ClearValue{}, upload_address + 0x100000ull));
    CHECK(av_d3d12_CopyBufferRegion12(wire, list, copied_into, 0u, vertices, 512u, 256u));
    CHECK(av_d3d12_CopyBufferRegion12(wire, list, copied_into, 256u, vertices, 0u, 128u));
    CHECK(av_d3d12_CopyBufferRegion12(wire, list, copied_into, 400u, vertices, 700u, 12u));
    CHECK(av_d3d12_CopyBufferRegion12(wire, list, copied_into, 512u, copied_into, 0u, 128u));
    CHECK(av_d3d12_CopyBufferRegion12(wire, list, readback, 0u, copied_into, 0u, 640u));
    CHECK(av_d3d12_CloseCommandList12(wire, list));
    const std::uint32_t lists[1] = {list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, queue, 1u, lists));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    const std::uint8_t *const read = native ? readback_native : wire.memory(heaps.readback);
    CHECK_EQ(std::memcmp(read, &words[128], 256u), 0);
    CHECK_EQ(std::memcmp(read + 256u, &words[0], 128u), 0);
    CHECK_EQ(std::memcmp(read + 400u, &words[175], 12u), 0);
    CHECK_EQ(std::memcmp(read + 512u, &words[128], 128u), 0);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d12_session_device, a_sampler_heap_past_what_the_host_runtime_reports_is_made_with_what_it_reports)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    constexpr std::uint32_t descriptors_sampler = 1u, shader_visible = 1u, past = 1000u;
    std::uint32_t made = 0u;
    {
        av::D3dBackend backend(rig.log);
        av::SessionShares session;
        CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
        av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
        std::uint32_t hresult = 1u;
        CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
        Caps12        caps = {};
        std::uint8_t  formats[4096] = {};
        std::uint64_t formats_size = 0u;
        CHECK(av_d3d12_QueryCaps12(wire, &hresult, &caps, formats, sizeof formats, &formats_size));
        made = caps.max_sampler_heap_size;
        backend.shut_down();
    }
    CHECK(made >= av::DescriptorHeapRules::runtime_fewest_samplers);
    const std::uint32_t reported = made + past;
    const std::uint32_t indices[2] = {made - 1u, made};
    for (const std::uint32_t index : indices) {
        av::D3dBackend backend(rig.log);
        av::SessionShares session;
        CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
        av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
        std::uint32_t hresult = 1u;
        CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
        CHECK(av_d3d12_CreateDescriptorHeap12(wire, rtv_heap, descriptors_sampler, reported, shader_visible));
        SamplerDesc sampler = {};
        sampler.filter = 0u;
        sampler.address_u = sampler.address_v = sampler.address_w = 1u;
        sampler.comparison = 1u;
        sampler.max_lod = 1000.0f;
        CHECK(av_d3d12_CreateSampler12(wire, DescriptorRef{rtv_heap, index}, sampler));
        std::uint32_t removed = 1u;
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, index < made ? 0u : driver_internal_error);
        backend.shut_down();
    }
}

TEST(d3d12_session_device, a_buffer_placed_inside_a_spanning_buffer_is_taken_and_a_misplaced_one_refused)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    constexpr std::uint64_t heap_size = 1u << 20u, piece = 64u * 1024u, base = 0x300000000ull;
    constexpr std::uint32_t heap = 1u, spanning = 2u, inner = 3u, misplaced = 4u;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    CHECK(av_d3d12_CreateHeap12(wire, heap, heap_of(heap_default), 0u, heap_size, piece, 0u, 0u));
    CHECK(av_d3d12_CreatePlacedResource12(wire, spanning, heap, 0u, buffer_of(heap_size), 0u, ClearValue{}, base));
    CHECK(av_d3d12_CreatePlacedResource12(wire, inner, heap, piece, buffer_of(piece), 0u, ClearValue{}, base + piece));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK(av_d3d12_CreatePlacedResource12(wire, misplaced, heap, 2u * piece, buffer_of(piece), 0u, ClearValue{},
                                           base + piece));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, driver_internal_error);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d12_session_device, buffers_placed_over_one_another_in_a_heap_alias_and_each_outlives_the_other)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    constexpr std::uint64_t heap_size = 1u << 20u, piece = 64u * 1024u, base = 0x300000000ull;
    constexpr std::uint32_t heap = 1u, outer = 2u, inner = 3u, straddling = 4u, smaller_first = 5u, larger_after = 6u;
    constexpr std::uint32_t views = 7u, descriptors_cbv_srv_uav = 0u;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    CHECK(av_d3d12_CreateDescriptorHeap12(wire, views, descriptors_cbv_srv_uav, 4u, 0u));
    CHECK(av_d3d12_CreateHeap12(wire, heap, heap_of(heap_default), 0u, heap_size, piece, 0u, 0u));
    CHECK(av_d3d12_CreatePlacedResource12(wire, outer, heap, 0u, buffer_of(2u * piece), 0u, ClearValue{}, base));
    CHECK(av_d3d12_CreatePlacedResource12(wire, inner, heap, 0u, buffer_of(256u), 0u, ClearValue{}, base));
    CHECK(av_d3d12_CreatePlacedResource12(wire, straddling, heap, piece, buffer_of(2u * piece), 0u, ClearValue{},
                                           base + piece));
    CHECK(av_d3d12_CreatePlacedResource12(wire, smaller_first, heap, 4u * piece, buffer_of(256u), 0u, ClearValue{},
                                           base + 4u * piece));
    CHECK(av_d3d12_CreatePlacedResource12(wire, larger_after, heap, 4u * piece, buffer_of(2u * piece), 0u,
                                           ClearValue{}, base + 4u * piece));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK(backend.invariants_hold());

    CHECK(av_d3d12_Destroy12(wire, outer));
    CHECK(av_d3d12_Destroy12(wire, smaller_first));
    CHECK(av_d3d12_CreateConstantBufferView12(wire, DescriptorRef{views, 0u}, base, 256u));
    CHECK(av_d3d12_CreateConstantBufferView12(wire, DescriptorRef{views, 1u}, base + 2u * piece, 256u));
    CHECK(av_d3d12_CreateConstantBufferView12(wire, DescriptorRef{views, 2u}, base + 5u * piece, 256u));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK(backend.invariants_hold());

    CHECK(av_d3d12_Destroy12(wire, inner));
    CHECK(av_d3d12_Destroy12(wire, straddling));
    CHECK(av_d3d12_Destroy12(wire, larger_after));
    CHECK(av_d3d12_Destroy12(wire, heap));
    CHECK(av_d3d12_CreateConstantBufferView12(wire, DescriptorRef{views, 3u}, base, 256u));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, driver_internal_error);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d12_session_device, a_view_of_a_buffer_placed_in_a_heap_window_holds_the_window_after_the_buffer_is_gone)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    constexpr std::uint64_t base = 0x400000000ull;
    constexpr std::uint32_t window = 1u, outer = 2u, inner = 3u, views = 4u, descriptors_cbv_srv_uav = 0u;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    const std::uint64_t memory = wire.open_memory(upload_memory, heap_bytes);
    CHECK(memory != 0u);
    CHECK(av_d3d12_CreateHeap12(wire, window, heap_of(heap_upload), 0u, heap_bytes, 0u, memory, 0u));
    CHECK(av_d3d12_CreateDescriptorHeap12(wire, views, descriptors_cbv_srv_uav, 1u, 0u));
    CHECK(av_d3d12_CreatePlacedResource12(wire, outer, window, 0u, buffer_of(heap_bytes), state_generic_read,
                                           ClearValue{}, base));
    CHECK(av_d3d12_CreatePlacedResource12(wire, inner, window, 0u, buffer_of(256u), state_generic_read,
                                           ClearValue{}, base));
    CHECK(av_d3d12_Destroy12(wire, outer));
    // The view's hold on the address goes through D3d12BlockHeaps::pin_window, the heap's, not the buffer's.
    CHECK(av_d3d12_CreateConstantBufferView12(wire, DescriptorRef{views, 0u}, base, 256u));
    CHECK(av_d3d12_Destroy12(wire, inner));
    CHECK(av_d3d12_Destroy12(wire, window));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK(backend.invariants_hold());
    CHECK(av_d3d12_Destroy12(wire, views));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK(backend.invariants_hold());
    wire.close_memory(memory);
    backend.shut_down();
}

TEST(d3d12_session_device, a_placed_resource_past_its_heap_of_a_denied_kind_or_an_id_in_use_is_refused)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    constexpr std::uint64_t heap_size = 1u << 20u, piece = 64u * 1024u, base = 0x300000000ull;
    constexpr std::uint32_t heap = 1u, first = 2u, deny_non_rt_ds_textures = 0x80u;
    ResourceDesc texture = {};
    texture.width = 64u;
    texture.dimension = dimension_texture2d;
    texture.height = 64u;
    texture.depth_or_array = 1u;
    texture.mip_levels = 1u;
    texture.format = format_b8g8r8a8;
    texture.sample_count = 1u;
    for (std::uint32_t refusal = 0u; refusal < 4u; refusal++) {
        av::D3dBackend backend(rig.log);
        av::SessionShares session;
        CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
        av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
        std::uint32_t hresult = 1u;
        CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
        CHECK(av_d3d12_CreateHeap12(wire, heap, heap_of(heap_default), refusal == 1u ? deny_non_rt_ds_textures : 0u,
                                    heap_size, piece, 0u, 0u));
        CHECK(av_d3d12_CreatePlacedResource12(wire, first, heap, 0u, buffer_of(piece), 0u, ClearValue{}, base));
        std::uint32_t removed = 1u;
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, 0u);
        if (refusal == 0u)
            CHECK(av_d3d12_CreatePlacedResource12(wire, 3u, heap, heap_size - piece, buffer_of(2u * piece), 0u,
                                                   ClearValue{}, base + heap_size - piece));
        else if (refusal == 1u)
            CHECK(av_d3d12_CreatePlacedResource12(wire, 3u, heap, piece, texture, 0u, ClearValue{}, 0u));
        else if (refusal == 2u)
            CHECK(av_d3d12_CreatePlacedResource12(wire, first, heap, piece, texture, 0u, ClearValue{}, 0u));
        else
            CHECK(av_d3d12_CreatePlacedResource12(wire, first, heap, piece, buffer_of(piece), 0u, ClearValue{},
                                                   base + piece));
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, driver_internal_error);
        CHECK(backend.invariants_hold());
        backend.shut_down();
    }
}

namespace {

constexpr std::uint32_t heap_flag_shared = 0x1u;
constexpr std::uint64_t shown_key = 0x5eed00000000d312ull;
constexpr std::uint32_t opaque_red = 0xffff0000u;
constexpr std::uint32_t opaque_green = 0xff00ff00u;

void make_shown(av::D3dLoopback &wire)
{
    make_frame(wire);
    ResourceDesc texture = {};
    texture.width = size;
    texture.dimension = dimension_texture2d;
    texture.height = size;
    texture.depth_or_array = 1u;
    texture.mip_levels = 1u;
    texture.format = format_b8g8r8a8;
    texture.sample_count = 1u;
    texture.flags = flag_render_target;
    CHECK(av_d3d12_CreateCommittedResource12(wire, shown, heap_of(heap_default), heap_flag_shared, texture,
                                              state_render_target, ClearValue{}, 0u));
    CHECK(av_d3d12_CreateDescriptorHeap12(wire, shown_rtv, descriptors_rtv, 1u, 0u));
    ViewDesc view = {};
    view.resource = shown;
    CHECK(av_d3d12_CreateRenderTargetView12(wire, DescriptorRef{shown_rtv, 0u}, 0u, view));
    CHECK(av_d3d12_ShareResource12(wire, shown, shown_key));
}

void draw_cleared(av::D3dLoopback &wire, Float4 colour)
{
    CHECK(av_d3d12_ClearRenderTargetView12(wire, list, DescriptorRef{shown_rtv, 0u}, colour, 0u, nullptr));
    CHECK(av_d3d12_CloseCommandList12(wire, list));
    const std::uint32_t lists[1] = {list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, queue, 1u, lists));
    CHECK(av_d3d12_ResetCommandAllocator12(wire, allocator));
    CHECK(av_d3d12_ResetCommandList12(wire, list, allocator, 0u));
}

void present_cleared(av::D3dLoopback &wire, Float4 colour, std::uint32_t point)
{
    CHECK(av_d3d12_ClearRenderTargetView12(wire, list, DescriptorRef{shown_rtv, 0u}, colour, 0u, nullptr));
    CHECK(av_d3d12_CloseCommandList12(wire, list));
    const std::uint32_t lists[1] = {list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, queue, 1u, lists));
    CHECK(av_d3d12_PresentResource12(wire, queue, shown, point));
    CHECK(av_d3d12_ResetCommandAllocator12(wire, allocator));
    CHECK(av_d3d12_ResetCommandList12(wire, list, allocator, 0u));
}

bool frame_everywhere(const AvFrameView &view, std::uint32_t expected)
{
    for (std::uint32_t y = 0u; y < view.height; y++)
        for (std::uint32_t x = 0u; x < view.width; x++) {
            std::uint32_t value = 0u;
            std::memcpy(&value, view.pixels + y * view.row_pitch + x * 4u, sizeof value);
            if (value != expected) return false;
        }
    return view.width == size && view.height == size;
}

bool shown_everywhere(av::D3d11HostDevice &device11, std::uint32_t expected)
{
    std::uint32_t pixels[size * size] = {};
    if (!device11.read_image(1u, shown_key, pixels, row_pitch, size, size)) return false;
    for (const std::uint32_t value : pixels)
        if (value != expected) return false;
    return true;
}

// Whether the host's Direct3D 12 device exports a fence, the timeline a present hands DXVK: vkd3d-proton shares a
// fence only where the Vulkan driver exports timeline semaphores.
bool exports_fences(av::D3d12HostDevice &device12)
{
    ID3D12Fence *fence = nullptr;
    if (FAILED(device12.device()->CreateFence(0u, D3D12_FENCE_FLAG_SHARED, __uuidof(ID3D12Fence),
                                              reinterpret_cast<void **>(&fence))))
        return false;
    av::SharedPayload timeline;
    const bool exported = device12.export_fence(fence, timeline);
    fence->Release();
    return exported;
}

// Without a fence to export no present can be shown: the present is refused and removes the device.
bool shows_presents(av::D3d12HostDevice &device12, av::D3dLoopback &wire)
{
    if (exports_fences(device12)) return true;
    std::fprintf(stderr, "the host's Direct3D 12 device exports no fence: a present is judged to remove the device\n");
    CHECK(av_d3d12_ClearRenderTargetView12(wire, list, DescriptorRef{shown_rtv, 0u}, Float4{{1.0f, 0.0f, 0.0f, 1.0f}}, 0u,
                                           nullptr));
    CHECK(av_d3d12_CloseCommandList12(wire, list));
    const std::uint32_t lists[1] = {list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, queue, 1u, lists));
    CHECK(av_d3d12_PresentResource12(wire, queue, shown, 1u));
    std::uint32_t removed = 0u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, driver_internal_error);
    return false;
}

using ShowMisuse = void (*)(av::D3dLoopback &);

const ShowMisuse show_misuses[] = {
    [](av::D3dLoopback &wire) { CHECK(av_d3d12_ShareResource12(wire, target, shown_key + 1u)); },
    [](av::D3dLoopback &wire) { CHECK(av_d3d12_ShareResource12(wire, shown, 0u)); },
    [](av::D3dLoopback &wire) { CHECK(av_d3d12_ShareResource12(wire, 99u, shown_key + 1u)); },
    [](av::D3dLoopback &wire) { CHECK(av_d3d12_ShareResource12(wire, shown, shown_key)); },
    [](av::D3dLoopback &wire) { CHECK(av_d3d12_PresentResource12(wire, 99u, shown, 1u)); },
    [](av::D3dLoopback &wire) { CHECK(av_d3d12_PresentResource12(wire, queue, 99u, 1u)); },
};

}

TEST(d3d12_session_device, a_shared_buffer_drawn_on_d3d12_is_what_d3d11_reads_under_its_key)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    if (!imports(*device12, wire)) {
        backend.shut_down();
        return;
    }
    make_shown(wire);
    if (!shows_presents(*device12, wire)) {
        backend.shut_down();
        shares->release(1u, shown_key);
        device11->retire_shares();
        return;
    }
    present_cleared(wire, Float4{{1.0f, 0.0f, 0.0f, 1.0f}}, 1u);
    CHECK(shown_everywhere(*device11, opaque_red));
    present_cleared(wire, Float4{{0.0f, 1.0f, 0.0f, 1.0f}}, 2u);
    CHECK(shown_everywhere(*device11, opaque_green));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
    shares->release(1u, shown_key);
    device11->retire_shares();
    CHECK(!shown_everywhere(*device11, opaque_green));
}

TEST(d3d12_session_device, a_buffer_a_blt_read_is_staged_at_each_present_in_its_queue_s_order)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::HostHeap       surfaces_heap;
    av::SharedSurfaces surfaces(surfaces_heap);
    av::D3dBackend     backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12, &surfaces));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    if (!imports(*device12, wire)) {
        backend.shut_down();
        return;
    }
    make_shown(wire);
    if (!shows_presents(*device12, wire)) {
        backend.shut_down();
        surfaces.release(0u);
        shares->release(1u, shown_key);
        device11->retire_shares();
        return;
    }
    present_cleared(wire, Float4{{1.0f, 0.0f, 0.0f, 1.0f}}, 1u);
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    AvFrameView view = {};
    CHECK(!surfaces.map(av::SurfacePoint(shown_key, 1u), 1000u, view));
    present_cleared(wire, Float4{{0.0f, 1.0f, 0.0f, 1.0f}}, 2u);
    draw_cleared(wire, Float4{{0.0f, 0.0f, 1.0f, 1.0f}});
    CHECK(surfaces.map(av::SurfacePoint(shown_key, 2u), 1000u, view));
    CHECK(frame_everywhere(view, opaque_green));
    surfaces.unmap(av::SurfacePoint(shown_key, 2u));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(surfaces.invariants_hold());
    backend.shut_down();
    surfaces.release(0u);
    shares->release(1u, shown_key);
    device11->retire_shares();
}

TEST(d3d12_session_device, a_heap_and_a_committed_buffer_shared_in_one_session_open_in_another_under_their_key)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::D3dBackend other(rig.log);
    av::SessionShares session;
    av::SessionShares twin;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    CHECK(other.initialize(*shared_as(twin, shares, other), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    av::D3dLoopback second(other, rig.imports, source, region_bytes, lent_bytes);
    if (!imports(*device12, wire) || !imports(*device12, second)) {
        backend.shut_down();
        other.shut_down();
        return;
    }
    constexpr std::uint64_t key_buffer = 0x5eed00000000b0f0ull;
    constexpr std::uint64_t key_heap = 0x5eed00000000b0f1ull;
    constexpr std::uint32_t shared_buffer = 40u;
    constexpr std::uint32_t shared_heap = 41u;
    constexpr std::uint32_t opened_buffer = 50u;
    constexpr std::uint32_t opened_heap = 51u;
    constexpr std::uint64_t bytes = 65536u;
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(second, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    ResourceDesc desc = {};
    desc.width = bytes;
    desc.dimension = dimension_buffer;
    desc.height = 1u;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.sample_count = 1u;
    desc.layout = 1u;
    hresult = 1u;
    CHECK(av_d3d12_CreateCommittedResource12(wire, shared_buffer, heap_of(heap_default), heap_flag_shared, desc,
                                              state_copy_dest, ClearValue{}, 0x700000000ull, &hresult));
    CHECK_EQ(hresult, 0u);
    hresult = 1u;
    CHECK(av_d3d12_CreateHeap12(wire, shared_heap, heap_of(heap_default), heap_flag_shared, bytes, 65536u, 0u, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d12_ShareObject12(wire, shared_buffer, key_buffer));
    CHECK(av_d3d12_ShareObject12(wire, shared_heap, key_heap));
    std::uint32_t kind = 9u, dimension = 0u, height = 0u, depth = 0u, mips = 0u, format = 0u, samples = 0u, flags = 0u;
    std::uint64_t opened_width = 0u, opened_size = 0u;
    CHECK(av_d3d12_OpenObject12(second, opened_buffer, key_buffer, 0x800000000ull, &kind, &dimension, &height, &depth,
                                &mips, &format, &samples, &flags, &opened_width, &opened_size));
    CHECK_EQ(kind, 1u);
    CHECK_EQ(dimension, dimension_buffer);
    CHECK_EQ(opened_width, bytes);
    CHECK(av_d3d12_OpenObject12(second, opened_heap, key_heap, 0u, &kind, &dimension, &height, &depth, &mips, &format,
                                &samples, &flags, &opened_width, &opened_size));
    CHECK_EQ(kind, 2u);
    CHECK_EQ(opened_size, bytes);
    CHECK(av_d3d12_OpenObject12(second, 60u, key_heap + 7u, 0u, &kind, &dimension, &height, &depth, &mips, &format,
                                &samples, &flags, &opened_width, &opened_size));
    CHECK_EQ(kind, 0u);
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(second, &removed));
    CHECK_EQ(removed, 0u);
    other.shut_down();
    backend.shut_down();
    shares->release(1u, key_buffer);
    shares->release(1u, key_heap);
    device11->retire_shares();
}

// A program that exits without releasing anything: its session ends holding committed buffers it shared under
// their kernel keys, and the kernel then lets go of each key.
TEST(d3d12_session_device, buffers_a_session_never_destroyed_give_their_memory_back_once_it_ended_and_their_shares_are_released)
{
    constexpr std::uint32_t count = 4u;
    constexpr std::uint64_t bytes = 64ull << 20u;
    constexpr std::uint64_t first_key = 0x5100u;
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    std::uint32_t index = 0u;
    while (index < apis.gpu_count() && apis.d3d12_device(index) != device12) index++;
    av::VramLedger *const vram = apis.vram_ledger(index);
    if (vram == nullptr) return;
    av::HostRamLedger *const host = apis.host_ram_ledger();
    std::uint64_t held_before = 0u;
    for (std::uint32_t round = 0u; round < 2u; round++) {
        av::D3dBackend backend(rig.log);
        av::SessionShares session;
        CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
        av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
        std::uint32_t hresult = 1u;
        CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
        CHECK_EQ(hresult, 0u);
        std::uint32_t settled = 1u;
        CHECK(av_d3d12_Finish12(wire, &settled));
        if (round == 0u) held_before = vram->used() + host->used();
        ResourceDesc desc = {};
        desc.width = bytes;
        desc.dimension = dimension_buffer;
        desc.height = 1u;
        desc.depth_or_array = 1u;
        desc.mip_levels = 1u;
        desc.sample_count = 1u;
        desc.layout = 1u;
        for (std::uint32_t at = 0u; at < count; at++) {
            CHECK(av_d3d12_CreateCommittedResourceAsync12(wire, 0x600u + at, heap_of(heap_default), 0u, desc,
                                                           state_copy_dest, ClearValue{},
                                                           0x700000000ull + at * bytes));
            CHECK(av_d3d12_ShareObject12(wire, 0x600u + at, first_key + at));
        }
        std::uint32_t removed = 1u;
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, 0u);
        CHECK(vram->used() + host->used() >= held_before + count * bytes);
        backend.shut_down();
        for (std::uint32_t at = 0u; at < count; at++) shares->release(1u, first_key + at);
        device11->retire_shares();
        std::fprintf(stderr, "round %u: held %llu MiB before, %llu MiB after the session ended\n", round,
                     static_cast<unsigned long long>(held_before >> 20u),
                     static_cast<unsigned long long>((vram->used() + host->used()) >> 20u));
        CHECK(vram->used() + host->used() < held_before + bytes);
    }
}

// An application evicts what it does not need now to make room for what it does: on a GPU whose driver pages
// device memory out, the evicted buffers leave the video memory count, cost the host's memory nothing while they
// still fit beside what is in use, come back when made resident, and are refused that when no video memory is left.
TEST(d3d12_session_device, evicted_buffers_leave_the_video_memory_count_until_they_are_made_resident_again)
{
    constexpr std::uint32_t count = 4u;
    constexpr std::uint64_t bytes = 64ull << 20u;
    constexpr std::uint64_t slack = 8ull << 20u;
    constexpr std::uint32_t out_of_memory = 0x8007000Eu;
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    std::uint32_t index = 0u;
    while (index < apis.gpu_count() && apis.d3d12_device(index) != device12) index++;
    av::VramLedger *const vram = apis.vram_ledger(index);
    if (vram == nullptr) return;
    av::HostRamLedger *const host = apis.host_ram_ledger();
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    ResourceDesc desc = {};
    desc.width = bytes;
    desc.dimension = dimension_buffer;
    desc.height = 1u;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.sample_count = 1u;
    desc.layout = 1u;
    for (std::uint32_t at = 0u; at < count; at++)
        CHECK(av_d3d12_CreateCommittedResourceAsync12(wire, 0x600u + at, heap_of(heap_default), 0u, desc,
                                                       state_copy_dest, ClearValue{}, 0x700000000ull + at * bytes));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    const std::uint64_t video = vram->used();
    const std::uint64_t system = host->used();
    std::uint32_t       evicted = 1u;
    for (std::uint32_t at = 0u; at < count; at++) CHECK(av_d3d12_Evict12(wire, 0x600u + at, &evicted));
    CHECK(av_d3d12_Evict12(wire, 0x7FFu, &evicted));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    std::fprintf(stderr, "video memory %llu MiB, %llu MiB once evicted, %llu MiB evicted; host memory %llu MiB, %llu MiB\n",
                 static_cast<unsigned long long>(video >> 20u), static_cast<unsigned long long>(vram->used() >> 20u),
                 static_cast<unsigned long long>(vram->paged() >> 20u),
                 static_cast<unsigned long long>(system >> 20u), static_cast<unsigned long long>(host->used() >> 20u));
    CHECK(vram->used() + count * bytes <= video + slack);
    CHECK(vram->paged() >= count * bytes);
    if (!vram->shares_host_ram()) CHECK_EQ(vram->spilled(), 0u);
    CHECK(host->used() <= system + slack);
    for (std::uint32_t at = 0u; at < count; at++) {
        hresult = 1u;
        CHECK(av_d3d12_MakeResident12(wire, 0x600u + at, &hresult));
        CHECK_EQ(hresult, 0u);
    }
    CHECK(vram->used() + slack >= video);
    CHECK_EQ(vram->paged(), 0u);
    hresult = 1u;
    CHECK(av_d3d12_MakeResident12(wire, 0x7FFu, &hresult));
    CHECK_EQ(hresult, 0u);

    CHECK(av_d3d12_Evict12(wire, 0x600u, &evicted));
    CHECK(av_d3d12_Finish12(wire, &removed));
    const std::uint64_t room = vram->free_bytes() > bytes / 2u ? vram->free_bytes() - bytes / 2u : 0u;
    CHECK(room != 0u && vram->take(room));
    hresult = 0u;
    CHECK(av_d3d12_MakeResident12(wire, 0x600u, &hresult));
    CHECK_EQ(hresult, out_of_memory);
    vram->give(room);
    hresult = 1u;
    CHECK(av_d3d12_MakeResident12(wire, 0x600u, &hresult));
    CHECK_EQ(hresult, 0u);

    // A committed resource the guest makes as a heap with a resource placed in it is evicted by its heap.
    std::uint64_t placed = 0u;
    hresult = 1u;
    CHECK(av_d3d12_CreateHeap12(wire, 0x680u, heap_of(heap_default), 0u, bytes, 0u, 0u, 0u, &hresult, &placed));
    CHECK_EQ(hresult, 0u);
    const std::uint64_t with_heap = vram->used();
    CHECK(av_d3d12_Evict12(wire, 0x680u, &evicted));
    CHECK(av_d3d12_Finish12(wire, &removed));
    std::fprintf(stderr, "a heap: %llu MiB with it, %llu MiB once evicted, %llu MiB evicted\n",
                 static_cast<unsigned long long>(with_heap >> 20u), static_cast<unsigned long long>(vram->used() >> 20u),
                 static_cast<unsigned long long>(vram->paged() >> 20u));
    CHECK(vram->used() + bytes <= with_heap + slack);
    CHECK(av_d3d12_Destroy12(wire, 0x680u));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(vram->paged(), 0u);

    CHECK(av_d3d12_Evict12(wire, 0x601u, &evicted));
    CHECK(av_d3d12_Destroy12(wire, 0x601u));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    backend.shut_down();
    device11->retire_shares();
    CHECK(vram->used() + count * bytes <= video + slack);
    CHECK_EQ(vram->paged(), 0u);
    CHECK_EQ(vram->spilled(), 0u);
    CHECK(host->used() <= system + slack);
}

// What the guest sends when a program opens its own shared heap on the device that made it: the heap itself under
// a second id, a buffer over all of it as the runtime's name for it, and placed buffers at the opened heap's own
// addresses. A buffer made right after the opened heap's range must not meet it.
TEST(d3d12_session_device, a_shared_heap_opened_again_in_its_own_session_takes_placed_buffers_at_its_second_address)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    constexpr std::uint64_t key_heap = 0x5eed00000000b0f5ull;
    constexpr std::uint32_t made_heap = 70u, made_span = 71u, opened_heap = 72u, opened_span = 73u, writer = 74u,
                            reader = 75u, after = 76u;
    constexpr std::uint64_t heap_size = 1048576u, at = 65536u, bytes = 262144u;
    constexpr std::uint64_t made_address = 0x100100000ull, opened_address = 0x100200000ull;
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    hresult = 1u;
    CHECK(av_d3d12_CreateHeap12(wire, made_heap, heap_of(heap_default), heap_flag_shared, heap_size, 65536u, 0u, 0u,
                                &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d12_CreatePlacedResource12(wire, made_span, made_heap, 0u, buffer_of(heap_size), state_copy_dest,
                                          ClearValue{}, made_address));
    CHECK(av_d3d12_ShareObject12(wire, made_heap, key_heap));
    std::uint32_t kind = 9u, dimension = 0u, height = 0u, depth = 0u, mips = 0u, format = 0u, samples = 0u, flags = 0u;
    std::uint64_t opened_width = 0u, opened_size = 0u;
    CHECK(av_d3d12_OpenObject12(wire, opened_heap, key_heap, opened_address, &kind, &dimension, &height, &depth, &mips,
                                &format, &samples, &flags, &opened_width, &opened_size));
    CHECK_EQ(kind, 2u);
    CHECK_EQ(opened_size, heap_size);
    CHECK(av_d3d12_CreatePlacedResource12(wire, opened_span, opened_heap, 0u, buffer_of(heap_size), state_copy_dest,
                                          ClearValue{}, opened_address));
    CHECK(av_d3d12_CreatePlacedResource12(wire, writer, made_heap, at, buffer_of(bytes), state_copy_dest, ClearValue{},
                                          made_address + at));
    CHECK(av_d3d12_CreatePlacedResource12(wire, reader, opened_heap, at, buffer_of(bytes), state_copy_dest,
                                          ClearValue{}, opened_address + at));
    hresult = 1u;
    CHECK(av_d3d12_CreateCommittedResource12(wire, after, heap_of(heap_default), 0u, buffer_of(bytes), state_copy_dest,
                                              ClearValue{}, opened_address + heap_size, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d12_Destroy12(wire, reader));
    CHECK(av_d3d12_Destroy12(wire, opened_span));
    CHECK(av_d3d12_Destroy12(wire, opened_heap));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK_EQ(rig.sink.holding("kept nowhere"), 0u);
    backend.shut_down();
    shares->release(1u, key_heap);
    device11->retire_shares();
}

TEST(d3d12_session_device, a_texture_direct3d11_shares_opens_in_direct3d12_over_the_same_memory)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend    producer(rig.log);
    av::D3dBackend    consumer(rig.log);
    av::SessionShares produced;
    av::SessionShares consumed;
    CHECK(producer.initialize(*shared_as(produced, shares, producer), rig.imports, device11, device12));
    CHECK(consumer.initialize(*shared_as(consumed, shares, consumer), rig.imports, device11, device12));
    av::D3dLoopback eleven(producer, rig.imports, source, region_bytes, lent_bytes);
    av::D3dLoopback twelve(consumer, rig.imports, source, region_bytes, lent_bytes);
    if (!imports(*device12, twelve)) {
        producer.shut_down();
        consumer.shut_down();
        return;
    }
    constexpr std::uint64_t key = 0x5eed0000000011d2ull;
    constexpr std::uint32_t texture11 = 70u;
    constexpr std::uint32_t opened = 71u;
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av::d3dproto::av_d3d_CreateDevice11(eleven, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    av::d3dproto::ResourceDesc shared = {};
    shared.dimension = dimension_texture2d;
    shared.width = size;
    shared.height = size;
    shared.depth_or_array = 1u;
    shared.mip_levels = 1u;
    shared.format = format_b8g8r8a8;
    shared.sample_count = 1u;
    shared.bind_flags = 0x8u | 0x20u;
    shared.misc_flags = 0x2u;
    CHECK(av::d3dproto::av_d3d_CreateResource(eleven, texture11, shared, key, 0u, 0u));
    static std::uint32_t pattern[size * size];
    for (std::uint32_t at = 0u; at < size * size; at++) pattern[at] = 0xff000000u | (at * 2654435761u >> 8u);
    const av::d3dproto::Box whole = {0u, 0u, 0u, size, size, 1u};
    CHECK(av::d3dproto::av_d3d_UpdateSubresource(eleven, texture11, 0u, 1u, whole, row_pitch, 0u, 0u, pattern,
                                                 sizeof pattern));
    CHECK(av::d3dproto::av_d3d_Finish11(eleven, &hresult));
    CHECK_EQ(hresult, 0u);
    producer.end_batch();
    std::uint64_t marked = 0u, reached = 0u;
    for (std::uint32_t polls = 0u; polls < 5000u; polls++) {
        static_cast<void>(producer.poll());
        producer.gpu_progress(marked, reached);
        if (reached >= marked) break;
        usleep(1000u);
    }
    CHECK(reached >= marked);

    make_frame(twelve);
    std::uint32_t kind = 9u, dimension = 0u, height = 0u, depth = 0u, mips = 0u, format = 0u, samples = 0u, flags = 0u;
    std::uint64_t width = 0u, bytes = 0u;
    CHECK(av_d3d12_OpenObject12(twelve, opened, key, 0u, &kind, &dimension, &height, &depth, &mips, &format, &samples,
                                &flags, &width, &bytes));
    CHECK_EQ(kind, 1u);
    CHECK_EQ(dimension, dimension_texture2d);
    CHECK_EQ(width, std::uint64_t{size});
    CHECK_EQ(height, size);
    CHECK_EQ(format, format_b8g8r8a8);
    CHECK((flags & flag_render_target) != 0u);
    const Barrier to_copy = {0u, 0u, opened, 0xffffffffu, 0u, state_copy_source, 0u, 0u};
    CHECK(av_d3d12_ResourceBarrier12(twelve, list, 1u, &to_copy));
    CopyLocation into = {};
    into.resource = readback;
    into.type = 1u;
    into.format = format_b8g8r8a8;
    into.width = size;
    into.height = size;
    into.depth = 1u;
    into.row_pitch = row_pitch;
    CopyLocation from = {};
    from.resource = opened;
    CHECK(av_d3d12_CopyTextureRegion12(twelve, list, into, 0u, 0u, 0u, from, 0u, Box{}));
    CHECK(av_d3d12_CloseCommandList12(twelve, list));
    const std::uint32_t lists[1] = {list};
    CHECK(av_d3d12_ExecuteCommandLists12(twelve, queue, 1u, lists));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(twelve, &removed));
    CHECK_EQ(removed, 0u);
    std::uint32_t wrong = 0u;
    for (std::uint32_t y = 0u; y < size; y++)
        for (std::uint32_t x = 0u; x < size; x++)
            if (pixel(twelve, x, y) != pattern[y * size + x]) wrong++;
    CHECK_EQ(wrong, 0u);
    CHECK_EQ(twelve.refused(), 0u);
    CHECK(av_d3d12_OpenObject12(twelve, opened + 1u, key, 0u, &kind, &dimension, &height, &depth, &mips, &format,
                                &samples, &flags, &width, &bytes));
    CHECK_EQ(kind, 1u);
    CHECK(av_d3d12_Finish12(twelve, &removed));
    CHECK_EQ(removed, 0u);
    consumer.shut_down();
    producer.shut_down();
    shares->release(1u, key);
    device11->retire_shares();
}

TEST(d3d12_session_device, rows_another_adapter_lends_become_an_image_whose_copies_land_in_the_lent_pages)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    make_frame(wire);
    constexpr std::uint32_t lent_image = 80u;
    constexpr std::uint32_t lent_pitch = 512u;
    const std::uint64_t     lent = wire.open_memory(readback_memory, std::uint64_t{lent_pitch} * size);
    CHECK(lent != 0u);
    std::memset(wire.memory(lent), 0xcd, std::size_t{lent_pitch} * size);
    ResourceDesc desc = {};
    desc.dimension = dimension_texture2d;
    desc.width = size;
    desc.height = size;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.format = format_b8g8r8a8;
    desc.sample_count = 1u;
    desc.layout = layout_row_major;
    desc.flags = flag_render_target;
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_AdoptLentImage12(wire, lent_image, lent, desc, lent_pitch, &hresult));
    CHECK_EQ(hresult, 0u);
    std::uint32_t refused = 1u;
    CHECK(av_d3d12_AdoptLentImage12(wire, lent_image + 1u, lent, desc, size * 2u, &refused));
    CHECK_EQ(refused, 0x80070057u);
    CHECK(av_d3d12_ClearRenderTargetView12(wire, list, DescriptorRef{rtv_heap, 0u}, Float4{{0.0f, 0.0f, 1.0f, 1.0f}},
                                            0u, nullptr));
    const Barrier into_copy[2] = {{0u, 0u, target, 0xffffffffu, state_render_target, state_copy_source, 0u, 0u},
                                  {0u, 0u, lent_image, 0xffffffffu, 0u, state_copy_dest, 0u, 0u}};
    CHECK(av_d3d12_ResourceBarrier12(wire, list, 2u, into_copy));
    CHECK(av_d3d12_CopyResource12(wire, list, lent_image, target));
    CHECK(av_d3d12_CloseCommandList12(wire, list));
    const std::uint32_t lists[1] = {list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, queue, 1u, lists));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    std::uint32_t wrong = 0u;
    for (std::uint32_t y = 0u; y < size; y++)
        for (std::uint32_t x = 0u; x < size; x++) {
            std::uint32_t value = 0u;
            std::memcpy(&value, wire.memory(lent, std::uint64_t{y} * lent_pitch + x * 4u), sizeof value);
            if (value != 0xff0000ffu) wrong++;
        }
    CHECK_EQ(wrong, 0u);
    std::uint32_t tail = 0u;
    std::memcpy(&tail, wire.memory(lent, size * 4u), sizeof tail);
    CHECK_EQ(tail, 0xcdcdcdcdu);
    CHECK(av_d3d12_CreateCommittedResource12(wire, 81u, heap_of(heap_default), 0u, buffer_of(heap_bytes),
                                              state_copy_dest, ClearValue{}, 0x900000000ull));
    CHECK(av_d3d12_Destroy12(wire, lent_image));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    wire.close_memory(lent);
    backend.shut_down();
}

TEST(d3d12_session_device, a_copy_queue_moves_and_fills_rows_another_adapter_lends_by_layout_barrier_and_copy)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    make_frame(wire);
    constexpr std::uint32_t list_copy = 3u;
    constexpr std::uint32_t copy_queue = 90u;
    constexpr std::uint32_t copy_allocator = 91u;
    constexpr std::uint32_t copy_list = 92u;
    constexpr std::uint32_t pixels = 93u;
    constexpr std::uint32_t lent_image = 94u;
    constexpr std::uint32_t lent_pitch = 512u;
    constexpr std::uint32_t sync_copy = 0x200u;
    constexpr std::uint32_t access_copy_dest = 0x400u;
    constexpr std::uint32_t access_none = 0x80000000u;
    constexpr std::uint32_t layout_common = 0u;
    constexpr std::uint32_t green = 0xff00ff00u;
    heaps.upload = wire.open_memory(upload_memory, heap_bytes);
    CHECK(heaps.upload != 0u);
    CHECK(av_d3d12_CreateHeap12(wire, upload_heap, heap_of(heap_upload), 0u, heap_bytes, 0u, heaps.upload, 0u));
    for (std::uint32_t at = 0u; at < size * size; at++) std::memcpy(wire.memory(heaps.upload, at * 4u), &green, 4u);
    CHECK(av_d3d12_CreatePlacedResource12(wire, pixels, upload_heap, 0u, buffer_of(row_pitch * size),
                                           state_generic_read, ClearValue{}, upload_address));
    const std::uint64_t lent = wire.open_memory(readback_memory, std::uint64_t{lent_pitch} * size);
    CHECK(lent != 0u);
    std::memset(wire.memory(lent), 0xcd, std::size_t{lent_pitch} * size);
    ResourceDesc desc = {};
    desc.dimension = dimension_texture2d;
    desc.width = size;
    desc.height = size;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.format = format_b8g8r8a8;
    desc.sample_count = 1u;
    desc.layout = layout_row_major;
    desc.flags = flag_render_target;
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_AdoptLentImage12(wire, lent_image, lent, desc, lent_pitch, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d12_CreateCommandQueue12(wire, copy_queue, list_copy, 0u, 0u));
    CHECK(av_d3d12_CreateCommandAllocator12(wire, copy_allocator, list_copy));
    CHECK(av_d3d12_CreateCommandList12(wire, copy_list, copy_allocator, list_copy, 0u));
    LayoutBarrier into = {};
    into.type = 1u;
    into.sync_before = 0u;
    into.sync_after = sync_copy;
    into.access_before = access_none;
    into.access_after = access_copy_dest;
    into.layout_before = layout_common;
    into.layout_after = layout_common;
    into.resource = lent_image;
    into.mip_count = 1u;
    into.slice_count = 1u;
    into.plane_count = 1u;
    CHECK(av_d3d12_Barrier12(wire, copy_list, 1u, &into));
    CopyLocation to = {};
    to.resource = lent_image;
    CopyLocation from = {};
    from.resource = pixels;
    from.type = 1u;
    from.format = format_b8g8r8a8;
    from.width = size;
    from.height = size;
    from.depth = 1u;
    from.row_pitch = row_pitch;
    CHECK(av_d3d12_CopyTextureRegion12(wire, copy_list, to, 0u, 0u, 0u, from, 0u, Box{}));
    CHECK(av_d3d12_CloseCommandList12(wire, copy_list));
    const std::uint32_t lists[1] = {copy_list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, copy_queue, 1u, lists));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    std::uint32_t wrong = 0u;
    for (std::uint32_t y = 0u; y < size; y++)
        for (std::uint32_t x = 0u; x < size; x++) {
            std::uint32_t value = 0u;
            std::memcpy(&value, wire.memory(lent, std::uint64_t{y} * lent_pitch + x * 4u), sizeof value);
            if (value != green) wrong++;
        }
    CHECK_EQ(wrong, 0u);
    CHECK(av_d3d12_Destroy12(wire, lent_image));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    wire.close_memory(lent);
    backend.shut_down();
}

namespace {

enum class Holder : std::uint32_t { committed, placed, lent, guest_pages };

constexpr std::uint32_t queue_types[] = {0u, 2u, 3u};
constexpr Holder        holders[] = {Holder::committed, Holder::placed, Holder::lent, Holder::guest_pages};

LayoutBarrier copy_barrier(std::uint32_t resource, std::uint32_t sync_before, std::uint32_t access_before,
                           std::uint32_t access_after)
{
    constexpr std::uint32_t sync_copy = 0x200u;
    LayoutBarrier barrier = {};
    barrier.type = 1u;
    barrier.sync_before = sync_before;
    barrier.sync_after = sync_copy;
    barrier.access_before = access_before;
    barrier.access_after = access_after;
    barrier.resource = resource;
    barrier.mip_count = 1u;
    barrier.slice_count = 1u;
    barrier.plane_count = 1u;
    return barrier;
}

ResourceDesc texture_of(bool row_major)
{
    ResourceDesc desc = {};
    desc.dimension = dimension_texture2d;
    desc.width = size;
    desc.height = size;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.format = format_b8g8r8a8;
    desc.sample_count = 1u;
    desc.layout = row_major ? layout_row_major : 0u;
    desc.flags = flag_render_target;
    return desc;
}

CopyLocation rows_in(std::uint32_t buffer)
{
    CopyLocation rows = {};
    rows.resource = buffer;
    rows.type = 1u;
    rows.format = format_b8g8r8a8;
    rows.width = size;
    rows.height = size;
    rows.depth = 1u;
    rows.row_pitch = row_pitch;
    return rows;
}

bool make_holder(av::D3dLoopback &wire, Holder holder, std::uint32_t id, std::uint64_t &lent)
{
    std::uint32_t hresult = 1u;
    std::uint64_t placed = 0u;
    switch (holder) {
    case Holder::committed:
        return av_d3d12_CreateCommittedResource12(wire, id, heap_of(heap_default), 0u, texture_of(false), 0u,
                                                   ClearValue{}, 0u, &hresult) &&
               hresult == 0u;
    case Holder::placed:
        return av_d3d12_CreateHeap12(wire, id + 1u, heap_of(heap_default), 0u, heap_bytes, 0u, 0u, 0u, &hresult,
                                     &placed) &&
               hresult == 0u &&
               av_d3d12_CreatePlacedResource12(wire, id, id + 1u, 0u, texture_of(false), 0u, ClearValue{}, 0u);
    case Holder::lent:
        lent = wire.open_memory(readback_memory, std::uint64_t{row_pitch} * size);
        return lent != 0u && av_d3d12_AdoptLentImage12(wire, id, lent, texture_of(true), row_pitch, &hresult) &&
               hresult == 0u;
    case Holder::guest_pages:
        lent = wire.open_memory(readback_memory, heap_bytes);
        return lent != 0u &&
               av_d3d12_CreateHeap12(wire, id + 1u, heap_of(heap_readback), 0u, heap_bytes, 0u, lent, 0u) &&
               av_d3d12_CreatePlacedResource12(wire, id, id + 1u, 0u, buffer_of(row_pitch * size), state_copy_dest,
                                               ClearValue{}, readback_address + heap_bytes);
    }
    return false;
}

std::uint32_t wrong_pixels(const av::D3dLoopback &wire, std::uint32_t expected)
{
    std::uint32_t wrong = 0u;
    for (std::uint32_t y = 0u; y < size; y++)
        for (std::uint32_t x = 0u; x < size; x++) wrong += pixel(wire, x, y) != expected ? 1u : 0u;
    return wrong;
}

void copy_through(av::D3dLoopback &wire, std::uint32_t type, Holder holder, std::uint32_t base, std::uint32_t colour)
{
    constexpr std::uint32_t access_copy_dest = 0x400u;
    constexpr std::uint32_t access_copy_source = 0x800u;
    constexpr std::uint32_t access_none = 0x80000000u;
    constexpr std::uint32_t sync_copy = 0x200u;
    const std::uint32_t command_queue = base, command_allocator = base + 1u, command_list = base + 2u;
    const std::uint32_t pixels = base + 3u, held = base + 4u;
    for (std::uint32_t at = 0u; at < size * size; at++) std::memcpy(wire.memory(heaps.upload, at * 4u), &colour, 4u);
    std::memset(wire.memory(heaps.readback), 0xcd, heap_bytes);
    CHECK(av_d3d12_CreatePlacedResource12(wire, pixels, upload_heap, 0u, buffer_of(row_pitch * size),
                                           state_generic_read, ClearValue{}, upload_address));
    std::uint64_t lent = 0u;
    CHECK(make_holder(wire, holder, held, lent));
    CHECK(av_d3d12_CreateCommandQueue12(wire, command_queue, type, 0u, 0u));
    CHECK(av_d3d12_CreateCommandAllocator12(wire, command_allocator, type));
    CHECK(av_d3d12_CreateCommandList12(wire, command_list, command_allocator, type, 0u));
    if (holder == Holder::guest_pages) {
        CHECK(av_d3d12_CopyBufferRegion12(wire, command_list, held, 0u, pixels, 0u, row_pitch * size));
        LayoutBarrier between = {};
        between.sync_before = sync_copy;
        between.sync_after = sync_copy;
        between.access_before = access_copy_dest;
        between.access_after = access_copy_source;
        CHECK(av_d3d12_Barrier12(wire, command_list, 1u, &between));
        CHECK(av_d3d12_CopyBufferRegion12(wire, command_list, readback, 0u, held, 0u, row_pitch * size));
    } else {
        const LayoutBarrier into = copy_barrier(held, 0u, access_none, access_copy_dest);
        CHECK(av_d3d12_Barrier12(wire, command_list, 1u, &into));
        CopyLocation texture = {};
        texture.resource = held;
        CHECK(av_d3d12_CopyTextureRegion12(wire, command_list, texture, 0u, 0u, 0u, rows_in(pixels), 0u, Box{}));
        const LayoutBarrier out = copy_barrier(held, sync_copy, access_copy_dest, access_copy_source);
        CHECK(av_d3d12_Barrier12(wire, command_list, 1u, &out));
        CHECK(av_d3d12_CopyTextureRegion12(wire, command_list, rows_in(readback), 0u, 0u, 0u, texture, 0u, Box{}));
    }
    CHECK(av_d3d12_CloseCommandList12(wire, command_list));
    const std::uint32_t lists[1] = {command_list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, command_queue, 1u, lists));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    const std::uint32_t wrong = wrong_pixels(wire, colour);
    if (wrong != 0u) std::fprintf(stderr, "queue type %u holder %u: %u pixels wrong\n", type, static_cast<std::uint32_t>(holder), wrong);
    CHECK_EQ(wrong, 0u);
    for (const std::uint32_t id : {command_list, command_allocator, command_queue, held, pixels})
        CHECK(av_d3d12_Destroy12(wire, id));
    if (holder == Holder::placed || holder == Holder::guest_pages) CHECK(av_d3d12_Destroy12(wire, held + 1u));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    if (lent != 0u) wire.close_memory(lent);
}

}

TEST(d3d12_session_device, each_kind_of_resource_the_host_holds_is_copied_through_barriers_on_direct_compute_and_copy_queues)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    make_frame(wire);
    heaps.upload = wire.open_memory(upload_memory, heap_bytes);
    CHECK(heaps.upload != 0u);
    CHECK(av_d3d12_CreateHeap12(wire, upload_heap, heap_of(heap_upload), 0u, heap_bytes, 0u, heaps.upload, 0u));
    std::uint32_t base = 200u;
    for (const std::uint32_t type : queue_types)
        for (const Holder holder : holders) {
            copy_through(wire, type, holder, base, 0xff000000u | (base * 0x010307u));
            base += 10u;
        }
    CHECK_EQ(wire.refused(), 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

namespace {

constexpr std::uint32_t volume_edge = 16u;
constexpr std::uint32_t volume_depth = 8u;
constexpr std::uint32_t volume_slice_bytes = row_pitch * volume_edge;
constexpr std::uint32_t volume_bytes = volume_slice_bytes * volume_depth;
constexpr std::uint32_t volume_untouched = 0xff808080u;

std::uint32_t volume_texel(std::uint32_t x, std::uint32_t y, std::uint32_t z)
{
    return 0xff000000u | (z << 16u) | (y << 8u) | x;
}

ResourceDesc volume_of()
{
    constexpr std::uint32_t dimension_texture3d = 4u;
    constexpr std::uint32_t format_r8g8b8a8 = 28u;
    ResourceDesc desc = {};
    desc.dimension = dimension_texture3d;
    desc.width = volume_edge;
    desc.height = volume_edge;
    desc.depth_or_array = volume_depth;
    desc.mip_levels = 1u;
    desc.format = format_r8g8b8a8;
    desc.sample_count = 1u;
    return desc;
}

CopyLocation volume_rows_in(std::uint32_t buffer, std::uint64_t offset)
{
    constexpr std::uint32_t format_r8g8b8a8 = 28u;
    CopyLocation rows = {};
    rows.offset = offset;
    rows.resource = buffer;
    rows.type = 1u;
    rows.format = format_r8g8b8a8;
    rows.width = volume_edge;
    rows.height = volume_edge;
    rows.depth = volume_depth;
    rows.row_pitch = row_pitch;
    return rows;
}

}

TEST(d3d12_session_device, a_box_of_a_volume_copied_into_another_volume_lands_where_it_was_placed_and_nowhere_else)
{
    constexpr std::uint32_t access_copy_dest = 0x400u;
    constexpr std::uint32_t access_copy_source = 0x800u;
    constexpr std::uint32_t access_none = 0x80000000u;
    constexpr std::uint32_t sync_copy = 0x200u;
    constexpr std::uint32_t copy_queue = 300u, copy_allocator = 301u, copy_list = 302u, pixels = 303u, from = 304u,
                            to = 305u, read = 306u;
    constexpr Box           box = {2u, 3u, 1u, 12u, 13u, 6u};
    constexpr std::uint32_t at_x = 1u, at_y = 2u, at_z = 2u;
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    make_frame(wire);
    heaps.upload = wire.open_memory(upload_memory, heap_bytes);
    CHECK(heaps.upload != 0u);
    CHECK(av_d3d12_CreateHeap12(wire, upload_heap, heap_of(heap_upload), 0u, heap_bytes, 0u, heaps.upload, 0u));
    for (std::uint32_t z = 0u; z < volume_depth; z++)
        for (std::uint32_t y = 0u; y < volume_edge; y++)
            for (std::uint32_t x = 0u; x < volume_edge; x++) {
                const std::uint64_t at = std::uint64_t{z} * volume_slice_bytes + y * row_pitch + x * 4u;
                const std::uint32_t texel = volume_texel(x, y, z);
                std::memcpy(wire.memory(heaps.upload, at), &texel, 4u);
                std::memcpy(wire.memory(heaps.upload, volume_bytes + at), &volume_untouched, 4u);
            }
    std::memset(wire.memory(heaps.readback), 0xcd, heap_bytes);
    CHECK(av_d3d12_CreatePlacedResource12(wire, pixels, upload_heap, 0u, buffer_of(heap_bytes), state_generic_read,
                                           ClearValue{}, upload_address));
    CHECK(av_d3d12_Destroy12(wire, readback));
    CHECK(av_d3d12_CreatePlacedResource12(wire, read, readback_heap, 0u, buffer_of(volume_bytes), state_copy_dest,
                                           ClearValue{}, readback_address));
    std::uint32_t hresult = 1u;
    for (const std::uint32_t volume : {from, to}) {
        CHECK(av_d3d12_CreateCommittedResource12(wire, volume, heap_of(heap_default), 0u, volume_of(), 0u, ClearValue{},
                                                  0u, &hresult));
        CHECK_EQ(hresult, 0u);
    }
    CHECK(av_d3d12_CreateCommandQueue12(wire, copy_queue, 0u, 0u, 0u));
    CHECK(av_d3d12_CreateCommandAllocator12(wire, copy_allocator, 0u));
    CHECK(av_d3d12_CreateCommandList12(wire, copy_list, copy_allocator, 0u, 0u));
    CopyLocation source_volume = {};
    source_volume.resource = from;
    CopyLocation destination_volume = {};
    destination_volume.resource = to;
    const LayoutBarrier into[2] = {copy_barrier(from, 0u, access_none, access_copy_dest),
                                   copy_barrier(to, 0u, access_none, access_copy_dest)};
    CHECK(av_d3d12_Barrier12(wire, copy_list, 2u, into));
    CHECK(av_d3d12_CopyTextureRegion12(wire, copy_list, source_volume, 0u, 0u, 0u, volume_rows_in(pixels, 0u), 0u,
                                        Box{}));
    CHECK(av_d3d12_CopyTextureRegion12(wire, copy_list, destination_volume, 0u, 0u, 0u,
                                        volume_rows_in(pixels, volume_bytes), 0u, Box{}));
    const LayoutBarrier filled = copy_barrier(from, sync_copy, access_copy_dest, access_copy_source);
    CHECK(av_d3d12_Barrier12(wire, copy_list, 1u, &filled));
    CHECK(av_d3d12_CopyTextureRegion12(wire, copy_list, destination_volume, at_x, at_y, at_z, source_volume, 1u, box));
    const LayoutBarrier written = copy_barrier(to, sync_copy, access_copy_dest, access_copy_source);
    CHECK(av_d3d12_Barrier12(wire, copy_list, 1u, &written));
    CHECK(av_d3d12_CopyTextureRegion12(wire, copy_list, volume_rows_in(read, 0u), 0u, 0u, 0u, destination_volume, 0u,
                                        Box{}));
    CHECK(av_d3d12_CloseCommandList12(wire, copy_list));
    const std::uint32_t lists[1] = {copy_list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, copy_queue, 1u, lists));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    std::uint32_t wrong = 0u;
    for (std::uint32_t z = 0u; z < volume_depth; z++)
        for (std::uint32_t y = 0u; y < volume_edge; y++)
            for (std::uint32_t x = 0u; x < volume_edge; x++) {
                const bool copied = x >= at_x && x < at_x + (box.right - box.left) && y >= at_y &&
                                    y < at_y + (box.bottom - box.top) && z >= at_z && z < at_z + (box.back - box.front);
                const std::uint32_t expected = copied ? volume_texel(x - at_x + box.left, y - at_y + box.top,
                                                                     z - at_z + box.front)
                                                      : volume_untouched;
                std::uint32_t value = 0u;
                std::memcpy(&value, wire.memory(heaps.readback, std::uint64_t{z} * volume_slice_bytes + y * row_pitch + x * 4u),
                            sizeof value);
                wrong += value != expected ? 1u : 0u;
            }
    CHECK_EQ(wrong, 0u);
    for (const std::uint32_t id : {copy_list, copy_allocator, copy_queue, from, to, read, pixels})
        CHECK(av_d3d12_Destroy12(wire, id));
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

namespace {

constexpr std::uint32_t legacy_copy_source = 0x80000000u;
constexpr std::uint32_t legacy_copy_dest = 0x80000001u;
constexpr std::uint32_t legacy_pixel_shader_resource = 0x80000003u;
constexpr std::uint32_t sync_pixel_shading = 0x10u;
constexpr std::uint32_t sync_copying = 0x200u;
constexpr std::uint32_t access_shader_resource = 0x80u;
constexpr std::uint32_t access_copy_to = 0x400u;
constexpr std::uint32_t access_copy_from = 0x800u;
constexpr std::uint32_t untouched_texel = 0xff808080u;

LayoutBarrier whole_texture(std::uint32_t resource, std::uint32_t sync_before, std::uint32_t sync_after,
                            std::uint32_t access_before, std::uint32_t access_after, std::uint32_t layout_before,
                            std::uint32_t layout_after)
{
    LayoutBarrier barrier = {};
    barrier.type = 1u;
    barrier.sync_before = sync_before;
    barrier.sync_after = sync_after;
    barrier.access_before = access_before;
    barrier.access_after = access_after;
    barrier.layout_before = layout_before;
    barrier.layout_after = layout_after;
    barrier.resource = resource;
    barrier.first_mip = 0xffffffffu;
    return barrier;
}

// What the Direct3D 12 runtime has the guest send for one write of a texture: a heap, a buffer in it, an allocator
// and a list of their own, all destroyed as soon as the list is handed to the queue.
void fill_texture(av::D3dLoopback &wire, std::uint32_t copy_queue, std::uint32_t texture, std::uint32_t base,
                  std::uint64_t address, bool volume_content, bool destroyed_first = false, bool native = false)
{
    const std::uint32_t heap = base, buffer = base + 1u, allocator_id = base + 2u, list_id = base + 3u;
    const std::uint64_t memory = native ? 0u : wire.open_memory(upload_memory, row_pitch * size);
    std::uint8_t       *view = nullptr;
    if (native) {
        CHECK(place_heap(wire, heap, heap_upload, view));
    } else {
        CHECK(memory != 0u);
        view = wire.memory(memory);
        CHECK(av_d3d12_CreateHeap12(wire, heap, heap_of(heap_upload), 0u, row_pitch * size, 0u, memory, 0u));
    }
    for (std::uint32_t y = 0u; y < size; y++)
        for (std::uint32_t x = 0u; x < size; x++) {
            const std::uint32_t texel = volume_content ? volume_texel(x, y, 0u) : untouched_texel;
            std::memcpy(view + y * row_pitch + x * 4u, &texel, 4u);
        }
    CHECK(av_d3d12_CreatePlacedResource12(wire, buffer, heap, 0u, buffer_of(row_pitch * size), state_generic_read,
                                           ClearValue{}, address));
    CHECK(av_d3d12_CreateCommandAllocator12(wire, allocator_id, 0u));
    CHECK(av_d3d12_CreateCommandList12(wire, list_id, allocator_id, 0u, 0u));
    const LayoutBarrier into = whole_texture(texture, sync_pixel_shading, sync_copying, access_shader_resource,
                                             access_copy_to, legacy_pixel_shader_resource, legacy_copy_dest);
    CHECK(av_d3d12_Barrier12(wire, list_id, 1u, &into));
    CopyLocation written = {};
    written.resource = texture;
    CopyLocation rows = rows_in(buffer);
    rows.format = 28u;
    CHECK(av_d3d12_CopyTextureRegion12(wire, list_id, written, 0u, 0u, 0u, rows, 0u, Box{}));
    const LayoutBarrier back = whole_texture(texture, sync_copying, sync_pixel_shading, access_copy_to,
                                             access_shader_resource, legacy_copy_dest, legacy_pixel_shader_resource);
    CHECK(av_d3d12_Barrier12(wire, list_id, 1u, &back));
    CHECK(av_d3d12_CloseCommandList12(wire, list_id));
    const std::uint32_t lists[1] = {list_id};
    if (destroyed_first) {
        for (const std::uint32_t id : {buffer, heap}) CHECK(av_d3d12_Destroy12(wire, id));
        if (!native) wire.close_memory(memory);
    }
    CHECK(av_d3d12_ExecuteCommandLists12(wire, copy_queue, 1u, lists));
    for (const std::uint32_t id : {list_id, allocator_id}) CHECK(av_d3d12_Destroy12(wire, id));
    if (destroyed_first) return;
    for (const std::uint32_t id : {buffer, heap}) CHECK(av_d3d12_Destroy12(wire, id));
    if (!native) wire.close_memory(memory);
}

// One guest process's work on a device: its own session, textures written through helpers that are destroyed as soon
// as their list is handed to the queue, and two boxes copied into one texture.
void copy_boxes_in_a_session(av::D3d11HostDevice *device11, av::D3d12HostDevice *device12, av::HostShares *shares,
                             av::HostMemorySource *source, std::uint32_t session_id, std::uint32_t rounds, bool native)
{
    constexpr std::uint32_t copy_queue = 300u, from = 304u, to = 305u, allocator_id = 330u, list_id = 331u,
                            read_heap = 340u, read_buffer = 341u, read_allocator = 342u, read_list = 343u;
    struct Placed {
        Box           box;
        std::uint32_t x, y;
    };
    constexpr Placed placed[2] = {{{5u, 7u, 0u, 41u, 29u, 1u}, 13u, 19u}, {{0u, 0u, 0u, 9u, 9u, 1u}, 50u, 2u}};
    av::ExecutorLogRig rig;
    av::D3dBackend     backend(rig.log);
    av::SessionShares  session;
    session.bind(*shares, session_id, backend);
    CHECK(backend.initialize(session, rig.imports, device11, device12, nullptr, nullptr, native ? source : nullptr));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    std::uint32_t   opened = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &opened));
    CHECK_EQ(opened, 0u);
    CHECK(av_d3d12_CreateCommandQueue12(wire, copy_queue, 0u, 0u, 0u));
    ResourceDesc plain = texture_of(false);
    plain.flags = 0u;
    plain.format = 28u;
    for (std::uint32_t round = 0u; round < rounds; round++) {
        const std::uint64_t at = upload_address + round * 0x100000ull;
        CHECK(av_d3d12_CreateCommittedResourceAsync12(wire, from, heap_of(heap_default), 0u, plain, 0u, ClearValue{}, 0u));
        fill_texture(wire, copy_queue, from, 310u, at, true, false, native);
        CHECK(av_d3d12_CreateCommittedResourceAsync12(wire, to, heap_of(heap_default), 0u, plain, 0u, ClearValue{}, 0u));
        fill_texture(wire, copy_queue, to, 320u, at + 0x10000ull, false, false, native);
        CHECK(av_d3d12_CreateCommandAllocator12(wire, allocator_id, 0u));
        CHECK(av_d3d12_CreateCommandList12(wire, list_id, allocator_id, 0u, 0u));
        const LayoutBarrier read_from = whole_texture(from, sync_pixel_shading, sync_copying, access_shader_resource,
                                                      access_copy_from, legacy_pixel_shader_resource, legacy_copy_source);
        CHECK(av_d3d12_Barrier12(wire, list_id, 1u, &read_from));
        const LayoutBarrier write_to = whole_texture(to, sync_pixel_shading, sync_copying, access_shader_resource,
                                                     access_copy_to, legacy_pixel_shader_resource, legacy_copy_dest);
        CHECK(av_d3d12_Barrier12(wire, list_id, 1u, &write_to));
        CopyLocation source_texture = {};
        source_texture.resource = from;
        CopyLocation destination_texture = {};
        destination_texture.resource = to;
        for (const Placed &one : placed)
            CHECK(av_d3d12_CopyTextureRegion12(wire, list_id, destination_texture, one.x, one.y, 0u, source_texture, 1u,
                                                one.box));
        CHECK(av_d3d12_CloseCommandList12(wire, list_id));
        const std::uint32_t lists[1] = {list_id};
        CHECK(av_d3d12_ExecuteCommandLists12(wire, copy_queue, 1u, lists));
        for (const std::uint32_t id : {list_id, allocator_id}) CHECK(av_d3d12_Destroy12(wire, id));
        const std::uint64_t memory = native ? 0u : wire.open_memory(readback_memory, row_pitch * size);
        std::uint8_t       *view = nullptr;
        if (native) {
            CHECK(place_heap(wire, read_heap, heap_readback, view));
        } else {
            CHECK(memory != 0u);
            view = wire.memory(memory);
            CHECK(av_d3d12_CreateHeap12(wire, read_heap, heap_of(heap_readback), 0u, row_pitch * size, 0u, memory, 0u));
        }
        std::memset(view, 0xcd, row_pitch * size);
        CHECK(av_d3d12_CreatePlacedResource12(wire, read_buffer, read_heap, 0u, buffer_of(row_pitch * size),
                                               state_copy_dest, ClearValue{}, at + 0x20000ull));
        CHECK(av_d3d12_CreateCommandAllocator12(wire, read_allocator, 0u));
        CHECK(av_d3d12_CreateCommandList12(wire, read_list, read_allocator, 0u, 0u));
        const LayoutBarrier written = whole_texture(to, sync_copying, sync_copying, access_copy_to, access_copy_from,
                                                    legacy_copy_dest, legacy_copy_source);
        CHECK(av_d3d12_Barrier12(wire, read_list, 1u, &written));
        CopyLocation rows = rows_in(read_buffer);
        rows.format = 28u;
        CHECK(av_d3d12_CopyTextureRegion12(wire, read_list, rows, 0u, 0u, 0u, destination_texture, 0u, Box{}));
        const LayoutBarrier restored = whole_texture(to, sync_copying, sync_copying, access_copy_from, access_copy_to,
                                                     legacy_copy_source, legacy_copy_dest);
        CHECK(av_d3d12_Barrier12(wire, read_list, 1u, &restored));
        CHECK(av_d3d12_CloseCommandList12(wire, read_list));
        const std::uint32_t reads[1] = {read_list};
        CHECK(av_d3d12_ExecuteCommandLists12(wire, copy_queue, 1u, reads));
        std::uint32_t removed = 1u;
        if (round % 2u == 1u) {
            for (const std::uint32_t id : {read_list, read_allocator, read_buffer, read_heap, to, from})
                CHECK(av_d3d12_Destroy12(wire, id));
            if (!native) wire.close_memory(memory);
            continue;
        }
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, 0u);
        std::uint32_t wrong = 0u;
        for (std::uint32_t y = 0u; y < size; y++)
            for (std::uint32_t x = 0u; x < size; x++) {
                std::uint32_t expected = untouched_texel;
                for (const Placed &one : placed)
                    if (x >= one.x && x < one.x + (one.box.right - one.box.left) && y >= one.y &&
                        y < one.y + (one.box.bottom - one.box.top))
                        expected = volume_texel(x - one.x + one.box.left, y - one.y + one.box.top, 0u);
                std::uint32_t value = 0u;
                std::memcpy(&value, view + y * row_pitch + x * 4u, sizeof value);
                wrong += value != expected ? 1u : 0u;
            }
        CHECK_EQ(wrong, 0u);
        for (const std::uint32_t id : {read_list, read_allocator, read_buffer, read_heap, to, from})
            CHECK(av_d3d12_Destroy12(wire, id));
        if (!native) wire.close_memory(memory);
    }
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

}

TEST(d3d12_session_device, two_boxes_copied_into_one_texture_land_where_each_was_placed_with_every_helper_destroyed_at_once)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    const bool native = device12->exports_heaps() && std::getenv("AV_TEST_IMPORTED_HEAPS") == nullptr;
    const HostPlacedHeaps placement(native);
    copy_boxes_in_a_session(device11, device12, shares, source, 1u, 8u, native);
}

// Each guest process is a session of the one host device, made and torn down around its work.
TEST(d3d12_session_device, sessions_that_follow_each_other_on_one_device_each_read_their_own_boxes)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    const bool native = device12->exports_heaps() && std::getenv("AV_TEST_IMPORTED_HEAPS") == nullptr;
    const HostPlacedHeaps placement(native);
    for (std::uint32_t process = 0u; process < 48u; process++)
        copy_boxes_in_a_session(device11, device12, shares, source, 1u + process % 3u, 1u, native);
    CHECK_EQ(device12->device()->GetDeviceRemovedReason(), S_OK);
}

// Guest processes are sessions of one host device and run at once.
TEST(d3d12_session_device, sessions_copying_at_once_on_one_device_each_read_their_own_boxes_and_the_device_stays)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    const bool native = device12->exports_heaps() && std::getenv("AV_TEST_IMPORTED_HEAPS") == nullptr;
    const HostPlacedHeaps placement(native);
    std::thread workers[4];
    std::uint32_t session_id = 1u;
    for (std::thread &worker : workers)
        worker = std::thread(copy_boxes_in_a_session, device11, device12, shares, source, session_id++, 16u, native);
    for (std::thread &worker : workers) worker.join();
    CHECK_EQ(device12->device()->GetDeviceRemovedReason(), S_OK);
}

// The guest sends a queue's lists on the queue's own ring and everything else on the session's, so the destroy of
// an upload buffer can reach the host before the list that reads it runs.
TEST(d3d12_session_device, a_buffer_and_heap_destroyed_before_the_list_that_reads_them_runs_stay_until_it_ran)
{
    constexpr std::uint32_t copy_queue = 300u, to = 305u, read_heap = 340u, read_buffer = 341u, read_allocator = 342u,
                            read_list = 343u;
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares session;
    const bool native = device12->exports_heaps() && std::getenv("AV_TEST_IMPORTED_HEAPS") == nullptr;
    const HostPlacedHeaps placement(native);
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12, nullptr, nullptr,
                             native ? source : nullptr));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    make_frame(wire, native);
    CHECK(av_d3d12_CreateCommandQueue12(wire, copy_queue, 0u, 0u, 0u));
    ResourceDesc plain = texture_of(false);
    plain.flags = 0u;
    plain.format = 28u;
    // The loopback maps a few placed heaps only, and each round takes two.
    const std::uint32_t rounds = native ? 1u : 8u;
    for (std::uint32_t round = 0u; round < rounds; round++) {
        const std::uint64_t at = upload_address + round * 0x100000ull;
        CHECK(av_d3d12_CreateCommittedResourceAsync12(wire, to, heap_of(heap_default), 0u, plain, 0u, ClearValue{}, 0u));
        fill_texture(wire, copy_queue, to, 320u, at, true, true, native);
        const std::uint64_t memory = native ? 0u : wire.open_memory(readback_memory, row_pitch * size);
        std::uint8_t       *view = nullptr;
        if (native) {
            CHECK(place_heap(wire, read_heap, heap_readback, view));
        } else {
            CHECK(memory != 0u);
            view = wire.memory(memory);
            CHECK(av_d3d12_CreateHeap12(wire, read_heap, heap_of(heap_readback), 0u, row_pitch * size, 0u, memory, 0u));
        }
        std::memset(view, 0xcd, row_pitch * size);
        CHECK(av_d3d12_CreatePlacedResource12(wire, read_buffer, read_heap, 0u, buffer_of(row_pitch * size),
                                               state_copy_dest, ClearValue{}, at + 0x20000ull));
        CHECK(av_d3d12_CreateCommandAllocator12(wire, read_allocator, 0u));
        CHECK(av_d3d12_CreateCommandList12(wire, read_list, read_allocator, 0u, 0u));
        const LayoutBarrier read = whole_texture(to, sync_pixel_shading, sync_copying, access_shader_resource,
                                                 access_copy_from, legacy_pixel_shader_resource, legacy_copy_source);
        CHECK(av_d3d12_Barrier12(wire, read_list, 1u, &read));
        CopyLocation rows = rows_in(read_buffer);
        rows.format = 28u;
        CopyLocation texture = {};
        texture.resource = to;
        CHECK(av_d3d12_CopyTextureRegion12(wire, read_list, rows, 0u, 0u, 0u, texture, 0u, Box{}));
        CHECK(av_d3d12_CloseCommandList12(wire, read_list));
        const std::uint32_t reads[1] = {read_list};
        CHECK(av_d3d12_ExecuteCommandLists12(wire, copy_queue, 1u, reads));
        std::uint32_t removed = 1u;
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, 0u);
        std::uint32_t wrong = 0u;
        for (std::uint32_t y = 0u; y < size; y++)
            for (std::uint32_t x = 0u; x < size; x++) {
                std::uint32_t value = 0u;
                std::memcpy(&value, view + y * row_pitch + x * 4u, sizeof value);
                wrong += value != volume_texel(x, y, 0u) ? 1u : 0u;
            }
        CHECK_EQ(wrong, 0u);
        for (const std::uint32_t id : {read_list, read_allocator, read_buffer, read_heap, to})
            CHECK(av_d3d12_Destroy12(wire, id));
        if (!native) wire.close_memory(memory);
    }
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

// The guest sends the share of a committed texture with its creation, before it hears whether the host made it.
TEST(d3d12_session_device, a_share_of_a_texture_the_host_made_none_of_is_dropped_and_the_device_keeps_rendering)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    make_frame(wire);
    constexpr std::uint32_t unmade = 61u, format_bc1_no_device_renders_to = 71u;
    ResourceDesc texture = {};
    texture.width = 16u;
    texture.dimension = dimension_texture2d;
    texture.height = 16u;
    texture.depth_or_array = 1u;
    texture.mip_levels = 1u;
    texture.format = format_bc1_no_device_renders_to;
    texture.sample_count = 1u;
    texture.flags = flag_render_target;
    std::uint32_t hresult = 0u;
    CHECK(av_d3d12_CreateCommittedResource12(wire, unmade, heap_of(heap_default), heap_flag_shared, texture,
                                              state_render_target, ClearValue{}, 0u, &hresult));
    CHECK(hresult != 0u);
    CHECK(av_d3d12_ShareResource12(wire, unmade, shown_key));
    CHECK(rig.sink.holding("which the host refused to make") != 0u);
    CHECK(av_d3d12_Destroy12(wire, unmade));
    make_triangle(wire, false);
    draw_triangle(wire);
    read_frame(wire);
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);

    texture.format = format_b8g8r8a8;
    CHECK(av_d3d12_CreateCommittedResource12(wire, unmade, heap_of(heap_default), heap_flag_shared, texture,
                                              state_render_target, ClearValue{}, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d12_ShareResource12(wire, unmade, shown_key));
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
}

// Direct3D 12 reports mipped textures of these for every driver, and NVIDIA has them for one level and one layer only:
// the host stores them with a fourth channel there, which no byte the application reads back may show.
TEST(d3d12_session_device, a_mipped_array_of_each_96_bit_format_reads_back_every_byte_written_to_each_level_and_layer)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    constexpr std::uint32_t r32g32b32_float = 6u, r32g32b32_sint = 8u, texel_bytes = 12u;
    constexpr std::uint32_t edge = 16u, levels = 2u, layers = 3u, untouched = 0xcdu;
    // Whole texels to a row, and not: 256 bytes is no multiple of 12.
    constexpr std::uint32_t pitches[] = {768u, 256u};
    constexpr std::uint32_t slot_bytes = 768u * edge, copied_bytes = slot_bytes * levels * layers, copies_heap = 128u << 10u;
    constexpr std::uint32_t texture_id = 60u, written_heap = 61u, written_id = 62u, read_heap = 63u, read_id = 64u;
    constexpr std::uint32_t allocator_id = 65u, list_id = 66u;
    for (std::uint32_t format = r32g32b32_float; format <= r32g32b32_sint; format++)
        for (const std::uint32_t pitch : pitches) {
            av::D3dBackend    backend(rig.log);
            av::SessionShares session;
            CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
            av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
            make_frame(wire);
            const std::uint64_t written = wire.open_memory(upload_memory, copies_heap);
            const std::uint64_t read = wire.open_memory(readback_memory, copies_heap);
            CHECK(written != 0u && read != 0u);
            for (std::uint32_t at = 0u; at < copied_bytes; at++)
                wire.memory(written)[at] = static_cast<std::uint8_t>(at * 31u + (at >> 8u) * 7u + format);
            std::memset(wire.memory(read), untouched, copied_bytes);
            CHECK(av_d3d12_CreateHeap12(wire, written_heap, heap_of(heap_upload), 0u, copies_heap, 0u, written, 0u));
            CHECK(av_d3d12_CreateHeap12(wire, read_heap, heap_of(heap_readback), 0u, copies_heap, 0u, read, 0u));
            CHECK(av_d3d12_CreatePlacedResource12(wire, written_id, written_heap, 0u, buffer_of(copied_bytes),
                                                   state_generic_read, ClearValue{}, 0x7100000000ull));
            CHECK(av_d3d12_CreatePlacedResource12(wire, read_id, read_heap, 0u, buffer_of(copied_bytes),
                                                   state_copy_dest, ClearValue{}, 0x7200000000ull));
            ResourceDesc texture = {};
            texture.width = edge;
            texture.dimension = dimension_texture2d;
            texture.height = edge;
            texture.depth_or_array = layers;
            texture.mip_levels = levels;
            texture.format = format;
            texture.sample_count = 1u;
            std::uint32_t hresult = 1u;
            CHECK(av_d3d12_CreateCommittedResource12(wire, texture_id, heap_of(heap_default), 0u, texture,
                                                      state_copy_dest, ClearValue{}, 0u, &hresult));
            CHECK_EQ(hresult, 0u);
            CHECK(av_d3d12_CreateCommandAllocator12(wire, allocator_id, 0u));
            CHECK(av_d3d12_CreateCommandList12(wire, list_id, allocator_id, 0u, 0u));
            for (const bool upload : {true, false}) {
                for (std::uint32_t part = 0u; part < levels * layers; part++) {
                    CopyLocation image = {}, rows = {};
                    image.resource = texture_id;
                    image.subresource = part;
                    rows.offset = std::uint64_t{part} * slot_bytes;
                    rows.resource = upload ? written_id : read_id;
                    rows.type = 1u;
                    rows.format = format;
                    rows.width = edge >> (part % levels);
                    rows.height = rows.width;
                    rows.depth = 1u;
                    rows.row_pitch = pitch;
                    CHECK(av_d3d12_CopyTextureRegion12(wire, list_id, upload ? image : rows, 0u, 0u, 0u,
                                                        upload ? rows : image, 0u, Box{}));
                }
                const Barrier to_read = {0u, 0u, texture_id, 0xffffffffu, state_copy_dest, state_copy_source, 0u, 0u};
                if (upload) CHECK(av_d3d12_ResourceBarrier12(wire, list_id, 1u, &to_read));
            }
            CHECK(av_d3d12_CloseCommandList12(wire, list_id));
            const std::uint32_t lists[1] = {list_id};
            CHECK(av_d3d12_ExecuteCommandLists12(wire, queue, 1u, lists));
            std::uint32_t removed = 1u;
            CHECK(av_d3d12_Finish12(wire, &removed));
            CHECK_EQ(removed, 0u);
            std::uint32_t wrong = 0u;
            for (std::uint32_t at = 0u; at < copied_bytes; at++) {
                const std::uint32_t across = edge >> (at / slot_bytes % levels), within = at % slot_bytes;
                const bool          texel = within / pitch < across && within % pitch < across * texel_bytes;
                wrong += wire.memory(read)[at] != (texel ? wire.memory(written)[at] : untouched) ? 1u : 0u;
            }
            CHECK_EQ(wrong, 0u);
            CHECK_EQ(wire.refused(), 0u);
            backend.shut_down();
        }
}

// Direct3D 12 reports these as textures whatever the driver answers, and NVIDIA has them in linear tiling only.
TEST(d3d12_session_device, a_plain_texture_of_each_96_bit_format_is_made_on_a_gpu_that_has_it_in_linear_tiling_only)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    make_frame(wire);
    constexpr std::uint32_t first = 62u, r32g32b32_float = 6u, r32g32b32_sint = 8u;
    for (std::uint32_t format = r32g32b32_float; format <= r32g32b32_sint; format++) {
        ResourceDesc texture = {};
        texture.width = 16u;
        texture.dimension = dimension_texture2d;
        texture.height = 16u;
        texture.depth_or_array = 1u;
        texture.mip_levels = 1u;
        texture.format = format;
        texture.sample_count = 1u;
        std::uint32_t hresult = 1u;
        CHECK(av_d3d12_CreateCommittedResource12(wire, first + format, heap_of(heap_default), 0u, texture, 0u,
                                                  ClearValue{}, 0u, &hresult));
        CHECK_EQ(hresult, 0u);
    }
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
}

TEST(d3d12_session_device, each_share_or_present_misuse_removes_a_healthy_device)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    for (const ShowMisuse misuse : show_misuses) {
        av::D3dBackend backend(rig.log);
        av::SessionShares session;
        CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
        av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
        make_shown(wire);
        std::uint32_t removed = 1u;
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, 0u);
        misuse(wire);
        CHECK(av_d3d12_Finish12(wire, &removed));
        CHECK_EQ(removed, driver_internal_error);
        backend.shut_down();
        shares->release(1u, shown_key);
    device11->retire_shares();
    }
}

TEST(d3d12_session_device, heap_windows_are_offered_over_memory_the_host_can_open_a_heap_on_and_shared_by_block)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    if (!imports(*device12, wire)) {
        backend.shut_down();
        return;
    }
    std::uint32_t supported = 0u;
    CHECK(av_d3d12_QueryHeapSlices12(wire, &supported));
    CHECK_EQ(supported, static_cast<std::uint32_t>(av::HeapSliceSupport::windows));

    av::MockPlatform        platform;
    av::EventfdWake         wake;
    av::D3d12QueueProgress  progress(wake, platform);
    av::DriverLog           lines(rig.sink, "windows: ");
    av::D3d12BlockHeaps     windows(platform, progress, lines);
    const std::uint64_t     memory = wire.open_memory(upload_memory, 2u * heap_bytes);
    av::SourceMemory *const store = rig.imports.named(memory);
    CHECK(store != nullptr);
    CHECK_EQ(windows.count(), 0u);
    ID3D12Heap *const first = windows.open(*device12, *store, 9u, 0u, heap_bytes);
    CHECK(first != nullptr);
    CHECK_EQ(windows.count(), 1u);
    ID3D12Heap *const second = windows.open(*device12, *store, 10u, heap_bytes, heap_bytes);
    CHECK(second == first);
    CHECK_EQ(windows.count(), 1u);
    std::uint64_t base = 1u, extent = 1u;
    CHECK(windows.window(10u, base, extent));
    CHECK_EQ(base, heap_bytes);
    CHECK_EQ(extent, heap_bytes);
    CHECK(!windows.window(11u, base, extent));
    CHECK(windows.open(*device12, *store, 9u, 0u, heap_bytes) == nullptr);
    CHECK(windows.open(*device12, *store, 12u, 100u, heap_bytes) == nullptr);
    CHECK(windows.open(*device12, *store, 12u, 0u, 0u) == nullptr);
    CHECK(windows.open(*device12, *store, 12u, heap_bytes, 4u * heap_bytes) == nullptr);
    CHECK(windows.attach(50u, 9u));
    CHECK(windows.attach(51u, 10u));
    CHECK(!windows.attach(52u, 99u));
    CHECK(windows.invariants_hold());
    windows.abandon(*store);
    windows.release_heap(9u);
    windows.release_heap(10u);
    windows.detach(50u);
    windows.reclaim();
    CHECK_EQ(windows.count(), 1u);
    windows.detach(51u);
    windows.detach(51u);
    windows.reclaim();
    CHECK_EQ(windows.count(), 0u);
    CHECK(!windows.window(9u, base, extent));
    CHECK(windows.invariants_hold());
    wire.close_memory(memory);
    backend.shut_down();
}

TEST(d3d12_session_device, leaking_every_heap_window_forgets_them_and_keeps_their_blocks_and_memory_until_the_set_goes)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    if (!imports(*device12, wire)) {
        backend.shut_down();
        return;
    }
    const std::uint64_t     memory = wire.open_memory(upload_memory, heap_bytes);
    av::SourceMemory *const store = rig.imports.named(memory);
    CHECK(store != nullptr);
    if (store == nullptr) {
        backend.shut_down();
        return;
    }
    const std::uint32_t before = store->references();
    {
        av::MockPlatform       platform;
        av::EventfdWake        wake;
        av::D3d12QueueProgress progress(wake, platform);
        av::DriverLog          lines(rig.sink, "windows: ");
        av::D3d12BlockHeaps    windows(platform, progress, lines);
        ID3D12Heap *const      leaked = windows.open(*device12, *store, 9u, 0u, heap_bytes);
        CHECK(leaked != nullptr);
        CHECK(windows.attach(50u, 9u));
        CHECK_EQ(store->references(), before + 1u);

        windows.leak_all();
        std::uint64_t base = 0u, extent = 0u;
        CHECK(!windows.window(9u, base, extent));
        CHECK(!windows.attach(51u, 9u));
        CHECK(windows.pin(50u) == nullptr);
        windows.detach(50u);
        windows.release_heap(9u);
        CHECK_EQ(windows.count(), 1u);
        CHECK_EQ(store->references(), before + 1u);
        CHECK(windows.invariants_hold());

        windows.abandon(*store);
        windows.reclaim();
        windows.destroy_all();
        CHECK_EQ(windows.count(), 1u);
        CHECK_EQ(store->references(), before + 1u);

        ID3D12Heap *const reopened = windows.open(*device12, *store, 9u, 0u, heap_bytes);
        CHECK(reopened != nullptr);
        CHECK(reopened != leaked);
        CHECK_EQ(windows.count(), 2u);
        CHECK_EQ(store->references(), before + 2u);
        windows.release_heap(9u);
        windows.destroy_all();
        CHECK_EQ(windows.count(), 1u);
        CHECK_EQ(store->references(), before + 1u);
        CHECK(windows.invariants_hold());
    }
    CHECK_EQ(store->references(), before);
    wire.close_memory(memory);
    backend.shut_down();
}

namespace {

constexpr std::uint32_t copied_to = vertices;
constexpr std::uint32_t copied_from = constants;
constexpr std::uint64_t copied_bytes = 4096u;

void make_copy(av::D3dLoopback &wire)
{
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d12_CreateCommandQueue12(wire, queue, 0u, 0u, 0u));
    CHECK(av_d3d12_CreateCommandAllocator12(wire, allocator, 0u));
    CHECK(av_d3d12_CreateCommandList12(wire, list, allocator, 0u, 0u));
    CHECK(av_d3d12_CreateCommittedResource12(wire, copied_to, heap_of(heap_default), 0u, buffer_of(copied_bytes), 0u,
                                              ClearValue{}, 0x300000000ull, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d12_CreateCommittedResource12(wire, copied_from, heap_of(heap_default), 0u, buffer_of(copied_bytes), 0u,
                                              ClearValue{}, 0x400000000ull, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d12_CopyBufferRegion12(wire, list, copied_to, 0u, copied_from, 0u, copied_bytes));
    CHECK(av_d3d12_CloseCommandList12(wire, list));
}

void judge_healthy(av::D3dLoopback &wire)
{
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
}

}

TEST(d3d12_session_device, a_committed_resource_takes_every_heap_flag_combination_the_api_allows_it)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    constexpr std::uint32_t deny_buffers = 0x4u;
    constexpr std::uint32_t deny_rt_ds = 0x40u;
    constexpr std::uint32_t deny_non_rt_ds = 0x80u;
    ResourceDesc texture = {};
    texture.width = size;
    texture.dimension = dimension_texture2d;
    texture.height = size;
    texture.depth_or_array = 1u;
    texture.mip_levels = 1u;
    texture.format = format_b8g8r8a8;
    texture.sample_count = 1u;
    ResourceDesc target = texture;
    target.flags = flag_render_target;
    struct Case {
        const char *name;
        ResourceDesc desc;
        std::uint32_t flags;
    };
    const Case cases[] = {{"buffer only buffers", buffer_of(4096u), deny_rt_ds | deny_non_rt_ds},
                          {"buffer deny rt ds", buffer_of(4096u), deny_rt_ds},
                          {"buffer deny non rt ds", buffer_of(4096u), deny_non_rt_ds},
                          {"texture only non rt ds", texture, deny_buffers | deny_rt_ds},
                          {"texture deny buffers", texture, deny_buffers},
                          {"texture deny rt ds", texture, deny_rt_ds},
                          {"render target only rt ds", target, deny_buffers | deny_non_rt_ds}};
    std::uint32_t id = 900u;
    for (const Case &one : cases) {
        hresult = 1u;
        CHECK(av_d3d12_CreateCommittedResource12(wire, id, heap_of(heap_default), one.flags, one.desc, 0u,
                                                  ClearValue{}, one.desc.dimension == dimension_buffer ? 0x500000000ull + id * 0x10000ull : 0u, &hresult));
        if (hresult != 0u) std::fprintf(stderr, "committed %s: %08x\n", one.name, hresult);
        CHECK_EQ(hresult, 0u);
        id++;
        hresult = 1u;
        CHECK(av_d3d12_CreateHeap12(wire, id, heap_of(heap_default), one.flags, 1u << 20u, 65536u, 0u, 0u, &hresult));
        if (hresult != 0u) std::fprintf(stderr, "heap %s: %08x\n", one.name, hresult);
        CHECK_EQ(hresult, 0u);
        CHECK(av_d3d12_CreatePlacedResource12(wire, id + 1u, id, 0u, one.desc, 0u, ClearValue{},
                                               one.desc.dimension == dimension_buffer ? 0x600000000ull + id * 0x100000ull : 0u));
        id += 2u;
    }
    judge_healthy(wire);
    backend.shut_down();
}

TEST(d3d12_session_device, a_texture_of_each_format_the_runtime_reports_for_every_driver_is_made_and_the_caps_claim_nothing_for_it)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    Caps12              caps = {};
    static std::uint8_t rows[65536] = {};
    std::uint64_t       rows_size = 0u;
    hresult = 1u;
    CHECK(av_d3d12_QueryCaps12(wire, &hresult, &caps, rows, sizeof rows, &rows_size));
    CHECK_EQ(hresult, 0u);
    constexpr std::uint32_t flag_unordered_access = 0x4u;
    struct Case {
        std::uint32_t format;
        std::uint32_t flags;
    };
    const Case cases[] = {{68u, 0u},
                          {69u, 0u},
                          {89u, 0u},
                          {100u, 0u},
                          {100u, flag_render_target},
                          {100u, flag_unordered_access},
                          {101u, 0u},
                          {101u, flag_unordered_access},
                          {102u, 0u},
                          {102u, flag_unordered_access},
                          {106u, 0u},
                          {107u, 0u},
                          {107u, flag_unordered_access},
                          {108u, 0u},
                          {108u, flag_unordered_access},
                          {109u, 0u},
                          {109u, flag_unordered_access},
                          {111u, 0u},
                          {112u, 0u},
                          {113u, 0u},
                          {114u, 0u}};
    std::uint32_t id = 700u;
    for (const Case &one : cases) {
        ResourceDesc texture = {};
        texture.width = 16u;
        texture.dimension = dimension_texture2d;
        texture.height = 16u;
        texture.depth_or_array = 1u;
        texture.mip_levels = 1u;
        texture.format = one.format;
        texture.sample_count = 1u;
        texture.flags = one.flags;
        std::uint64_t bytes = 0u, alignment = 0u;
        CHECK(av_d3d12_ResourceAllocation12(wire, texture, &bytes, &alignment));
        if (bytes == ~std::uint64_t{0}) std::fprintf(stderr, "format %u flags %x is not sized\n", one.format, one.flags);
        CHECK(bytes != ~std::uint64_t{0});
        hresult = 1u;
        CHECK(av_d3d12_CreateCommittedResource12(wire, id, heap_of(heap_default), 0u, texture, 0u, ClearValue{}, 0u,
                                                  &hresult));
        if (hresult != 0u) std::fprintf(stderr, "format %u flags %x: %08x\n", one.format, one.flags, hresult);
        CHECK_EQ(hresult, 0u);
        id++;
        av::d3dproto::FormatCaps row = {};
        CHECK(rows_size >= (std::uint64_t{one.format} + 1u) * sizeof row);
        std::memcpy(&row, rows + std::uint64_t{one.format} * sizeof row, sizeof row);
        CHECK_EQ(row.support, 0u);
        CHECK_EQ(row.support2, 0u);
    }
    judge_healthy(wire);
    backend.shut_down();
}

TEST(d3d12_session_device, a_list_runs_its_copy_after_the_guest_destroyed_the_buffers_it_names)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    make_copy(wire);
    CHECK(av_d3d12_Destroy12(wire, copied_to));
    CHECK(av_d3d12_Destroy12(wire, copied_from));
    const std::uint32_t lists[1] = {list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, queue, 1u, lists));
    judge_healthy(wire);
    CHECK(av_d3d12_ExecuteCommandLists12(wire, queue, 1u, lists));
    judge_healthy(wire);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d12_session_device, buffers_and_a_list_destroyed_while_the_gpu_runs_them_are_released_after_it)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    make_copy(wire);
    const std::uint32_t lists[1] = {list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, queue, 1u, lists));
    CHECK(av_d3d12_Destroy12(wire, copied_to));
    CHECK(av_d3d12_Destroy12(wire, copied_from));
    CHECK(av_d3d12_Destroy12(wire, list));
    CHECK(av_d3d12_Destroy12(wire, allocator));
    CHECK(av_d3d12_Destroy12(wire, queue));
    judge_healthy(wire);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d12_session_device, a_heap_past_what_the_host_makes_is_answered_out_of_memory_and_the_device_lives)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d12_CreateHeap12(wire, upload_heap, heap_of(heap_default), 0u, std::uint64_t{17} << 30u, 0u, 0u, 0u,
                                &hresult));
    CHECK_EQ(hresult, 0x8007000Eu);
    judge_healthy(wire);
    backend.shut_down();
}

TEST(d3d12_session_device, committed_buffers_past_the_leased_room_are_refused_up_front_and_the_device_keeps_rendering)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d12HostDevice *device12 = nullptr;
    av::HostShares      *shares = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, shares, source)) return;
    std::uint32_t index = 0u;
    while (index < apis.gpu_count() && apis.d3d12_device(index) != device12) index++;
    av::D3dBackend backend(rig.log);
    av::SessionShares session;
    CHECK(backend.initialize(*shared_as(session, shares, backend), rig.imports, device11, device12));
    av::D3dLoopback wire(backend, rig.imports, source, region_bytes, lent_bytes);
    if (!imports(*device12, wire)) {
        backend.shut_down();
        return;
    }
    make_frame(wire);

    constexpr std::uint64_t room = std::uint64_t{160} << 20u;
    constexpr std::uint64_t each = std::uint64_t{4} << 20u;
    constexpr std::uint32_t first = 200u;
    constexpr std::uint64_t addresses = 0x400000000ull;
    av::LeaseRig lease(apis.vram_ledger(index), apis.host_ram_ledger(), room);
    backend.lease_from(&lease.host());
    const std::uint64_t before = lease.in_use();
    std::uint32_t made = 0u, refused = 0u;
    while (refused < 4u && made < 256u) {
        if (!lease.admit(each)) {
            refused++;
            continue;
        }
        CHECK(av_d3d12_CreateCommittedResourceAsync12(wire, first + made, heap_of(heap_default), 0u, buffer_of(each),
                                                       state_copy_dest, ClearValue{}, addresses + made * each));
        made++;
    }
    CHECK(refused == 4u);
    CHECK(made >= 8u);
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    const std::uint64_t used = lease.in_use() - before;
    std::fprintf(stderr, "d3d12 lease: %u buffers, %llu bytes estimated, %llu bytes the host runtime took\n", made,
                 static_cast<unsigned long long>(each * made), static_cast<unsigned long long>(used));

    CHECK(av_d3d12_ClearRenderTargetView12(wire, list, DescriptorRef{rtv_heap, 0u}, Float4{{0.0f, 0.0f, 1.0f, 1.0f}},
                                            0u, nullptr));
    read_frame(wire);
    CHECK_EQ(pixel(wire, size / 2u, size / 2u), 0xff0000ffu);

    const std::uint32_t freed = made / 2u;
    for (std::uint32_t at = 0u; at < freed; at++) {
        CHECK(av_d3d12_Destroy12(wire, first + at));
        lease.credit(each);
    }
    for (std::uint32_t at = 0u; at < freed; at++) {
        CHECK(lease.admit(each));
        CHECK(av_d3d12_CreateCommittedResourceAsync12(wire, first + made + at, heap_of(heap_default), 0u,
                                                       buffer_of(each), state_copy_dest, ClearValue{},
                                                       addresses + (made + at) * each));
    }
    CHECK(av_d3d12_ResetCommandAllocator12(wire, allocator));
    CHECK(av_d3d12_ResetCommandList12(wire, list, allocator, 0u));
    CHECK(av_d3d12_ClearRenderTargetView12(wire, list, DescriptorRef{rtv_heap, 0u}, Float4{{0.0f, 1.0f, 0.0f, 1.0f}},
                                            0u, nullptr));
    read_frame(wire);
    CHECK_EQ(pixel(wire, size / 2u, size / 2u), 0xff00ff00u);
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK_EQ(lease.guest().left(av::LeaseRecord::Kind::device), lease.host().idle(av::LeaseRecord::Kind::device));
    CHECK(backend.invariants_hold());
    backend.shut_down();
}
