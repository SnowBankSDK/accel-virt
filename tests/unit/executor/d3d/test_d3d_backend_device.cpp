#include "executor/d3d/shared_surfaces.hpp"
#include "core/trace/state_writer.hpp"
#include "fixtures/d3d/triangle_ps.hpp"
#include "fixtures/d3d/triangle_vs.hpp"
#include "core/support/object_storage.hpp"
#include "executor/d3d/d3d11_tiles.hpp"
#include "executor/d3d/d3d_backend.hpp"
#include "executor/host_memory_source.hpp"
#include "executor/host_ram_ledger.hpp"
#include "executor/vram_gate.hpp"
#include "executor/vram_ledger.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/d3d9_host_device.hpp"
#include "executor/shim/dxvk_vulkan_device.hpp"
#include "executor/shim/vulkan_device_table.hpp"
#include "executor/shim/d3d_runtime.hpp"
#include "executor/av_lifecycle_gates.h"
#include "executor/av_vram_gate.h"
#include "executor/host_lifecycle_gates.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/sharing/d3d_shares.hpp"
#include "executor/sharing/host_shares.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/dxvk_log.hpp"
#include "harness/executor/lease_rig.hpp"
#include "harness/executor/memory_squeeze.hpp"
#include "harness/executor/slice_filler.hpp"
#include "harness/executor/watched_gate.hpp"
#include "proto/resources/host_memory_request.hpp"
#include "proto/d3d/resource_footprint.hpp"
#include "executor/shim/host_heap.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "icd/d3d/passthrough_geometry_shader.hpp"
#include "proto/generated/d3d/d3d_dispatch_client.h"
#include "proto/generated/d3d9/d3d9_dispatch_client.h"
#include "proto/resources/surface_point.hpp"

#include <chrono>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <thread>
#include <vector>

namespace av {

struct D3dBackendProbe {
    static D3dObjectTable &objects(D3dBackend &backend) { return backend.objects_; }
    static WatchedBlocks  &blocks(D3dBackend &backend) { return backend.blocks_; }
};

struct WatchedBlocksProbe {
    static void draw_from(WatchedBlocks &blocks, BlockSource &source) { blocks.blocks_ = &source; }
};

}

namespace {

using namespace av::d3dproto;

constexpr std::uint32_t format_b8g8r8a8 = 87u;
constexpr std::uint32_t format_r32g32 = 16u;
constexpr std::uint32_t format_r32g32b32a32 = 2u;
constexpr std::uint32_t bind_vertex = 0x1u;
constexpr std::uint32_t bind_constant = 0x4u;
constexpr std::uint32_t bind_render_target = 0x20u;
constexpr std::uint32_t rtv_texture2d = 4u;
constexpr std::uint32_t topology_triangles = 4u;
constexpr std::uint32_t size = 64u;
constexpr std::uint32_t driver_internal_error = 0x887A0020u;
constexpr std::uint32_t device_removed = 0x887A0005u;

struct Vertex {
    float x, y;
    float r, g, b, a;
};

av::D3d11HostDevice *host_device(av::LoaderHostApis &apis)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    apis.open();
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++)
        if (apis.d3d11_device(index) != nullptr) return apis.d3d11_device(index);
    std::fprintf(stderr, "no GPU here runs DXVK: nothing judged\n");
    return nullptr;
}

av::D3d11HostDevice *chosen_device(av::LoaderHostApis &apis, std::uint32_t &index)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    apis.open();
    const char *const wanted = std::getenv("AV_TEST_HOST_GPU");
    for (index = 0u; index < apis.gpu_count(); index++) {
        if (wanted != nullptr) {
            std::uint8_t candidate[16] = {};
            apis.gpu_uuid(index, candidate);
            char text[33] = {};
            for (std::uint32_t at = 0u; at < 16u; at++) std::snprintf(text + 2u * at, 3u, "%02x", candidate[at]);
            if (std::strcmp(text, wanted) != 0) continue;
        }
        if (apis.d3d11_device(index) != nullptr && apis.vram_ledger(index) != nullptr) return apis.d3d11_device(index);
    }
    std::fprintf(stderr, "no GPU here runs DXVK: nothing judged\n");
    return nullptr;
}

av::HostShares &shares_of(av::LoaderHostApis &apis, const av::D3d11HostDevice *device)
{
    std::uint32_t index = 0u;
    while (apis.d3d11_device(index) != device) index++;
    return *apis.shares(index);
}

std::uint32_t pixel(const std::uint8_t *pixels, std::uint32_t x, std::uint32_t y)
{
    std::uint32_t value = 0u;
    std::memcpy(&value, pixels + (y * size + x) * 4u, sizeof(value));
    return value;
}

// The memory types the device's driver answers, none when DXVK offers no Vulkan interop.
VkPhysicalDeviceMemoryProperties memory_of(av::D3d11HostDevice &device)
{
    VkPhysicalDeviceMemoryProperties memory = {};
    device.vulkan().table().memory_properties(memory);
    return memory;
}

// A squeeze refuses a large copy's temporary only where DXVK gives large resources memory of their own. Where every
// device-local memory type is host-visible, as on a CPU device or an integrated GPU without private memory, DXVK packs
// even large resources into shared chunks, and the temporary fits in their spare room.
bool squeezes_temporaries(av::D3d11HostDevice &device)
{
    const VkPhysicalDeviceMemoryProperties memory = memory_of(device);
    bool local = false;
    for (std::uint32_t type = 0u; type < memory.memoryTypeCount; type++) {
        const VkMemoryPropertyFlags flags = memory.memoryTypes[type].propertyFlags;
        if ((flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) == 0u) continue;
        if ((flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0u) return true;
        local = true;
    }
    if (!local) return true;
    std::fprintf(stderr, "every device-local memory type here is host-visible, so DXVK packs large resources into shared "
                         "chunks whose spare room holds a copy's temporary and no squeeze refuses it: nothing judged\n");
    return false;
}

void make_triangle(av::D3dLoopback &wire, std::uint64_t shared_key = 0u)
{
    ResourceDesc target = {};
    target.dimension = 3u;
    target.width = size;
    target.height = size;
    target.depth_or_array = 1u;
    target.mip_levels = 1u;
    target.format = format_b8g8r8a8;
    target.sample_count = 1u;
    target.bind_flags = bind_render_target;
    CHECK(av_d3d_CreateResource(wire, 1u, target, shared_key, 0u, 0u));
    ViewDesc rtv = {};
    rtv.resource = 1u;
    rtv.format = format_b8g8r8a8;
    rtv.dimension = rtv_texture2d;
    CHECK(av_d3d_CreateRenderTargetView(wire, 2u, rtv));

    const Vertex vertices[3] = {{-1.0f, -1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                {-1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                {0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f}};
    ResourceDesc buffer = {};
    buffer.dimension = 1u;
    buffer.width = sizeof(vertices);
    buffer.bind_flags = bind_vertex;
    CHECK(av_d3d_CreateResource(wire, 3u, buffer, 0u, 0u, 0u));
    CHECK(av_d3d_UpdateSubresource(wire, 3u, 0u, 0u, Box{}, 0u, 0u, 0u, vertices, sizeof(vertices)));
    const float tint[4] = {0.5f, 0.5f, 0.5f, 1.0f};
    buffer.width = 16u;
    buffer.bind_flags = bind_constant;
    CHECK(av_d3d_CreateResource(wire, 4u, buffer, 0u, 0u, 0u));
    CHECK(av_d3d_UpdateSubresource(wire, 4u, 0u, 0u, Box{}, 0u, 0u, 0u, tint, sizeof(tint)));

    CHECK(av_d3d_CreateShader(wire, 5u, 0u, triangle_vs::inputs_count, triangle_vs::inputs, triangle_vs::outputs_count,
                               triangle_vs::outputs, 0u, nullptr, 0u, nullptr, 0u, nullptr, 0xffffffffu,
                               triangle_vs::tokens, sizeof(triangle_vs::tokens)));
    CHECK(av_d3d_CreateShader(wire, 6u, 4u, triangle_ps::inputs_count, triangle_ps::inputs, triangle_ps::outputs_count,
                               triangle_ps::outputs, 0u, nullptr, 0u, nullptr, 0u, nullptr, 0xffffffffu,
                               triangle_ps::tokens, sizeof(triangle_ps::tokens)));
    const InputElement elements[2] = {{0u, 0u, format_r32g32, 0u, 0u, 0u}, {0u, 8u, format_r32g32b32a32, 0u, 0u, 1u}};
    CHECK(av_d3d_CreateInputLayout(wire, 7u, 2u, elements));
}

void bind_triangle(av::D3dLoopback &wire)
{
    const std::uint32_t targets[1] = {2u};
    CHECK(av_d3d_SetRenderTargets(wire, 1u, targets, 0u, 1u, 0u, nullptr));
    CHECK(av_d3d_ClearRenderTargetView(wire, 2u, Float4{{0.0f, 0.0f, 1.0f, 1.0f}}));
    const Viewport viewport = {0.0f, 0.0f, float(size), float(size), 0.0f, 1.0f};
    CHECK(av_d3d_SetViewports(wire, 1u, &viewport));
    CHECK(av_d3d_SetInputLayout(wire, 7u));
    const VertexBufferBinding binding = {3u, sizeof(Vertex), 0u};
    CHECK(av_d3d_SetVertexBuffers(wire, 0u, 1u, &binding));
    CHECK(av_d3d_SetTopology(wire, topology_triangles));
    CHECK(av_d3d_SetShader(wire, 0u, 5u));
    CHECK(av_d3d_SetShader(wire, 4u, 6u));
    const ConstantBufferBinding constants = {4u, 0u, 0u};
    CHECK(av_d3d_SetConstantBuffers(wire, 4u, 0u, 1u, &constants));
}

av::ObjectStorage<av::D3dBackend> first_backend, second_backend;

class HeldBackend {
public:
    HeldBackend(av::ObjectStorage<av::D3dBackend> &storage, av::ExecutorLog &log) : storage_(storage)
    {
        CHECK_STATUS(storage_.construct(log), av::Status::ok);
    }
    // A session shuts its backend down before it is destroyed. A test that ends without doing so left the host's
    // device referenced, and its threads running, past the host APIs it was made from.
    ~HeldBackend()
    {
        storage_.object().shut_down();
        storage_.destroy();
    }
    HeldBackend(const HeldBackend &) = delete;
    HeldBackend &operator=(const HeldBackend &) = delete;

    av::D3dBackend &backend() { return storage_.object(); }

private:
    av::ObjectStorage<av::D3dBackend> &storage_;
};

}

TEST(d3d_backend_device, a_triangle_drawn_from_ddi_shaders_reads_back_where_it_was_drawn)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);

    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    CHECK(level >= 0xb000u);

    make_triangle(wire);
    CHECK_EQ(wire.refused(), 0u);
    bind_triangle(wire);
    CHECK(av_d3d_Draw(wire, 3u, 0u));

    static std::uint8_t pixels[size * size * 4u];
    std::uint32_t row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(row_pitch, size * 4u);
    CHECK_EQ(read, static_cast<std::uint64_t>(sizeof(pixels)));
    const std::uint32_t tinted = pixel(pixels, 4u, size / 2u);
    CHECK_EQ(tinted & 0xff00ffffu, 0xff000000u);
    CHECK((tinted >> 16u & 0xffu) >= 0x7fu && (tinted >> 16u & 0xffu) <= 0x80u);
    CHECK_EQ(pixel(pixels, size - 4u, size / 2u), 0xff0000ffu);
    CHECK_EQ(wire.refused(), 0u);

    static std::uint8_t pieces[size * size * 4u];
    constexpr std::uint64_t first_piece = size * 4u * 3u + 5u;
    std::uint64_t first_read = 0u, second_read = 0u;
    CHECK(av_d3d_ReadSubresourceRange(wire, 1u, 0u, 0u, &hresult, &row_pitch, &depth_pitch, pieces, first_piece, &first_read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(first_read, first_piece);
    CHECK(av_d3d_ReadSubresourceRange(wire, 1u, 0u, first_piece, &hresult, &row_pitch, &depth_pitch, pieces + first_piece,
                                      sizeof(pieces), &second_read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(second_read, sizeof(pieces) - first_piece);
    CHECK(std::memcmp(pieces, pixels, sizeof(pieces)) == 0);
    CHECK(av_d3d_ReadSubresourceRange(wire, 1u, 0u, sizeof(pieces) + 1u, &hresult, &row_pitch, &depth_pitch, pieces, 16u,
                                      &second_read));
    CHECK_EQ(hresult, static_cast<std::uint32_t>(0x80070057u));
    CHECK_EQ(second_read, std::uint64_t{0});
    CHECK_EQ(wire.refused(), 0u);

    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK(av_d3d_SetShader(wire, 4u, 99u));
    CHECK(av_d3d_SetShader(wire, 4u, 5u));
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, driver_internal_error);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

namespace {

struct ReadTarget {
    std::uint32_t id;
    std::uint32_t subresource;
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t depth;
    bool          buffer;

    std::uint64_t bytes() const { return buffer ? width : std::uint64_t{width} * height * depth * 4u; }
};

std::uint8_t written[64u * 64u * 4u];
std::uint8_t read_back[64u * 64u * 4u];

void pattern(std::uint64_t bytes, std::uint32_t seed)
{
    for (std::uint64_t at = 0u; at < bytes; at++)
        written[at] = static_cast<std::uint8_t>(at * 131u + (at >> 8u) * 7u + seed * 29u + 1u);
}

void write_target(av::D3dLoopback &wire, const ReadTarget &target, std::uint32_t seed)
{
    pattern(target.bytes(), seed);
    const std::uint32_t row = target.buffer ? 0u : target.width * 4u;
    CHECK(av_d3d_UpdateSubresource(wire, target.id, target.subresource, 0u, Box{}, row, row * target.height, 0u,
                                   written, target.bytes()));
}

void read_target(av::D3dLoopback &wire, const ReadTarget &target, std::uint32_t seed)
{
    pattern(target.bytes(), seed);
    std::uint32_t hresult = 1u, row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    std::memset(read_back, 0, sizeof read_back);
    CHECK(av_d3d_ReadSubresource(wire, target.id, target.subresource, &hresult, &row_pitch, &depth_pitch, read_back,
                                 sizeof read_back, &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(read, target.bytes());
    CHECK(std::memcmp(read_back, written, target.bytes()) == 0);
}

void create_target(av::D3dLoopback &wire, const ReadTarget &target, std::uint32_t mips)
{
    constexpr std::uint32_t format_r8g8b8a8 = 28u;
    ResourceDesc desc = {};
    desc.dimension = target.buffer ? 1u : target.depth > 1u ? 4u : 3u;
    desc.width = target.buffer ? target.width : target.width << target.subresource;
    desc.height = target.buffer ? 1u : target.height << target.subresource;
    desc.depth_or_array = target.depth;
    desc.mip_levels = target.buffer ? 0u : mips;
    desc.format = target.buffer ? 0u : format_r8g8b8a8;
    desc.sample_count = target.buffer ? 0u : 1u;
    CHECK(av_d3d_CreateResource(wire, target.id, desc, 0u, 0u, 0u));
}

}

TEST(d3d_backend_device, a_box_of_one_block_at_the_edge_of_a_compressed_level_that_is_not_whole_blocks_is_written)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    constexpr std::uint32_t texture = 1u, second_level = 1u, format_bc1 = 71u, block = 8u, blocks_a_side = 3u;

    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    ResourceDesc desc = {};
    desc.dimension = 3u;
    desc.width = 20u;
    desc.height = 20u;
    desc.depth_or_array = 1u;
    desc.mip_levels = 2u;
    desc.format = format_bc1;
    desc.sample_count = 1u;
    CHECK(av_d3d_CreateResource(wire, texture, desc, 0u, 0u, 0u));

    // The second level is 10 texels a side: three blocks, the last of them two texels of the level and two past it.
    std::uint8_t model[blocks_a_side * blocks_a_side * block];
    for (std::uint32_t at = 0u; at < sizeof model; at++) model[at] = static_cast<std::uint8_t>(at * 13u + 5u);
    CHECK(av_d3d_UpdateSubresource(wire, texture, second_level, 0u, Box{}, blocks_a_side * block, sizeof model, 0u,
                                   model, sizeof model));
    std::uint8_t last[block];
    for (std::uint32_t at = 0u; at < block; at++) last[at] = static_cast<std::uint8_t>(0xa0u + at);
    Box edge = {};
    edge.left = 8u;
    edge.top = 8u;
    edge.right = 12u;
    edge.bottom = 12u;
    edge.back = 1u;
    CHECK(av_d3d_UpdateSubresource(wire, texture, second_level, 1u, edge, block, block, 0u, last, sizeof last));
    std::memcpy(model + (blocks_a_side * blocks_a_side - 1u) * block, last, block);

    std::uint32_t row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    std::memset(read_back, 0, sizeof read_back);
    hresult = 1u;
    CHECK(av_d3d_ReadSubresource(wire, texture, second_level, &hresult, &row_pitch, &depth_pitch, read_back,
                                 sizeof read_back, &read));
    CHECK_EQ(hresult, 0u);
    CHECK(row_pitch >= blocks_a_side * block);
    for (std::uint32_t row = 0u; row < blocks_a_side && row_pitch >= blocks_a_side * block; row++)
        CHECK(std::memcmp(read_back + std::uint64_t{row} * row_pitch, model + row * blocks_a_side * block,
                          blocks_a_side * block) == 0);

    Box past_the_level = edge;
    past_the_level.left = 12u;
    past_the_level.right = 16u;
    CHECK(!backend.on_UpdateSubresource(texture, second_level, 1u, past_the_level, block, block, 0u, last, sizeof last));
    Box a_block_too_far = edge;
    a_block_too_far.right = 16u;
    CHECK(!backend.on_UpdateSubresource(texture, second_level, 1u, a_block_too_far, 2u * block, 2u * block, 0u, model,
                                        2u * block));
}

TEST(d3d_backend_device, a_yuy2_texture_holds_what_is_written_to_it_whole_in_a_box_and_by_a_copy)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    constexpr std::uint32_t first = 1u, second = 2u, view = 3u, format_yuy2 = 107u, format_r8g8b8a8 = 28u;
    constexpr std::uint32_t width = 34u, height = 18u, row = width * 2u, pair = 4u;

    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    ResourceDesc desc = {};
    desc.dimension = 3u;
    desc.width = width;
    desc.height = height;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.format = format_yuy2;
    desc.sample_count = 1u;
    desc.bind_flags = 8u;
    CHECK(av_d3d_CreateResource(wire, first, desc, 0u, 0u, 0u));
    CHECK(av_d3d_CreateResource(wire, second, desc, 0u, 0u, 0u));
    ViewDesc bytes_view = {};
    bytes_view.resource = first;
    bytes_view.format = format_r8g8b8a8;
    bytes_view.dimension = 4u;
    bytes_view.args[1] = 1u;
    CHECK(av_d3d_CreateShaderResourceView(wire, view, bytes_view));

    std::uint8_t model[row * height];
    for (std::uint32_t at = 0u; at < sizeof model; at++) model[at] = static_cast<std::uint8_t>(at * 37u + 11u);
    CHECK(av_d3d_UpdateSubresource(wire, first, 0u, 0u, Box{}, row, sizeof model, 0u, model, sizeof model));

    // Columns 6 to 10 of row 3 are two pairs: the box names YUY2 columns, and a pair is four bytes.
    std::uint8_t two_pairs[2u * pair];
    for (std::uint32_t at = 0u; at < sizeof two_pairs; at++) two_pairs[at] = static_cast<std::uint8_t>(0xc0u + at);
    Box boxed = {};
    boxed.left = 6u;
    boxed.top = 3u;
    boxed.right = 10u;
    boxed.bottom = 4u;
    boxed.back = 1u;
    CHECK(av_d3d_UpdateSubresource(wire, first, 0u, 1u, boxed, sizeof two_pairs, sizeof two_pairs, 0u, two_pairs,
                                   sizeof two_pairs));
    std::memcpy(model + 3u * row + 6u * 2u, two_pairs, sizeof two_pairs);

    std::uint32_t row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    std::memset(read_back, 0, sizeof read_back);
    hresult = 1u;
    CHECK(av_d3d_ReadSubresource(wire, first, 0u, &hresult, &row_pitch, &depth_pitch, read_back, sizeof read_back,
                                 &read));
    CHECK_EQ(hresult, 0u);
    CHECK(row_pitch >= row);
    for (std::uint32_t line = 0u; line < height && row_pitch >= row; line++)
        CHECK(std::memcmp(read_back + std::uint64_t{line} * row_pitch, model + line * row, row) == 0);

    // The same two pairs copied to columns 20 to 24 of row 5 of a second texture that holds zeros.
    std::uint8_t zeros[row * height] = {};
    CHECK(av_d3d_UpdateSubresource(wire, second, 0u, 0u, Box{}, row, sizeof zeros, 0u, zeros, sizeof zeros));
    CHECK(av_d3d_CopySubresourceRegion(wire, second, 0u, 20u, 5u, 0u, first, 0u, 1u, boxed, 0u));
    std::memcpy(zeros + 5u * row + 20u * 2u, two_pairs, sizeof two_pairs);
    std::memset(read_back, 0xee, sizeof read_back);
    hresult = 1u;
    CHECK(av_d3d_ReadSubresource(wire, second, 0u, &hresult, &row_pitch, &depth_pitch, read_back, sizeof read_back,
                                 &read));
    CHECK_EQ(hresult, 0u);
    for (std::uint32_t line = 0u; line < height && row_pitch >= row; line++)
        CHECK(std::memcmp(read_back + std::uint64_t{line} * row_pitch, zeros + line * row, row) == 0);
    CHECK(!rig.sink.holding("the host made no resource"));
}

TEST(d3d_backend_device, a_texture_named_where_a_buffer_belongs_never_reaches_the_host_as_a_buffer)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    constexpr std::uint32_t texture = 1u;
    constexpr std::uint32_t vertex_buffer = 3u;
    constexpr std::uint32_t constant_buffer = 4u;
    constexpr std::uint32_t format_r16_uint = 57u;

    std::uint32_t hresult = 1u, level = 0u, removed = 1u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    make_triangle(wire);
    const VertexBufferBinding vertices = {vertex_buffer, sizeof(Vertex), 0u};
    CHECK(av_d3d_SetVertexBuffers(wire, 0u, 1u, &vertices));
    const ConstantBufferBinding constants = {constant_buffer, 0u, 0u};
    CHECK(av_d3d_SetConstantBuffers(wire, 4u, 0u, 1u, &constants));
    CHECK(av_d3d_SetIndexBuffer(wire, vertex_buffer, format_r16_uint, 0u));
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);

    const VertexBufferBinding textured_vertices = {texture, 16u, 0u};
    const ConstantBufferBinding textured_constants = {texture, 0u, 0u};
    for (std::uint32_t misuse = 0u; misuse < 5u; misuse++) {
        CHECK(av_d3d_CreateDevice11(wire, 10u + misuse, 0u, 0u, &hresult, &level));
        CHECK_EQ(hresult, 0u);
        if (misuse == 0u) CHECK(av_d3d_SetVertexBuffers(wire, 0u, 1u, &textured_vertices));
        if (misuse == 1u) CHECK(av_d3d_SetConstantBuffers(wire, 0u, 0u, 1u, &textured_constants));
        if (misuse == 2u) CHECK(av_d3d_SetIndexBuffer(wire, texture, format_r16_uint, 0u));
        if (misuse == 3u) CHECK(av_d3d_DrawInstancedIndirect(wire, texture, 0u));
        if (misuse == 4u) CHECK(av_d3d_DrawIndexedInstancedIndirect(wire, texture, 0u));
        CHECK(av_d3d_Finish11(wire, &removed));
        CHECK_EQ(removed, driver_internal_error);
    }
    CHECK_EQ(wire.refused(), 0u);
    av::D3dObjectTable &objects = av::D3dBackendProbe::objects(backend);
    CHECK(objects.find(texture, av::D3dObjectKind::buffer) == nullptr);
    CHECK(objects.find(texture, av::D3dObjectKind::texture) != nullptr);
    CHECK(objects.find(vertex_buffer, av::D3dObjectKind::buffer) != nullptr);
    CHECK(objects.find(vertex_buffer, av::D3dObjectKind::texture) == nullptr);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d_backend_device, a_view_naming_elements_mips_or_slices_its_resource_has_not_got_never_reaches_the_host)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    constexpr std::uint32_t texture = 1u;
    constexpr std::uint32_t vertex_buffer = 3u;
    constexpr std::uint32_t srv_buffer = 1u;
    constexpr std::uint32_t srv_texture2d = 4u;
    constexpr std::uint32_t format_r32_float = 41u;
    constexpr std::uint32_t every = 0xFFFFFFFFu;

    std::uint32_t hresult = 1u, level = 0u, removed = 1u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    make_triangle(wire);
    ViewDesc whole_texture = {};
    whole_texture.resource = texture;
    whole_texture.format = format_b8g8r8a8;
    whole_texture.dimension = srv_texture2d;
    whole_texture.args[1] = every;
    CHECK(av_d3d_CreateShaderResourceView(wire, 30u, whole_texture));
    ViewDesc first_vertex = {};
    first_vertex.resource = vertex_buffer;
    first_vertex.format = format_r32_float;
    first_vertex.dimension = srv_buffer;
    first_vertex.args[1] = 1u;
    CHECK(av_d3d_CreateShaderResourceView(wire, 31u, first_vertex));
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);

    ViewDesc past_mip = whole_texture;
    past_mip.args[0] = 5u;
    ViewDesc past_elements = first_vertex;
    past_elements.args[0] = 0x10000000u;
    past_elements.args[1] = 16u;
    ViewDesc past_target = {};
    past_target.resource = texture;
    past_target.format = format_b8g8r8a8;
    past_target.dimension = rtv_texture2d;
    past_target.args[0] = 1u;
    for (std::uint32_t misuse = 0u; misuse < 3u; misuse++) {
        CHECK(av_d3d_CreateDevice11(wire, 10u + misuse, 0u, 0u, &hresult, &level));
        CHECK_EQ(hresult, 0u);
        if (misuse == 0u) CHECK(av_d3d_CreateShaderResourceView(wire, 40u + misuse, past_mip));
        if (misuse == 1u) CHECK(av_d3d_CreateShaderResourceView(wire, 40u + misuse, past_elements));
        if (misuse == 2u) CHECK(av_d3d_CreateRenderTargetView(wire, 40u + misuse, past_target));
        CHECK(av_d3d_Finish11(wire, &removed));
        CHECK_EQ(removed, driver_internal_error);
    }
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d_backend_device, a_read_returns_what_its_resource_holds_now_at_every_shape_and_in_two_pieces)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);

    const ReadTarget twin_a = {1u, 0u, 64u, 64u, 1u, false};
    const ReadTarget twin_b = {2u, 0u, 64u, 64u, 1u, false};
    const ReadTarget buffer = {3u, 0u, 4096u, 1u, 1u, true};
    const ReadTarget mip = {4u, 1u, 16u, 16u, 1u, false};
    const ReadTarget volume = {5u, 0u, 8u, 8u, 4u, false};
    const ReadTarget *const targets[] = {&twin_a, &twin_b, &buffer, &mip, &volume};
    for (const ReadTarget *target : targets) create_target(wire, *target, target == &mip ? 2u : 1u);
    CHECK_EQ(wire.refused(), 0u);

    for (std::uint32_t round = 0u; round < 4u; round++) {
        for (std::uint32_t index = 0u; index < 5u; index++) write_target(wire, *targets[index], round * 8u + index);
        for (std::uint32_t index = 0u; index < 5u; index++) read_target(wire, *targets[index], round * 8u + index);
    }

    ReadTarget others[6] = {};
    for (std::uint32_t index = 0u; index < 6u; index++) {
        others[index] = {10u + index, 0u, 8u + 4u * index, 8u, 1u, false};
        create_target(wire, others[index], 1u);
        write_target(wire, others[index], 100u + index);
        read_target(wire, others[index], 100u + index);
    }
    write_target(wire, twin_a, 200u);
    read_target(wire, twin_a, 200u);
    read_target(wire, others[0], 100u);

    write_target(wire, twin_b, 300u);
    read_target(wire, twin_b, 300u);
    pattern(twin_b.bytes(), 300u);
    constexpr std::uint64_t first_piece = 64u * 4u * 9u + 3u;
    std::uint32_t row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t first_read = 0u, second_read = 0u;
    std::memset(read_back, 0, sizeof read_back);
    CHECK(av_d3d_ReadSubresourceRange(wire, twin_b.id, 0u, 0u, &hresult, &row_pitch, &depth_pitch, read_back,
                                      first_piece, &first_read));
    CHECK(av_d3d_ReadSubresourceRange(wire, twin_b.id, 0u, first_piece, &hresult, &row_pitch, &depth_pitch,
                                      read_back + first_piece, sizeof read_back - first_piece, &second_read));
    CHECK_EQ(first_read + second_read, twin_b.bytes());
    CHECK(std::memcmp(read_back, written, twin_b.bytes()) == 0);
    CHECK_EQ(wire.refused(), 0u);

    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
}

TEST(d3d_backend_device, a_tile_mapped_and_filled_reads_back_through_a_copy_to_a_buffer)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    Caps11 caps = {};
    static FormatCaps formats[256];
    std::uint64_t answered = 0u;
    CHECK(av_d3d_QueryCaps11(wire, &caps, formats, sizeof(formats), &answered));
    CHECK(caps.max_gpu_va_bits_per_resource >= 31u && caps.max_gpu_va_bits_per_resource <= 64u);
    constexpr std::uint32_t format_b8g8r8a8_unorm = 87u;
    constexpr std::uint32_t four_samples = 1u;
    CHECK(answered / sizeof(formats[0]) > format_b8g8r8a8_unorm);
    CHECK(formats[format_b8g8r8a8_unorm].quality_levels[four_samples] >= 1u);
    if (caps.tiled_resources_tier == 0u) {
        std::fprintf(stderr, "this GPU has no sparse binding under DXVK: nothing judged\n");
        backend.shut_down();
        return;
    }
    constexpr std::uint32_t tile_bytes = av::D3d11Tiles::tile_bytes;
    constexpr std::uint32_t pool_bit = 0x20000u;
    constexpr std::uint32_t tiled_bit = 0x40000u;
    constexpr std::uint32_t format_r8g8b8a8 = 28u;
    constexpr std::uint32_t linear_to_tiled = 0x2u;
    constexpr std::uint32_t tiled_to_linear = 0x4u;
    ResourceDesc pool = {};
    pool.dimension = 1u;
    pool.width = 2u * tile_bytes;
    pool.misc_flags = pool_bit;
    CHECK(av_d3d_CreateResource(wire, 1u, pool, 0u, 0u, 0u));
    ResourceDesc tiled = {};
    tiled.dimension = 3u;
    tiled.width = 128u;
    tiled.height = 128u;
    tiled.depth_or_array = 1u;
    tiled.mip_levels = 1u;
    tiled.format = format_r8g8b8a8;
    tiled.sample_count = 1u;
    tiled.misc_flags = tiled_bit;
    CHECK(av_d3d_CreateResource(wire, 2u, tiled, 0u, 0u, 0u));
    ResourceDesc linear = {};
    linear.dimension = 1u;
    linear.width = tile_bytes;
    CHECK(av_d3d_CreateResource(wire, 3u, linear, 0u, 0u, 0u));
    CHECK_EQ(wire.refused(), 0u);

    std::uint32_t tiles = 0u, packed_mips = 7u, packed_tiles = 7u;
    CHECK(av_d3d_ResourceTiling11(wire, 2u, &tiles, &packed_mips, &packed_tiles));
    CHECK_EQ(tiles, 1u);
    CHECK_EQ(packed_mips, 0u);
    CHECK_EQ(packed_tiles, 0u);

    const TileRegion region = {{0u, 0u, 0u, 0u}, {1u, 0u, 0u, 0u, 0u}};
    const TileRange  range = {0u, 1u, 1u};
    CHECK(av_d3d_UpdateTileMappings11(wire, 2u, 1u, &region, 1u, 1u, &range, 0u));
    static std::uint8_t pattern[tile_bytes];
    for (std::uint32_t index = 0u; index < tile_bytes; index++) pattern[index] = static_cast<std::uint8_t>(index * 7u + 3u);
    CHECK(av_d3d_UpdateTiles11(wire, 2u, region.start, region.size, 0u, pattern, sizeof(pattern)));
    CHECK(av_d3d_CopyTiles11(wire, 2u, region.start, region.size, 3u, 0u, tiled_to_linear));
    ResourceDesc half = {};
    half.dimension = 1u;
    half.width = tile_bytes / 2u;
    CHECK(av_d3d_CreateResource(wire, 4u, half, 0u, 0u, 0u));
    static std::uint8_t back[tile_bytes / 2u];
    for (std::uint32_t part = 0u; part < 2u; part++) {
        const Box piece = {part * tile_bytes / 2u, 0u, 0u, (part + 1u) * tile_bytes / 2u, 1u, 1u};
        CHECK(av_d3d_CopySubresourceRegion(wire, 4u, 0u, 0u, 0u, 0u, 3u, 0u, 1u, piece, 0u));
        std::uint32_t row_pitch = 0u, depth_pitch = 0u;
        std::uint64_t read = 0u;
        CHECK(av_d3d_ReadSubresource(wire, 4u, 0u, &hresult, &row_pitch, &depth_pitch, back, sizeof(back), &read));
        CHECK_EQ(hresult, 0u);
        CHECK_EQ(read, static_cast<std::uint64_t>(tile_bytes / 2u));
        CHECK(std::memcmp(pattern + part * tile_bytes / 2u, back, sizeof(back)) == 0);
    }
    CHECK_EQ(wire.refused(), 0u);

    const TileCoordinate whole_start = {0u, 0u, 0u, 0u};
    CHECK(av_d3d_CopyTileMappings11(wire, 2u, whole_start, 2u, whole_start, region.size, 0u));
    CHECK(av_d3d_ResizeTilePool11(wire, 1u, tile_bytes));
    CHECK(av_d3d_TiledResourceBarrier11(wire, 2u, 3u));
    CHECK(av_d3d_CopyTiles11(wire, 2u, region.start, region.size, 3u, 0u, linear_to_tiled));
    CHECK_EQ(wire.refused(), 0u);

    const TileRegion empty = {{0u, 0u, 0u, 0u}, {0u, 0u, 0u, 0u, 0u}};
    CHECK(av_d3d_UpdateTileMappings11(wire, 2u, 1u, &empty, 1u, 1u, &range, 0u));
    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, driver_internal_error);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

namespace {

// A driver may reuse a vertex shader invocation for a vertex it already shaded (NVIDIA shades a triangle once
// across a draw and its instances), so VSInvocations is bounded by IAVertices rather than equal to it.
bool vertex_shader_ran_within(const std::uint64_t *counts)
{
    return counts[2] >= 1u && counts[2] <= counts[0];
}

// Lavapipe answers vkGetQueryPoolResults on the caller's thread without its queue lock, after a QueueWaitIdle that
// a submission arriving just after it escapes (lvp_query.c in Mesa 26.2 and on main): a pipeline statistics query
// whose begin that submission has run and whose end it has not is answered as available, with the counts it began
// with. An event ended after the query signals only once the query's end has run, so the counts read after it are
// the query's own.
void read_statistics_once_the_device_passed_them(av::D3dLoopback &wire, std::uint32_t statistics, std::uint32_t event,
                                                 std::uint64_t (&counts)[16], std::uint64_t &answered)
{
    constexpr int patience = 5000;
    CHECK(av_d3d_EndQuery(wire, event));
    std::uint32_t passed = 0u, ready = 0u;
    for (int attempt = 0; attempt < patience && ready == 0u; attempt++)
        CHECK(av_d3d_GetQueryData(wire, event, 0u, &ready, &passed, sizeof(passed), &answered));
    CHECK_EQ(ready, 1u);
    CHECK_EQ(passed, 1u);
    ready = 0u;
    for (int attempt = 0; attempt < patience && ready == 0u; attempt++)
        CHECK(av_d3d_GetQueryData(wire, statistics, 0u, &ready, counts, sizeof(counts), &answered));
    CHECK_EQ(ready, 1u);
}

}

TEST(d3d_backend_device, a_pipeline_statistics_query_counts_the_vertices_and_primitives_of_the_draw_it_brackets)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    bind_triangle(wire);
    constexpr std::uint32_t query_event = 0u, query_pipeline_statistics = 4u;
    CHECK(av_d3d_CreateQuery(wire, 50u, query_pipeline_statistics, 0u));
    CHECK(av_d3d_CreateQuery(wire, 51u, query_event, 0u));
    CHECK(av_d3d_BeginQuery(wire, 50u));
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK(av_d3d_EndQuery(wire, 50u));
    std::uint64_t counts[16] = {};
    std::uint64_t answered = 0u;
    read_statistics_once_the_device_passed_them(wire, 50u, 51u, counts, answered);
    CHECK_EQ(answered, 88u);
    CHECK_EQ(counts[0], 3u);
    CHECK_EQ(counts[1], 1u);
    CHECK(vertex_shader_ran_within(counts));
    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    backend.shut_down();
}

TEST(d3d_backend_device, a_pipeline_statistics_query_counts_every_draw_it_brackets_instanced_ones_too)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    bind_triangle(wire);
    constexpr std::uint32_t query_event = 0u, query_pipeline_statistics = 4u;
    CHECK(av_d3d_CreateQuery(wire, 50u, query_pipeline_statistics, 0u));
    CHECK(av_d3d_CreateQuery(wire, 51u, query_event, 0u));
    CHECK(av_d3d_BeginQuery(wire, 50u));
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK(av_d3d_DrawInstanced(wire, 3u, 2u, 0u, 0u));
    CHECK(av_d3d_EndQuery(wire, 50u));
    std::uint64_t counts[16] = {};
    std::uint64_t answered = 0u;
    read_statistics_once_the_device_passed_them(wire, 50u, 51u, counts, answered);
    CHECK_EQ(counts[0], 9u);
    CHECK_EQ(counts[1], 3u);
    CHECK(vertex_shader_ran_within(counts));
    backend.shut_down();
}

namespace {

std::atomic<std::uint32_t> batch_wakes{0u};

void count_batch_wake(void *count)
{
    static_cast<std::atomic<std::uint32_t> *>(count)->fetch_add(1u);
}

}

namespace {

void pause_milliseconds(long milliseconds)
{
    const timespec pause = {0, milliseconds * 1000000};
    nanosleep(&pause, nullptr);
}

bool settles(av::D3dBackend &backend, bool polling)
{
    std::uint64_t marked = 0u, reached = 0u;
    for (std::uint32_t tries = 0u; tries < 2000u; tries++) {
        if (polling) static_cast<void>(backend.poll());
        backend.gpu_progress(marked, reached);
        if (marked >= 1u && reached == marked) return true;
        pause_milliseconds(1);
    }
    return false;
}

// The worker is woken from the fence's thread after the fence completes, or from the retry timer after a poll, so the
// wake may follow the completion or poll the row saw.
bool woken_past(std::uint32_t wakes)
{
    for (std::uint32_t tries = 0u; tries < 2000u && batch_wakes.load() <= wakes; tries++) pause_milliseconds(1);
    return batch_wakes.load() > wakes;
}

}

TEST(d3d_backend_device, a_batch_left_unsignalled_stays_outstanding_until_the_idle_worker_signals_it)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    bind_triangle(wire);
    // Flushed and complete before the wake is bound, the setup leaves the draw's batch no deferral budget to share and
    // the worker no fence of its own to be woken by, however long the setup took.
    CHECK(av_d3d_Flush11(wire));
    CHECK(settles(backend, false));
    batch_wakes = 0u;
    backend.bind_signal(&count_batch_wake, &batch_wakes);
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK_EQ(wire.refused(), 0u);
    std::uint64_t marked = 0u, reached = 0u;
    backend.gpu_progress(marked, reached);
    CHECK(reached < marked);
    pause_milliseconds(20);
    backend.gpu_progress(marked, reached);
    CHECK(reached < marked);
    CHECK(settles(backend, true));
    CHECK(woken_past(0u));
    const std::uint32_t wakes = batch_wakes.load();
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    // A poll within a millisecond of the batch's end leaves it unsignalled and asks the worker back, a later one signals
    // it: which one this is, the host's scheduler decides. Either ends in a wake, and only the first needs more polls.
    const bool asked_back = backend.poll();
    CHECK(woken_past(wakes));
    CHECK(settles(backend, asked_back));
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d_backend_device, a_flushed_batch_is_signalled_at_once_and_wakes_the_worker_without_being_polled_for)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    batch_wakes = 0u;
    backend.bind_signal(&count_batch_wake, &batch_wakes);
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    bind_triangle(wire);
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK(av_d3d_Flush11(wire));
    CHECK_EQ(wire.refused(), 0u);
    CHECK(settles(backend, false));
    CHECK(woken_past(0u));
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d_backend_device, a_batch_a_guest_kernel_packet_waits_for_is_signalled_at_once_though_nothing_in_it_asks)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    bind_triangle(wire);
    CHECK(av_d3d_Flush11(wire));
    CHECK(settles(backend, false));
    batch_wakes = 0u;
    backend.bind_signal(&count_batch_wake, &batch_wakes);
    // The same draw alone stays outstanding until the worker has idled; awaited, it completes with no poll at all.
    wire.await_batches();
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK_EQ(wire.refused(), 0u);
    CHECK(woken_past(0u));
    std::uint64_t marked = 0u, reached = 0u;
    backend.gpu_progress(marked, reached);
    CHECK_EQ(reached, marked);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d_backend_device, work_left_unsignalled_past_its_budget_is_signalled_by_the_next_batch)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    bind_triangle(wire);
    CHECK(av_d3d_Flush11(wire));
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    pause_milliseconds(10);
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK_EQ(wire.refused(), 0u);
    CHECK(settles(backend, false));
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d_backend_device, a_stream_output_with_no_shader_is_a_pass_through_geometry_shader)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    constexpr std::uint32_t position = 1u;
    constexpr std::uint32_t float_type = 3u;
    av::d3d::PassthroughGeometryShader shader(av::d3d::PassthroughPrimitive::point);
    CHECK(shader.add(0u, 0xFu, position));
    CHECK(shader.add(1u, 0xFu, 0u));
    const std::uint32_t *const tokens = shader.tokens();
    CHECK(tokens != nullptr);
    const SignatureEntry signature[2] = {{position, 0u, 0xFu, float_type, 0u, 0u}, {0u, 1u, 0xFu, float_type, 0u, 0u}};
    const StreamOutEntry streamed[1] = {{0u, 0u, 1u, 0xFu}};
    const std::uint32_t  stride = 16u;
    constexpr std::uint32_t stage_geometry = 3u, made = 50u, no_rasterized_stream = 0xFFFFFFFFu;
    CHECK(av_d3d_CreateShader(wire, made, stage_geometry, 2u, signature, 2u, signature, 0u, nullptr, 1u, streamed, 1u,
                              &stride, no_rasterized_stream, tokens, shader.bytes()));
    CHECK(av_d3d_Finish11(wire, &hresult));
    CHECK(av::D3dBackendProbe::objects(backend).find(made, av::D3dObjectKind::geometry_shader) != nullptr);
    CHECK_EQ(wire.refused(), 0u);
}

namespace {

void stream_vertices_as(av::d3d::PassthroughPrimitive primitive, std::uint32_t topology, bool append = false, bool draw_auto = false)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    av::d3d::PassthroughGeometryShader shader(primitive);
    for (std::uint32_t index = 0u; index < triangle_vs::outputs_count; index++)
        CHECK(shader.add(triangle_vs::outputs[index].register_index, triangle_vs::outputs[index].mask,
                         triangle_vs::outputs[index].system_value));
    const std::uint32_t *const tokens = shader.tokens();
    const StreamOutEntry streamed[2] = {{0u, 0u, 0u, 0xFu}, {0u, 0u, 1u, 0xFu}};
    const std::uint32_t  stride = 32u;
    constexpr std::uint32_t stage_geometry = 3u, gs = 50u, out = 60u, no_rasterized_stream = 0xFFFFFFFFu;
    CHECK(av_d3d_CreateShader(wire, gs, stage_geometry, triangle_vs::outputs_count, triangle_vs::outputs,
                              triangle_vs::outputs_count, triangle_vs::outputs, 0u, nullptr, 2u, streamed, 1u, &stride,
                              no_rasterized_stream, tokens, shader.bytes()));
    ResourceDesc buffer = {};
    buffer.dimension = 1u;
    const std::uint32_t passes = append ? 2u : 1u;
    buffer.width = passes * 3u * stride;
    buffer.bind_flags = draw_auto ? 0x11u : 0x10u;
    CHECK(av_d3d_CreateResource(wire, out, buffer, 0u, 0u, 0u));
    bind_triangle(wire);
    CHECK(av_d3d_SetTopology(wire, topology));
    CHECK(av_d3d_SetShader(wire, stage_geometry, gs));
    const StreamOutTarget target = {out, 0u};
    CHECK(av_d3d_SetStreamOutTargets(wire, 1u, &target));
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    if (append) {
        const StreamOutTarget appended = {out, 0xFFFFFFFFu};
        CHECK(av_d3d_SetStreamOutTargets(wire, 1u, &appended));
        CHECK(av_d3d_Draw(wire, 3u, 0u));
    }
    if (draw_auto) {
        CHECK(av_d3d_SetStreamOutTargets(wire, 0u, nullptr));
        CHECK(av_d3d_SetShader(wire, stage_geometry, 0u));
        const VertexBufferBinding from_stream = {out, stride, 0u};
        CHECK(av_d3d_SetVertexBuffers(wire, 0u, 1u, &from_stream));
        CHECK(av_d3d_DrawAuto(wire));
        std::uint32_t removed_by_draw_auto = 1u;
        CHECK(av_d3d_Finish11(wire, &removed_by_draw_auto));
        CHECK_EQ(removed_by_draw_auto, 0u);
    }
    static float streamed_out[2u * 3u * 8u];
    std::uint32_t row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    CHECK(av_d3d_ReadSubresource(wire, out, 0u, &hresult, &row_pitch, &depth_pitch, streamed_out, sizeof streamed_out,
                                 &read));
    CHECK_EQ(hresult, 0u);
    const float expected[3u * 8u] = {-1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f,
                                     -1.0f, 1.0f,  0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f,
                                     0.0f,  1.0f,  0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f};
    std::uint32_t wrong = 0u;
    for (std::uint32_t index = 0u; index < passes * 3u * 8u; index++) {
        if (streamed_out[index] != expected[index % (3u * 8u)]) {
            if (wrong < 8u) std::fprintf(stderr, "float %u: %f, not %f\n", index, streamed_out[index], expected[index % (3u * 8u)]);
            wrong++;
        }
    }
    CHECK_EQ(wrong, 0u);
    CHECK_EQ(wire.refused(), 0u);
}

}

TEST(d3d_backend_device, a_stream_output_with_no_shader_streams_what_the_vertex_shader_wrote)
{ stream_vertices_as(av::d3d::PassthroughPrimitive::point, 1u); }

TEST(d3d_backend_device, a_stream_output_of_a_triangle_list_streams_every_vertex_through_the_triangle_variant)
{ stream_vertices_as(av::d3d::PassthroughPrimitive::triangle, 4u); }

TEST(d3d_backend_device, a_second_draw_with_the_append_offset_streams_after_the_first)
{ stream_vertices_as(av::d3d::PassthroughPrimitive::triangle, 4u, true); }

TEST(d3d_backend_device, a_draw_auto_over_what_the_stream_output_wrote_keeps_the_device)
{ stream_vertices_as(av::d3d::PassthroughPrimitive::triangle, 4u, false, true); }

TEST(d3d_backend_device, a_stream_output_of_a_triangle_strip_streams_every_vertex_through_the_triangle_variant)
{ stream_vertices_as(av::d3d::PassthroughPrimitive::triangle, 5u); }


namespace {

constexpr std::uint32_t four_stream_tokens[] = {0x00020050u, 0x000000c8u, 0x0100086au, 0x05000061u, 0x002010f2u, 0x00000001u, 0x00000000u, 0x00000001u, 0x0400005fu, 0x00201072u, 0x00000001u, 0x00000001u, 0x02000068u, 0x00000001u, 0x0100085du, 0x0300008fu, 0x00110000u, 0x00000000u, 0x0100085cu, 0x04000067u, 0x001020f2u, 0x00000000u, 0x00000001u, 0x03000065u, 0x00102072u, 0x00000001u, 0x0300008fu, 0x00110000u, 0x00000001u, 0x0100085cu, 0x04000067u, 0x001020f2u, 0x00000000u, 0x00000001u, 0x03000065u, 0x00102072u, 0x00000001u, 0x0300008fu, 0x00110000u, 0x00000002u, 0x0100085cu, 0x04000067u, 0x001020f2u, 0x00000000u, 0x00000001u, 0x03000065u, 0x00102072u, 0x00000001u, 0x0300008fu, 0x00110000u, 0x00000003u, 0x0100085cu, 0x04000067u, 0x001020f2u, 0x00000000u, 0x00000001u, 0x03000065u, 0x00102072u, 0x00000001u, 0x0200005eu, 0x0000000cu, 0x06000036u, 0x00102032u, 0x00000000u, 0x00201046u, 0x00000000u, 0x00000000u, 0x08000036u, 0x001020c2u, 0x00000000u, 0x00004002u, 0x00000000u, 0x00000000u, 0x00000000u, 0x3f800000u, 0x06000036u, 0x00102072u, 0x00000001u, 0x00201246u, 0x00000000u, 0x00000001u, 0x03000075u, 0x00110000u, 0x00000000u, 0x0b000038u, 0x00100032u, 0x00000000u, 0x00004002u, 0x3f000000u, 0x3f000000u, 0x00000000u, 0x00000000u, 0x00201046u, 0x00000000u, 0x00000000u, 0x05000036u, 0x00102032u, 0x00000000u, 0x00100046u, 0x00000000u, 0x08000036u, 0x001020c2u, 0x00000000u, 0x00004002u, 0x00000000u, 0x00000000u, 0x00000000u, 0x3f800000u, 0x06000036u, 0x00102072u, 0x00000001u, 0x00201496u, 0x00000000u, 0x00000001u, 0x03000075u, 0x00110000u, 0x00000001u, 0x10000032u, 0x00100032u, 0x00000000u, 0x00201046u, 0x00000000u, 0x00000000u, 0x00004002u, 0x3e800000u, 0x3e800000u, 0x00000000u, 0x00000000u, 0x00004002u, 0x3f000000u, 0xbf000000u, 0x00000000u, 0x00000000u, 0x05000036u, 0x00102032u, 0x00000000u, 0x00100046u, 0x00000000u, 0x08000036u, 0x001020c2u, 0x00000000u, 0x00004002u, 0x00000000u, 0x00000000u, 0x00000000u, 0x3f800000u, 0x06000036u, 0x00102072u, 0x00000001u, 0x00201926u, 0x00000000u, 0x00000001u, 0x03000075u, 0x00110000u, 0x00000002u, 0x0b000038u, 0x00100032u, 0x00000000u, 0x00004002u, 0x3f8ccccdu, 0x3f8ccccdu, 0x00000000u, 0x00000000u, 0x00201046u, 0x00000000u, 0x00000000u, 0x05000036u, 0x00102032u, 0x00000000u, 0x00100046u, 0x00000000u, 0x08000036u, 0x001020c2u, 0x00000000u, 0x00004002u, 0x00000000u, 0x00000000u, 0x00000000u, 0x3f800000u, 0x0c000000u, 0x00100072u, 0x00000000u, 0x00004002u, 0x3f800000u, 0x3f800000u, 0x3f800000u, 0x00000000u, 0x80201246u, 0x00000041u, 0x00000000u, 0x00000001u, 0x05000036u, 0x00102072u, 0x00000001u, 0x00100246u, 0x00000000u, 0x03000075u, 0x00110000u, 0x00000003u, 0x0100003eu};

}

TEST(d3d_backend_device, a_geometry_shader_streams_each_of_its_four_streams_to_its_own_buffer)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    SignatureEntry outputs[8] = {};
    StreamOutEntry streamed[8] = {};
    for (std::uint32_t stream = 0u; stream < 4u; stream++) {
        outputs[stream * 2u] = SignatureEntry{1u, 0u, 15u, 3u, 0u, stream};
        outputs[stream * 2u + 1u] = SignatureEntry{0u, 1u, 7u, 3u, 0u, stream};
        streamed[stream * 2u] = StreamOutEntry{stream, stream, 0u, 0xFu};
        streamed[stream * 2u + 1u] = StreamOutEntry{stream, stream, 1u, 0x7u};
    }
    const std::uint32_t strides[4] = {28u, 28u, 28u, 28u};
    constexpr std::uint32_t stage_geometry = 3u, gs = 50u, out = 60u, no_rasterized_stream = 0xFFFFFFFFu;
    CHECK(av_d3d_CreateShader(wire, gs, stage_geometry, triangle_vs::outputs_count, triangle_vs::outputs, 8u, outputs, 0u,
                              nullptr, 8u, streamed, 4u, strides, no_rasterized_stream, four_stream_tokens,
                              sizeof four_stream_tokens));
    CHECK_EQ(wire.refused(), 0u);
    ResourceDesc buffer = {};
    buffer.dimension = 1u;
    buffer.width = 3u * 28u;
    buffer.bind_flags = 0x10u;
    for (std::uint32_t stream = 0u; stream < 4u; stream++) CHECK(av_d3d_CreateResource(wire, out + stream, buffer, 0u, 0u, 0u));
    bind_triangle(wire);
    CHECK(av_d3d_SetTopology(wire, 1u));
    CHECK(av_d3d_SetShader(wire, stage_geometry, gs));
    const StreamOutTarget targets[4] = {{out, 0u}, {out + 1u, 0u}, {out + 2u, 0u}, {out + 3u, 0u}};
    CHECK(av_d3d_SetStreamOutTargets(wire, 4u, targets));
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK(av_d3d_SetStreamOutTargets(wire, 0u, nullptr));
    for (std::uint32_t stream = 0u; stream < 4u; stream++) {
        static float streamed_out[3u * 7u];
        std::uint32_t row_pitch = 0u, depth_pitch = 0u;
        std::uint64_t read = 0u;
        CHECK(av_d3d_ReadSubresource(wire, out + stream, 0u, &hresult, &row_pitch, &depth_pitch, streamed_out,
                                     sizeof streamed_out, &read));
        CHECK_EQ(hresult, 0u);
        float sum = 0.0f;
        for (const float value : streamed_out) sum += value < 0.0f ? -value : value;
        std::fprintf(stderr, "stream %u: sum %f first %f %f %f %f\n", stream, sum, streamed_out[0], streamed_out[1], streamed_out[2], streamed_out[3]);
        CHECK(sum > 0.0f);
    }
    CHECK_EQ(wire.refused(), 0u);
}

TEST(d3d_backend_device, a_draw_auto_of_each_stream_of_a_four_stream_output_draws_the_vertices_its_stream_wrote)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    SignatureEntry outputs[8] = {};
    StreamOutEntry streamed[8] = {};
    for (std::uint32_t stream = 0u; stream < 4u; stream++) {
        outputs[stream * 2u] = SignatureEntry{1u, 0u, 15u, 3u, 0u, stream};
        outputs[stream * 2u + 1u] = SignatureEntry{0u, 1u, 7u, 3u, 0u, stream};
        streamed[stream * 2u] = StreamOutEntry{stream, stream, 0u, 0xFu};
        streamed[stream * 2u + 1u] = StreamOutEntry{stream, stream, 1u, 0x7u};
    }
    const std::uint32_t strides[4] = {28u, 28u, 28u, 28u};
    constexpr std::uint32_t stage_geometry = 3u, gs = 50u, out = 60u, points = 70u, layout = 71u, statistics = 72u,
                            passed = 73u;
    constexpr std::uint32_t point_count = 24u, stride = 28u, rasterized_stream = 2u, format_r32g32b32 = 6u;
    CHECK(av_d3d_CreateShader(wire, gs, stage_geometry, triangle_vs::outputs_count, triangle_vs::outputs, 8u, outputs, 0u,
                              nullptr, 8u, streamed, 4u, strides, rasterized_stream, four_stream_tokens,
                              sizeof four_stream_tokens));
    Vertex ring[point_count] = {};
    for (std::uint32_t index = 0u; index < point_count; index++) {
        const float radius = 0.8f * (0.4f + static_cast<float>(index) * 0.025f);
        const float angle = static_cast<float>(index) * 0.9f;
        ring[index] = Vertex{radius * std::cos(angle), radius * std::sin(angle), static_cast<float>(index) / 24.0f, 0.5f, 1.0f, 1.0f};
    }
    ResourceDesc buffer = {};
    buffer.dimension = 1u;
    buffer.width = sizeof ring;
    buffer.bind_flags = bind_vertex;
    CHECK(av_d3d_CreateResource(wire, points, buffer, 0u, 0u, 0u));
    CHECK(av_d3d_UpdateSubresource(wire, points, 0u, 0u, Box{}, 0u, 0u, 0u, ring, sizeof ring));
    buffer.width = 2048u;
    buffer.bind_flags = 0x10u | bind_vertex;
    for (std::uint32_t stream = 0u; stream < 4u; stream++) CHECK(av_d3d_CreateResource(wire, out + stream, buffer, 0u, 0u, 0u));
    const InputElement streamed_layout[2] = {{0u, 0u, format_r32g32, 0u, 0u, 0u}, {0u, 16u, format_r32g32b32, 0u, 0u, 1u}};
    CHECK(av_d3d_CreateInputLayout(wire, layout, 2u, streamed_layout));
    constexpr std::uint32_t query_event = 0u, query_pipeline_statistics = 4u;
    CHECK(av_d3d_CreateQuery(wire, statistics, query_pipeline_statistics, 0u));
    CHECK(av_d3d_CreateQuery(wire, passed, query_event, 0u));
    CHECK_EQ(wire.refused(), 0u);

    bind_triangle(wire);
    const VertexBufferBinding from_points = {points, sizeof(Vertex), 0u};
    CHECK(av_d3d_SetVertexBuffers(wire, 0u, 1u, &from_points));
    CHECK(av_d3d_SetTopology(wire, 1u));
    CHECK(av_d3d_SetShader(wire, stage_geometry, gs));
    const StreamOutTarget targets[4] = {{out, 0u}, {out + 1u, 0u}, {out + 2u, 0u}, {out + 3u, 0u}};
    CHECK(av_d3d_SetStreamOutTargets(wire, 4u, targets));
    CHECK(av_d3d_Draw(wire, point_count, 0u));
    CHECK(av_d3d_SetStreamOutTargets(wire, 0u, nullptr));
    CHECK(av_d3d_SetShader(wire, stage_geometry, 0u));
    static std::uint8_t pixels[size * size * 4u];
    std::uint32_t row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(hresult, 0u);
    std::uint32_t drawn = 0u;
    for (std::uint32_t y = 0u; y < size; y++)
        for (std::uint32_t x = 0u; x < size; x++) drawn += pixel(pixels, x, y) != 0xff0000ffu ? 1u : 0u;
    std::fprintf(stderr, "the stream output draw drew %u pixels, the centre is %08x\n", drawn,
                 pixel(pixels, size / 2u - 1u, size / 2u - 1u));
    CHECK(drawn >= point_count / 2u);
    CHECK_EQ(pixel(pixels, size / 2u - 1u, size / 2u - 1u), 0xff0000ffu);
    CHECK(av_d3d_SetInputLayout(wire, layout));
    for (std::uint32_t stream = 0u; stream < 4u; stream++) {
        const VertexBufferBinding from_stream = {out + stream, stride, 0u};
        CHECK(av_d3d_SetVertexBuffers(wire, 0u, 1u, &from_stream));
        CHECK(av_d3d_BeginQuery(wire, statistics));
        CHECK(av_d3d_DrawAuto(wire));
        CHECK(av_d3d_EndQuery(wire, statistics));
        std::uint64_t counts[16] = {};
        std::uint64_t answered = 0u;
        read_statistics_once_the_device_passed_them(wire, statistics, passed, counts, answered);
        std::fprintf(stderr, "draw auto of stream %u: %llu vertices\n", stream, static_cast<unsigned long long>(counts[0]));
        CHECK_EQ(counts[0], static_cast<std::uint64_t>(point_count));
    }
    CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(hresult, 0u);
    std::fprintf(stderr, "after the draws auto the centre is %08x\n", pixel(pixels, size / 2u - 1u, size / 2u - 1u));
    CHECK_EQ(pixel(pixels, size / 2u - 1u, size / 2u - 1u), 0xff0000ffu);
    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
}


namespace {

constexpr std::uint32_t rov_tokens[] = {0x00000050u, 0x0000004au, 0x0100086au, 0x0402189cu, 0x0011e000u, 0x00000001u, 0x00005555u, 0x04002064u, 0x00101032u, 0x00000000u, 0x00000001u, 0x03001062u, 0x00101012u, 0x00000001u, 0x03000065u, 0x001020f2u, 0x00000000u, 0x02000068u, 0x00000002u, 0x0500001cu, 0x001000f2u, 0x00000000u, 0x00101546u, 0x00000000u, 0x890000a3u, 0x800000c2u, 0x00155543u, 0x00100012u, 0x00000001u, 0x00100fc6u, 0x00000000u, 0x0011ee46u, 0x00000001u, 0x09000032u, 0x00100022u, 0x00000001u, 0x0010100au, 0x00000001u, 0x00004001u, 0x3f333333u, 0x00004001u, 0x3e99999au, 0x07000038u, 0x00100022u, 0x00000001u, 0x0010001au, 0x00000001u, 0x00004001u, 0x3eb33333u, 0x09000032u, 0x00100012u, 0x00000001u, 0x0010000au, 0x00000001u, 0x00004001u, 0x3f000000u, 0x0010001au, 0x00000001u, 0x070000a4u, 0x0011e0f2u, 0x00000001u, 0x00100e46u, 0x00000000u, 0x00100006u, 0x00000001u, 0x08000036u, 0x001020f2u, 0x00000000u, 0x00004002u, 0x00000000u, 0x00000000u, 0x00000000u, 0x3f800000u, 0x0100003eu};

}

TEST(d3d_backend_device, a_rasterizer_ordered_view_blends_overlapping_triangles_in_draw_order)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    constexpr std::uint32_t layers = 6u, format_r32_float = 41u, bind_unordered = 0x80u, uav_texture2d = 4u;
    ResourceDesc texture = {};
    texture.dimension = 3u;
    texture.width = size;
    texture.height = size;
    texture.depth_or_array = 1u;
    texture.mip_levels = 1u;
    texture.format = format_r32_float;
    texture.sample_count = 1u;
    texture.bind_flags = bind_unordered;
    CHECK(av_d3d_CreateResource(wire, 20u, texture, 0u, 0u, 0u));
    ViewDesc uav = {};
    uav.resource = 20u;
    uav.format = format_r32_float;
    uav.dimension = uav_texture2d;
    CHECK(av_d3d_CreateUnorderedAccessView(wire, 21u, uav));
    const SignatureEntry rov_inputs[2] = {{1u, 0u, 15u, 3u, 0u, 0u}, {0u, 1u, 15u, 3u, 0u, 0u}};
    const SignatureEntry rov_outputs[1] = {{0u, 0u, 15u, 3u, 0u, 0u}};
    CHECK(av_d3d_CreateShader(wire, 22u, 4u, 2u, rov_inputs, 1u, rov_outputs, 0u, nullptr, 0u, nullptr, 0u, nullptr,
                              0xffffffffu, rov_tokens, sizeof rov_tokens));
    Vertex vertices[3u * layers] = {};
    for (std::uint32_t layer = 0u; layer < layers; layer++) {
        const float radius = 0.9f - 0.08f * float(layer);
        for (std::uint32_t corner = 0u; corner < 3u; corner++) {
            const float angle = float(layer) * 0.7f - float(corner) * 2.0943951f;
            vertices[layer * 3u + corner] = Vertex{radius * std::cos(angle), radius * std::sin(angle), float(layer) * 0.19f, 0.0f, 0.0f, 1.0f};
        }
    }
    ResourceDesc buffer = {};
    buffer.dimension = 1u;
    buffer.width = sizeof vertices;
    buffer.bind_flags = bind_vertex;
    CHECK(av_d3d_CreateResource(wire, 23u, buffer, 0u, 0u, 0u));
    CHECK(av_d3d_UpdateSubresource(wire, 23u, 0u, 0u, Box{}, 0u, 0u, 0u, vertices, sizeof vertices));
    const std::uint32_t targets[1] = {2u};
    const UavBinding uavs[1] = {{21u, 0xFFFFFFFFu}};
    CHECK(av_d3d_SetRenderTargets(wire, 1u, targets, 0u, 1u, 1u, uavs));
    const Viewport viewport = {0.0f, 0.0f, float(size), float(size), 0.0f, 1.0f};
    CHECK(av_d3d_SetViewports(wire, 1u, &viewport));
    CHECK(av_d3d_SetInputLayout(wire, 7u));
    const VertexBufferBinding binding = {23u, sizeof(Vertex), 0u};
    CHECK(av_d3d_SetVertexBuffers(wire, 0u, 1u, &binding));
    CHECK(av_d3d_SetTopology(wire, topology_triangles));
    CHECK(av_d3d_SetShader(wire, 0u, 5u));
    CHECK(av_d3d_SetShader(wire, 4u, 22u));
    CHECK(av_d3d_Draw(wire, 3u * layers, 0u));
    static float result[size * size];
    std::uint32_t row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    CHECK(av_d3d_ReadSubresource(wire, 20u, 0u, &hresult, &row_pitch, &depth_pitch, result, sizeof result, &read));
    CHECK_EQ(hresult, 0u);
    std::uint32_t wrong = 0u, judged = 0u;
    for (std::uint32_t y = 0u; y < size; y++)
        for (std::uint32_t x = 0u; x < size; x++) {
            const float px = (float(x) + 0.5f) / float(size) * 2.0f - 1.0f, py = 1.0f - (float(y) + 0.5f) / float(size) * 2.0f;
            float expected = 0.0f;
            bool near_edge = false;
            for (std::uint32_t layer = 0u; layer < layers; layer++) {
                float d[3];
                for (std::uint32_t corner = 0u; corner < 3u; corner++) {
                    const Vertex &a = vertices[layer * 3u + corner], &b = vertices[layer * 3u + (corner + 1u) % 3u];
                    d[corner] = (b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x);
                }
                for (const float value : d) near_edge = near_edge || std::fabs(value) < 0.05f;
                const bool inside = (d[0] > 0 && d[1] > 0 && d[2] > 0) || (d[0] < 0 && d[1] < 0 && d[2] < 0);
                if (inside) expected = expected * 0.5f + 0.35f * (0.3f + 0.7f * float(layer) * 0.19f);
            }
            if (near_edge) continue;
            judged++;
            if (std::fabs(result[y * size + x] - expected) > 1e-4f) wrong++;
        }
    std::fprintf(stderr, "rov: %u of %u judged pixels wrong\n", wrong, judged);
    CHECK_EQ(wrong, 0u);
    CHECK_EQ(wire.refused(), 0u);
}

TEST(d3d_backend_device, a_shared_surface_outlives_its_creator_until_the_guest_releases_it)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    constexpr std::uint64_t key = 0x5100000000000007ull;
    HeldBackend     held_creator(first_backend, rig.log), held_opener(second_backend, rig.log);
    av::D3dBackend &creator = held_creator.backend(), &opener = held_opener.backend();
    av::HostShares   &shares = shares_of(apis, device);
    av::SessionShares creator_shares, opener_shares;
    creator_shares.bind(shares, 1u, creator);
    opener_shares.bind(shares, 1u, opener);
    CHECK(creator.initialize(creator_shares, rig.imports, device));
    CHECK(opener.initialize(opener_shares, rig.imports, device));
    av::D3dLoopback made(creator, rig.imports), opening(opener, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(made, 1u, 0u, 0u, &hresult, &level));
    CHECK(av_d3d_CreateDevice11(opening, 1u, 0u, 0u, &hresult, &level));
    ResourceDesc surface = {};
    surface.dimension = 3u;
    surface.width = size;
    surface.height = size;
    surface.depth_or_array = 1u;
    surface.mip_levels = 1u;
    surface.format = format_b8g8r8a8;
    surface.sample_count = 1u;
    surface.bind_flags = bind_render_target;
    CHECK(av_d3d_CreateResource(made, 1u, surface, key, 0u, 0u));
    const std::uint32_t held = shares.live();

    ResourceDesc other = surface;
    other.width = size / 2u;
    CHECK(av_d3d_CreateResource(opening, 9u, other, key, 0u, 0u));
    CHECK_EQ(shares.live(), held);
    std::uint32_t found = 0u;
    ResourceDesc opened = {};
    CHECK(av_d3d_OpenResource(opening, 2u, key, 0u, &found, &opened));
    CHECK_EQ(found, 1u);
    CHECK_EQ(opened.width, size);

    CHECK(av_d3d_DestroyObject(made, 1u));
    creator_shares.end();
    creator.shut_down();
    CHECK(av_d3d_OpenResource(opening, 3u, key, 0u, &found, &opened));
    CHECK_EQ(found, 1u);
    CHECK_EQ(opened.width, size);

    shares.release(1u, key);
    device->retire_shares();
    CHECK_EQ(shares.live(), held - 1u);
    CHECK(av_d3d_OpenResource(opening, 4u, key, 0u, &found, &opened));
    CHECK_EQ(found, 0u);
    CHECK_EQ(opening.refused(), 0u);
    CHECK(opener.invariants_hold());
    opener_shares.end();
    opener.shut_down();
}

TEST(d3d_backend_device, a_surface_opened_read_only_keeps_what_its_owner_wrote_and_a_writable_open_writes)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    constexpr std::uint64_t key = 0x5100000000000009ull;
    constexpr std::uint32_t bind_shader_resource = 0x8u, srv_texture2d = 4u;
    HeldBackend     held_creator(first_backend, rig.log), held_opener(second_backend, rig.log);
    av::D3dBackend &creator = held_creator.backend(), &opener = held_opener.backend();
    av::HostShares   &shares = shares_of(apis, device);
    av::SessionShares creator_shares, opener_shares;
    creator_shares.bind(shares, 1u, creator);
    opener_shares.bind(shares, 1u, opener);
    CHECK(creator.initialize(creator_shares, rig.imports, device));
    CHECK(opener.initialize(opener_shares, rig.imports, device));
    av::D3dLoopback made(creator, rig.imports), opening(opener, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(made, 1u, 0u, 0u, &hresult, &level));
    CHECK(av_d3d_CreateDevice11(opening, 1u, 0u, 0u, &hresult, &level));
    ResourceDesc surface = {};
    surface.dimension = 3u;
    surface.width = size;
    surface.height = size;
    surface.depth_or_array = 1u;
    surface.mip_levels = 1u;
    surface.format = format_b8g8r8a8;
    surface.sample_count = 1u;
    surface.bind_flags = bind_render_target | bind_shader_resource;
    CHECK(av_d3d_CreateResource(made, 1u, surface, key, 0u, 0u));
    ViewDesc target = {};
    target.resource = 1u;
    target.format = format_b8g8r8a8;
    target.dimension = rtv_texture2d;
    CHECK(av_d3d_CreateRenderTargetView(made, 2u, target));
    CHECK(av_d3d_ClearRenderTargetView(made, 2u, Float4{{0.0f, 0.0f, 1.0f, 1.0f}}));

    std::uint32_t found = 0u;
    ResourceDesc opened = {};
    CHECK(av_d3d_OpenResource(opening, 2u, key, 1u, &found, &opened));
    CHECK_EQ(found, 1u);
    static std::uint8_t red[size * size * 4u];
    for (std::uint32_t at = 0u; at < sizeof(red); at += 4u) {
        red[at] = 0u;
        red[at + 1u] = 0u;
        red[at + 2u] = 255u;
        red[at + 3u] = 255u;
    }
    CHECK(av_d3d_UpdateSubresource(opening, 2u, 0u, 0u, Box{}, size * 4u, sizeof(red), 0u, red, sizeof(red)));
    ResourceDesc own = surface;
    own.bind_flags = bind_shader_resource;
    CHECK(av_d3d_CreateResource(opening, 5u, own, 0u, 0u, 0u));
    CHECK(av_d3d_UpdateSubresource(opening, 5u, 0u, 0u, Box{}, size * 4u, sizeof(red), 0u, red, sizeof(red)));
    CHECK(av_d3d_CopyResource(opening, 2u, 5u));
    CHECK(av_d3d_CopySubresourceRegion(opening, 2u, 0u, 0u, 0u, 0u, 5u, 0u, 0u, Box{}, 0u));
    CHECK(av_d3d_Discard(opening, 2u, 0u, nullptr));
    ViewDesc foreign = target;
    foreign.resource = 2u;
    CHECK(av_d3d_CreateRenderTargetView(opening, 6u, foreign));
    CHECK(av_d3d_ClearRenderTargetView(opening, 6u, Float4{{1.0f, 0.0f, 0.0f, 1.0f}}));
    ViewDesc reading = {};
    reading.resource = 2u;
    reading.format = format_b8g8r8a8;
    reading.dimension = srv_texture2d;
    reading.args[1] = 1u;
    CHECK(av_d3d_CreateShaderResourceView(opening, 7u, reading));
    CHECK(av_d3d_GenerateMips(opening, 7u));
    CHECK(av_d3d_CopyResource(opening, 5u, 2u));
    CHECK_EQ(opening.refused(), 0u);

    static std::uint8_t pixels[size * size * 4u];
    std::uint32_t row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    CHECK(av_d3d_ReadSubresource(made, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(hresult, 0u);
    std::uint32_t changed = 0u;
    for (std::uint32_t at = 0u; at < sizeof(pixels); at += 4u)
        if (pixels[at] != 255u || pixels[at + 1u] != 0u || pixels[at + 2u] != 0u || pixels[at + 3u] != 255u) changed++;
    CHECK_EQ(changed, 0u);
    // What the read-only open may do: its own copy of the surface holds the owner's pixels.
    CHECK(av_d3d_ReadSubresource(opening, 5u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(pixels[0], 255u);
    CHECK_EQ(pixels[2], 0u);

    CHECK(av_d3d_OpenResource(opening, 3u, key, 0u, &found, &opened));
    CHECK_EQ(found, 1u);
    CHECK(av_d3d_UpdateSubresource(opening, 3u, 0u, 0u, Box{}, size * 4u, sizeof(red), 0u, red, sizeof(red)));
    CHECK(av_d3d_ReadSubresource(made, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(pixels[0], 0u);
    CHECK_EQ(pixels[2], 255u);
    CHECK_EQ(opening.refused(), 0u);
    CHECK(opener.invariants_hold());
    opener_shares.end();
    creator_shares.end();
    opener.shut_down();
    creator.shut_down();
}

TEST(d3d_backend_device, each_device_of_a_session_draws_with_its_own_pipeline_state)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);

    std::uint32_t hresult = 1u, level = 0u, removed = 1u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    make_triangle(wire);
    bind_triangle(wire);
    CHECK(av_d3d_CreateDevice11(wire, 2u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d_Draw(wire, 3u, 0u));

    static std::uint8_t pixels[size * size * 4u];
    std::uint32_t row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(pixel(pixels, 4u, size / 2u), 0xff0000ffu);

    CHECK(av_d3d_SetShader(wire, 4u, 77u));
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, driver_internal_error);
    bind_triangle(wire);
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK(av_d3d_SelectDevice11(wire, 1u));
    CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(pixel(pixels, 4u, size / 2u), 0xff0000ffu);
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);

    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    const std::uint32_t tinted = pixel(pixels, 4u, size / 2u);
    CHECK_EQ(tinted & 0xff00ffffu, 0xff000000u);
    CHECK((tinted >> 16u & 0xffu) >= 0x7fu && (tinted >> 16u & 0xffu) <= 0x80u);

    CHECK(av_d3d_DestroyDevice11(wire, 2u));
    CHECK(av_d3d_SelectDevice11(wire, 2u));
    CHECK(av_d3d_ClearRenderTargetView(wire, 2u, Float4{{0.0f, 1.0f, 0.0f, 1.0f}}));
    CHECK(av_d3d_SelectDevice11(wire, 1u));
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(pixel(pixels, size - 4u, size / 2u), 0xff0000ffu);

    CHECK(av_d3d_CreateDevice11(wire, 3u, 0u, 0u, &hresult, &level));
    CHECK(av_d3d_DestroyDevice11(wire, 3u));
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    ResourceDesc buffer = {};
    buffer.dimension = 1u;
    buffer.width = 64u;
    buffer.bind_flags = bind_vertex;
    CHECK(av_d3d_CreateResource(wire, 20u, buffer, 0u, 0u, 0u));
    CHECK_EQ(wire.refused(), 0u);
    CHECK(!av_d3d_Draw(wire, 3u, 0u));
    CHECK_EQ(wire.refused(), 1u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
    CHECK(backend.invariants_hold());
}

TEST(d3d_backend_device, a_present_point_stages_the_frame_the_commands_before_it_drew)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    constexpr std::uint64_t shown = 0x5150u;
    av::HostHeap            surfaces_heap;
    av::SharedSurfaces      surfaces(surfaces_heap);
    HeldBackend             held(first_backend, rig.log);
    av::D3dBackend         &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device, nullptr, &surfaces));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u, removed = 1u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire, shown);
    bind_triangle(wire);
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK(av_d3d_PresentPoint(wire, 1u, 0u, 1u));
    CHECK(av_d3d_ClearRenderTargetView(wire, 2u, Float4{{1.0f, 0.0f, 0.0f, 1.0f}}));
    AvFrameView view = {};
    CHECK(surfaces.map(av::SurfacePoint(shown, 1u), 1000u, view));
    CHECK_EQ(view.width, size);
    CHECK_EQ(view.height, size);
    CHECK(view.row_pitch >= size * 4u);
    std::uint32_t edge = 0u;
    std::memcpy(&edge, view.pixels + (size / 2u) * view.row_pitch + (size - 4u) * 4u, sizeof edge);
    CHECK_EQ(edge, 0xff0000ffu);
    surfaces.unmap(av::SurfacePoint(shown, 1u));
    CHECK(!surfaces.map(av::SurfacePoint(shown, 1u), 0u, view));
    CHECK(av_d3d_PresentPoint(wire, 1u, 0u, 0u));
    CHECK(av_d3d_PresentPoint(wire, 1u, 0u, 0u));
    CHECK(av_d3d_PresentPoint(wire, 3u, 0u, 0u));
    ResourceDesc unshared_texture = {};
    unshared_texture.dimension = 3u;
    unshared_texture.width = size;
    unshared_texture.height = size;
    unshared_texture.depth_or_array = 1u;
    unshared_texture.mip_levels = 1u;
    unshared_texture.format = format_b8g8r8a8;
    unshared_texture.sample_count = 1u;
    unshared_texture.bind_flags = bind_render_target;
    CHECK(av_d3d_CreateResource(wire, 9u, unshared_texture, 0u, 0u, 0u));
    CHECK(av_d3d_PresentPoint(wire, 9u, 0u, 0u));
    CHECK(av_d3d_PresentPoint(wire, 3u, 0u, 2u));
    CHECK(!surfaces.map(av::SurfacePoint(shown, 2u), 0u, view));
    std::uint32_t found = 1u;
    ResourceDesc  opened = {};
    CHECK(av_d3d_OpenResource(wire, 10u, shown, 0u, &found, &opened));
    CHECK_EQ(found, 0u);
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(surfaces.invariants_hold());
}

TEST(d3d_backend_device, a_flip_of_a_shared_target_is_shown_through_its_copy)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    constexpr std::uint64_t key = 0x5100000000000009ull;
    HeldBackend       held(first_backend, rig.log);
    av::D3dBackend   &backend = held.backend();
    av::HostShares   &shares = shares_of(apis, device);
    av::SessionShares session;
    session.bind(shares, 1u, backend);
    CHECK(backend.initialize(session, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u, removed = 1u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    ResourceDesc target = {};
    target.dimension = 3u;
    target.width = size;
    target.height = size;
    target.depth_or_array = 1u;
    target.mip_levels = 1u;
    target.format = format_b8g8r8a8;
    target.sample_count = 1u;
    target.bind_flags = bind_render_target;
    CHECK(av_d3d_CreateResource(wire, 1u, target, key, 0u, 0u));
    av::D3dShares d3d_shares(shares);
    IUnknown *copy = d3d_shares.shown(1u, key);
    CHECK(copy == nullptr);
    CHECK(av_d3d_PresentPoint(wire, 1u, 0u, 0u));
    copy = d3d_shares.shown(1u, key);
    CHECK(copy != nullptr);
    CHECK(av_d3d_PresentPoint(wire, 1u, 0u, 0u));
    IUnknown *const again = d3d_shares.shown(1u, key);
    CHECK(again == copy);
    if (again != nullptr) again->Release();
    if (copy != nullptr) copy->Release();
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    session.end();
    backend.shut_down();
    shares.release(1u, key);
    device->retire_shares();
}

TEST(d3d_backend_device, a_flip_of_one_buffer_leaves_the_frame_another_buffer_of_its_chain_still_shows)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    constexpr std::uint64_t keys[2] = {0x510000000000000Aull, 0x510000000000000Bull};
    HeldBackend       held(first_backend, rig.log);
    av::D3dBackend   &backend = held.backend();
    av::HostShares   &shares = shares_of(apis, device);
    av::SessionShares session;
    session.bind(shares, 1u, backend);
    CHECK(backend.initialize(session, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u, removed = 1u, found = 1u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    ResourceDesc target = {};
    target.dimension = 3u;
    target.width = size;
    target.height = size;
    target.depth_or_array = 1u;
    target.mip_levels = 1u;
    target.format = format_b8g8r8a8;
    target.sample_count = 1u;
    target.bind_flags = bind_render_target;
    CHECK(av_d3d_CreateResource(wire, 1u, target, keys[0], 0u, 0u));
    CHECK(av_d3d_CreateResource(wire, 2u, target, keys[1], 0u, 0u));
    ViewDesc view = {};
    view.resource = 1u;
    view.format = format_b8g8r8a8;
    view.dimension = rtv_texture2d;
    CHECK(av_d3d_CreateRenderTargetView(wire, 3u, view));
    const std::uint32_t chain[2] = {1u, 2u};
    const Float4        colours[3] = {{{1.0f, 0.0f, 0.0f, 1.0f}}, {{0.0f, 1.0f, 0.0f, 1.0f}}, {{0.0f, 0.0f, 1.0f, 1.0f}}};
    const std::uint32_t texels[3] = {0xffff0000u, 0xff00ff00u, 0xff0000ffu};
    for (std::uint32_t frame = 0u; frame < 2u; frame++) {
        CHECK(av_d3d_ClearRenderTargetView(wire, 3u, colours[frame]));
        CHECK(av_d3d_PresentPoint(wire, 1u, 0u, 0u));
        CHECK(av_d3d_RotateResources11(wire, 2u, chain));
    }
    ResourceDesc opened = {};
    CHECK(av_d3d_OpenResource(wire, 10u, keys[0], 0u, &found, &opened));
    CHECK(av_d3d_OpenResource(wire, 11u, keys[1], 0u, &found, &opened));
    CHECK(av_d3d_ClearRenderTargetView(wire, 3u, colours[2]));
    CHECK(av_d3d_PresentPoint(wire, 1u, 0u, 0u));
    static std::uint8_t pixels[size * size * 4u];
    std::uint32_t row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    CHECK(av_d3d_ReadSubresource(wire, 10u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof pixels, &read));
    CHECK_EQ(pixel(pixels, 4u, 4u), texels[2]);
    CHECK(av_d3d_ReadSubresource(wire, 11u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof pixels, &read));
    CHECK_EQ(pixel(pixels, 4u, 4u), texels[1]);
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    session.end();
    backend.shut_down();
    shares.release(1u, keys[0]);
    shares.release(1u, keys[1]);
    device->retire_shares();
}

TEST(d3d_backend_device, what_the_host_has_no_memory_for_is_out_of_memory_to_the_guest)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    av::HostMemorySource *source = nullptr;
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++)
        if (apis.d3d11_device(index) == device) source = apis.memory_source(index);
    constexpr std::uint32_t out_of_memory = 0x8007000Eu;
    av::MockPlatform platform;
    {
        HeldBackend     held(first_backend, rig.log);
        av::D3dBackend &backend = held.backend();
        av::WatchedBlocksProbe::draw_from(av::D3dBackendProbe::blocks(backend), platform);
        av::SessionShares unshared;
        CHECK(backend.initialize(unshared, rig.imports, device));
        constexpr std::size_t region_bytes = 16u * 4096u;
        if (source != nullptr) source->honour_guest_pat();
        av::D3dLoopback wire(backend, rig.imports, source, source != nullptr ? region_bytes : 0u);

        std::uint32_t hresult = 0u, level = 0u, removed = 0u;
        platform.fail_allocation_at(1u);
        CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
        CHECK_EQ(hresult, out_of_memory);
        CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
        CHECK_EQ(hresult, 0u);
        make_triangle(wire);
        CHECK_EQ(wire.refused(), 0u);

        CHECK(av_d3d_CreateDevice11(wire, 2u, 0u, 0u, &hresult, &level));
        platform.fail_allocation_at(1u);
        ResourceDesc buffer = {};
        buffer.dimension = 1u;
        buffer.width = 64u;
        buffer.bind_flags = bind_vertex;
        for (std::uint32_t id = 100u; id < 200u && removed == 0u; id++) {
            CHECK(av_d3d_CreateResource(wire, id, buffer, 0u, 0u, 0u));
            CHECK(av_d3d_Finish11(wire, &removed));
        }
        CHECK_EQ(removed, out_of_memory);

        CHECK(av_d3d_CreateDevice11(wire, 3u, 0u, 0u, &hresult, &level));
        platform.fail_allocation_at(1u);
        const ConstantBufferBinding constants = {4u, 0u, 0u};
        CHECK(av_d3d_SetConstantBuffers(wire, 4u, 0u, 1u, &constants));
        CHECK(av_d3d_Finish11(wire, &removed));
        CHECK_EQ(removed, out_of_memory);

        CHECK(av_d3d_CreateDevice11(wire, 4u, 0u, 0u, &hresult, &level));
        ResourceDesc target = {};
        target.dimension = 3u;
        target.width = size;
        target.height = size;
        target.depth_or_array = 1u;
        target.mip_levels = 1u;
        target.format = format_b8g8r8a8;
        target.sample_count = 1u;
        target.bind_flags = bind_render_target;
        CHECK(av_d3d_CreateResource(wire, 30u, target, 0u, 0u, 0u));
        CHECK(av_d3d_Finish11(wire, &removed));
        CHECK_EQ(removed, 0u);
        platform.fail_allocation_at(1u);
        const std::uint32_t rotated[2] = {1u, 30u};
        CHECK(av_d3d_RotateResources11(wire, 2u, rotated));
        CHECK(av_d3d_Finish11(wire, &removed));
        CHECK_EQ(removed, out_of_memory);

        CHECK(av_d3d_CreateDevice11(wire, 5u, 0u, 0u, &hresult, &level));
        CHECK(av_d3d_SetShader(wire, 4u, 99u));
        CHECK(av_d3d_Finish11(wire, &removed));
        CHECK_EQ(removed, driver_internal_error);

        if (source != nullptr) {
            CHECK(wire.guest(0u) != nullptr);
            CHECK(av_d3d_CreateDevice11(wire, 6u, 0u, 0u, &hresult, &level));
            constexpr std::uint32_t query_event = 0u;
            CHECK(av_d3d_CreateQuery(wire, 40u, query_event, 0u));
            CHECK(av_d3d_BindQueryResults(wire, 0u, 4u));
            CHECK(av_d3d_Finish11(wire, &removed));
            CHECK_EQ(removed, 0u);
            platform.fail_allocation_at(1u);
            CHECK(av_d3d_EndQuery(wire, 40u));
            CHECK(av_d3d_Finish11(wire, &removed));
            CHECK_EQ(removed, out_of_memory);
        }
        CHECK_EQ(wire.refused(), 0u);
        CHECK(backend.invariants_hold());
        backend.shut_down();
    }
}

TEST(d3d_backend_device, memory_of_textures_just_destroyed_is_there_for_the_textures_made_next)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    av::VramLedger *ledger = nullptr;
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++)
        if (apis.d3d11_device(index) == device) ledger = apis.vram_ledger(index);
    if (ledger == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    constexpr std::uint32_t format_r8g8b8a8 = 28u, side = 4096u, render_target_bind = 0x20u, rounds = 6u;
    constexpr std::uint64_t texture_bytes = std::uint64_t{side} * side * 4u, pair = 2u;

    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    ResourceDesc desc = {};
    desc.dimension = 3u;
    desc.width = side;
    desc.height = side;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.format = format_r8g8b8a8;
    desc.sample_count = 1u;
    desc.bind_flags = render_target_bind;
    ViewDesc rtv = {};
    rtv.format = format_r8g8b8a8;
    rtv.dimension = rtv_texture2d;

    // Room for the pair and half a texture more: a second pair fits only once the first one's memory is back.
    av::VramBudgetSource *const followed = ledger->follow(nullptr);
    const std::uint64_t room = pair * texture_bytes + texture_bytes / 2u;
    const std::uint64_t held_back = ledger->admissible() > room ? ledger->admissible() - room : 0u;
    const bool          squeezed = held_back != 0u && ledger->take(held_back);
    CHECK(squeezed);
    for (std::uint32_t round = 0u; round < rounds && squeezed; round++) {
        const std::uint32_t first = 100u + round * 4u;
        for (std::uint32_t at = 0u; at < pair; at++) {
            CHECK(av_d3d_CreateResource(wire, first + at * 2u, desc, 0u, 0u, 0u));
            rtv.resource = first + at * 2u;
            CHECK(av_d3d_CreateRenderTargetView(wire, first + at * 2u + 1u, rtv));
            CHECK(av_d3d_ClearRenderTargetView(wire, first + at * 2u + 1u, Float4{{0.0f, 1.0f, 0.0f, 1.0f}}));
        }
        for (std::uint32_t at = 0u; at < pair * 2u; at++) CHECK(av_d3d_DestroyObject(wire, first + at));
    }
    CHECK_EQ(rig.sink.holding("the host made no resource"), 0u);
    if (squeezed) ledger->give(held_back);
    static_cast<void>(ledger->follow(followed));
}

TEST(d3d_backend_device, a_session_that_ends_leaves_none_of_its_memory_taken_on_a_device_nothing_else_draws_on)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    av::VramLedger *ledger = nullptr;
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++)
        if (apis.d3d11_device(index) == device) ledger = apis.vram_ledger(index);
    av::HostRamLedger *const host_ram = apis.host_ram_ledger();
    if (ledger == nullptr || host_ram == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    constexpr std::uint32_t format_r8g8b8a8 = 28u, side = 4096u, render_target_bind = 0x20u, textures = 16u;
    constexpr std::uint64_t texture_bytes = std::uint64_t{side} * side * 4u;

    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    ResourceDesc desc = {};
    desc.dimension = 3u;
    desc.width = side;
    desc.height = side;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.format = format_r8g8b8a8;
    desc.sample_count = 1u;
    desc.bind_flags = render_target_bind;
    ViewDesc rtv = {};
    rtv.format = format_r8g8b8a8;
    rtv.dimension = rtv_texture2d;

    const std::uint64_t before = ledger->used() + host_ram->used();
    for (std::uint32_t at = 0u; at < textures; at++) {
        CHECK(av_d3d_CreateResource(wire, 100u + at * 2u, desc, 0u, 0u, 0u));
        rtv.resource = 100u + at * 2u;
        CHECK(av_d3d_CreateRenderTargetView(wire, 101u + at * 2u, rtv));
        CHECK(av_d3d_ClearRenderTargetView(wire, 101u + at * 2u, Float4{{0.0f, 1.0f, 0.0f, 1.0f}}));
    }
    CHECK(ledger->used() + host_ram->used() >= before + textures * texture_bytes);
    backend.shut_down();

    // Nothing is sent from here on. The runtime may keep a few chunks ready for the next session; three quarters of
    // what the textures took has to come back on its own.
    const std::uint64_t kept_most = before + textures * texture_bytes / 4u;
    const auto          patience = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (ledger->used() + host_ram->used() > kept_most && std::chrono::steady_clock::now() < patience)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(ledger->used() + host_ram->used() <= kept_most);
}

TEST(d3d_backend_device, textures_a_copy_read_and_wrote_give_their_memory_back_once_destroyed)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    av::VramLedger *ledger = nullptr;
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++)
        if (apis.d3d11_device(index) == device) ledger = apis.vram_ledger(index);
    if (ledger == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    constexpr std::uint32_t format_r8g8b8a8 = 28u, width = 2048u, height = 1024u, shader_resource_bind = 0x8u;
    constexpr std::uint32_t pairs = 96u;
    constexpr std::uint64_t texture_bytes = std::uint64_t{width} * height * 4u;

    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    ResourceDesc desc = {};
    desc.dimension = 3u;
    desc.width = width;
    desc.height = height;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.format = format_r8g8b8a8;
    desc.sample_count = 1u;
    desc.bind_flags = shader_resource_bind;

    // No draw follows any of the copies: the runtime kept each copied texture until one did.
    const std::uint64_t before = ledger->used();
    for (std::uint32_t at = 0u; at < pairs; at++) {
        CHECK(av_d3d_CreateResource(wire, 100u, desc, 0u, 0u, 0u));
        CHECK(av_d3d_CreateResource(wire, 101u, desc, 0u, 0u, 0u));
        CHECK(av_d3d_CopyResource(wire, 101u, 100u));
        CHECK(av_d3d_DestroyObject(wire, 101u));
        CHECK(av_d3d_DestroyObject(wire, 100u));
        std::uint32_t removed = 1u;
        CHECK(av_d3d_Finish11(wire, &removed));
        CHECK_EQ(removed, 0u);
    }
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();

    // The runtime keeps one empty chunk of 256 MiB ready; the rest of the 1.5 GiB comes back.
    const std::uint64_t kept_most = before + std::uint64_t{pairs} * 2u * texture_bytes / 4u;
    const auto          patience = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (ledger->used() > kept_most && std::chrono::steady_clock::now() < patience)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(ledger->used() <= kept_most);
}

TEST(d3d_backend_device, a_resource_the_host_cannot_create_is_destroyed_without_removing_the_device)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports, nullptr, 0u);
    std::uint32_t hresult = 0u, level = 0u, removed = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    ResourceDesc target = {};
    target.dimension = 3u;
    target.width = size;
    target.height = size;
    target.depth_or_array = 1u;
    target.mip_levels = 1u;
    target.format = format_b8g8r8a8;
    target.sample_count = 3u;
    target.bind_flags = bind_render_target;
    CHECK(av_d3d_CreateResource(wire, 10u, target, 0u, 0u, 0u));
    CHECK(av_d3d_DestroyObject(wire, 10u));
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(av_d3d_DestroyObject(wire, 10u));
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, driver_internal_error);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d_backend_device, every_outstanding_resource_the_host_cannot_create_is_destroyed_without_removing_the_device)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports, nullptr, 0u);
    std::uint32_t hresult = 0u, level = 0u, removed = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    ResourceDesc target = {};
    target.dimension = 3u;
    target.width = size;
    target.height = size;
    target.depth_or_array = 1u;
    target.mip_levels = 1u;
    target.format = format_b8g8r8a8;
    target.sample_count = 3u;
    target.bind_flags = bind_render_target;
    constexpr std::uint32_t outstanding = 320u;
    for (std::uint32_t id = 10u; id < 10u + outstanding; id++) CHECK(av_d3d_CreateResource(wire, id, target, 0u, 0u, 0u));
    for (std::uint32_t id = 10u; id < 10u + outstanding; id++) CHECK(av_d3d_DestroyObject(wire, id));
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d_backend_device, a_staging_allocation_the_host_refuses_faults_its_session_and_not_the_device_others_share)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    constexpr std::uint32_t out_of_memory = 0x8007000Eu;
    av::HostRamLedger *const host = apis.host_ram_ledger();
    const std::uint64_t kept = host->budget();
    {
        HeldBackend     greedy(first_backend, rig.log);
        HeldBackend     bystander(second_backend, rig.log);
        av::SessionShares unshared_a, unshared_b;
        CHECK(greedy.backend().initialize(unshared_a, rig.imports, device));
        CHECK(bystander.backend().initialize(unshared_b, rig.imports, device));
        av::D3dLoopback greedy_wire(greedy.backend(), rig.imports);
        av::D3dLoopback bystander_wire(bystander.backend(), rig.imports);
        std::uint32_t hresult = 1u, level = 0u, removed = 1u;
        CHECK(av_d3d_CreateDevice11(greedy_wire, 1u, 0u, 0u, &hresult, &level));
        CHECK(av_d3d_CreateDevice11(bystander_wire, 1u, 0u, 0u, &hresult, &level));
        ResourceDesc buffer = {};
        buffer.dimension = 1u;
        buffer.width = 1u << 20u;
        buffer.bind_flags = bind_vertex;
        CHECK(av_d3d_CreateResource(greedy_wire, 100u, buffer, 0u, 0u, 0u));
        host->budget(av::MemorySqueeze::host_budget);
        static std::uint8_t bytes[4096u];
        const Box head = {0u, 0u, 0u, sizeof(bytes), 1u, 1u};
        CHECK(av_d3d_UpdateSubresource(greedy_wire, 100u, 0u, 1u, head, 0u, 0u, 0u, bytes, sizeof(bytes)));
        CHECK(av_d3d_Finish11(greedy_wire, &removed));
        host->budget(kept);
        CHECK_EQ(removed, out_of_memory);
        CHECK(av_d3d_Finish11(bystander_wire, &removed));
        CHECK_EQ(removed, 0u);
        make_triangle(bystander_wire);
        CHECK_EQ(bystander_wire.refused(), 0u);
        bind_triangle(bystander_wire);
        CHECK(av_d3d_Draw(bystander_wire, 3u, 0u));
        CHECK(av_d3d_Finish11(bystander_wire, &removed));
        CHECK_EQ(removed, 0u);
        greedy.backend().shut_down();
        bystander.backend().shut_down();
    }
}

TEST(d3d_backend_device, a_staging_allocation_refused_in_an_open_batch_faults_its_session_and_not_one_that_ends_a_batch_on_another_thread_first)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    av::D3d9HostDevice *device9 = nullptr;
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++)
        if (apis.d3d11_device(index) == device) device9 = apis.d3d9_device(index);
    if (device9 == nullptr) {
        std::fprintf(stderr, "no GPU here runs DXVK's d3d9: nothing judged\n");
        return;
    }
    constexpr std::uint32_t out_of_memory = 0x8007000Eu;
    av::HostRamLedger *const host = apis.host_ram_ledger();
    const std::uint64_t kept = host->budget();
    {
        HeldBackend     greedy(first_backend, rig.log);
        HeldBackend     bystander(second_backend, rig.log);
        av::SessionShares unshared_a, unshared_b;
        CHECK(greedy.backend().initialize(unshared_a, rig.imports, device));
        CHECK(bystander.backend().initialize(unshared_b, rig.imports, device, nullptr, nullptr, device9));
        av::D3dLoopback greedy_wire(greedy.backend(), rig.imports);
        av::D3dLoopback bystander_wire(bystander.backend(), rig.imports);
        std::uint32_t hresult = 1u, level = 0u, removed = 1u;
        CHECK(av_d3d_CreateDevice11(greedy_wire, 1u, 0u, 0u, &hresult, &level));
        CHECK_EQ(hresult, 0u);
        hresult = 1u;
        CHECK(av::d3d9proto::av_d3d9_CreateDevice9(bystander_wire, 1u, 0u, &hresult));
        CHECK_EQ(hresult, 0u);
        ResourceDesc buffer = {};
        buffer.dimension = 1u;
        buffer.width = 1u << 20u;
        buffer.bind_flags = bind_vertex;
        CHECK(av_d3d_CreateResource(greedy_wire, 100u, buffer, 0u, 0u, 0u));
        greedy_wire.open_batch();
        host->budget(av::MemorySqueeze::host_budget);
        static std::uint8_t bytes[4096u];
        const Box head = {0u, 0u, 0u, sizeof(bytes), 1u, 1u};
        CHECK(av_d3d_UpdateSubresource(greedy_wire, 100u, 0u, 1u, head, 0u, 0u, 0u, bytes, sizeof(bytes)));
        host->budget(kept);
        bool          sent = false;
        std::uint32_t finished = 1u;
        bool          lost = true;
        std::thread   other([&] {
            sent = av::d3d9proto::av_d3d9_Finish9(bystander_wire, &finished);
            lost = bystander.backend().lost();
        });
        other.join();
        CHECK(sent);
        CHECK_EQ(finished, 0u);
        CHECK(!lost);
        greedy_wire.close_batch();
        CHECK(av_d3d_Finish11(greedy_wire, &removed));
        CHECK_EQ(removed, out_of_memory);
        CHECK(greedy.backend().lost());
        hresult = 1u;
        CHECK(av::d3d9proto::av_d3d9_Finish9(bystander_wire, &hresult));
        CHECK_EQ(hresult, 0u);
        CHECK(!bystander.backend().lost());
        greedy.backend().shut_down();
        bystander.backend().shut_down();
    }
}

TEST(d3d_backend_device, a_copy_the_shared_command_thread_has_no_memory_for_removes_the_device_of_every_session)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    av::VramLedger *const vram = apis.vram_ledger(index);
    constexpr std::uint64_t needed = std::uint64_t{256} << 20u;
    if (vram->free_bytes() < needed) {
        std::fprintf(stderr, "less than 256 MiB of video memory free: nothing judged\n");
        return;
    }
    if (!squeezes_temporaries(*device)) return;
    {
        HeldBackend     copier(first_backend, rig.log);
        HeldBackend     other(second_backend, rig.log);
        av::SessionShares unshared_a, unshared_b;
        CHECK(copier.backend().initialize(unshared_a, rig.imports, device));
        CHECK(other.backend().initialize(unshared_b, rig.imports, device));
        av::D3dLoopback copier_wire(copier.backend(), rig.imports);
        av::D3dLoopback other_wire(other.backend(), rig.imports);
        std::uint32_t hresult = 1u, level = 0u, removed = 1u;
        CHECK(av_d3d_CreateDevice11(copier_wire, 1u, 0u, 0u, &hresult, &level));
        CHECK(av_d3d_CreateDevice11(other_wire, 1u, 0u, 0u, &hresult, &level));
        ResourceDesc target = {};
        target.dimension = 3u;
        target.width = 8192u;
        target.height = 4096u;
        target.depth_or_array = 1u;
        target.mip_levels = 1u;
        target.format = format_b8g8r8a8;
        target.sample_count = 1u;
        target.bind_flags = bind_render_target;
        CHECK(av_d3d_CreateResource(copier_wire, 10u, target, 0u, 0u, 0u));
        target.width = size;
        target.height = size;
        CHECK(av_d3d_CreateResource(copier_wire, 11u, target, 0u, 0u, 0u));
        CHECK(av_d3d_Finish11(copier_wire, &removed));
        CHECK_EQ(removed, 0u);
        CHECK(av_d3d_Finish11(other_wire, &removed));
        CHECK_EQ(removed, 0u);
        std::uint64_t refusals = 0u;
        {
            const av::MemorySqueeze squeeze(*vram);
            refusals = vram->refusals();
            const Box overlapping = {0u, 0u, 0u, 8000u, 4000u, 1u};
            CHECK(av_d3d_CopySubresourceRegion(copier_wire, 10u, 0u, 16u, 16u, 0u, 10u, 0u, 1u, overlapping, 0u));
            static std::uint8_t pixels[size * size * 4u];
            std::uint32_t row_pitch = 0u, depth_pitch = 0u;
            std::uint64_t read = 0u;
            CHECK(av_d3d_ReadSubresource(copier_wire, 11u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
        }
        CHECK_EQ(hresult, device_removed);
        CHECK(vram->refusals() > refusals);
        CHECK(av_d3d_Finish11(copier_wire, &removed));
        CHECK_EQ(removed, driver_internal_error);
        CHECK(av_d3d_Finish11(other_wire, &removed));
        CHECK_EQ(removed, driver_internal_error);
        CHECK(copier.backend().lost());
        CHECK(other.backend().lost());
        copier.backend().shut_down();
        other.backend().shut_down();
    }
    CHECK(device->renew(2000u));
    {
        HeldBackend     fresh(first_backend, rig.log);
        av::SessionShares unshared;
        CHECK(fresh.backend().initialize(unshared, rig.imports, device));
        av::D3dLoopback wire(fresh.backend(), rig.imports);
        std::uint32_t hresult = 1u, level = 0u, removed = 1u;
        CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
        CHECK_EQ(hresult, 0u);
        CHECK(av_d3d_Finish11(wire, &removed));
        CHECK_EQ(removed, 0u);
        CHECK(!fresh.backend().lost());
        fresh.backend().shut_down();
    }
}

TEST(d3d_backend_device, a_large_update_and_copies_in_pieces_carry_every_byte_also_onto_their_own_buffer)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    constexpr std::uint32_t bytes = (5u << 20u) + 4u;
    constexpr std::uint32_t shift = 1u << 20u;
    constexpr std::uint32_t usage_staging = 3u;
    constexpr std::uint32_t cpu_read = 0x20000u;
    static std::uint8_t     sent[bytes];
    static std::uint8_t     back[bytes + shift];
    for (std::uint32_t at = 0u; at < bytes; at++) sent[at] = static_cast<std::uint8_t>(at * 31u + (at >> 13u));
    HeldBackend       held(first_backend, rig.log);
    av::SessionShares unshared;
    CHECK(held.backend().initialize(unshared, rig.imports, device));
    constexpr std::size_t region = std::size_t{32} << 20u;
    av::D3dLoopback wire(held.backend(), rig.imports, apis.memory_source(index), region, region);
    std::uint32_t   hresult = 1u, level = 0u, row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t   read = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    ResourceDesc buffer = {};
    buffer.dimension = 1u;
    buffer.width = bytes + shift;
    buffer.bind_flags = bind_vertex;
    CHECK(av_d3d_CreateResource(wire, 10u, buffer, 0u, 0u, 0u));
    buffer.bind_flags = 0u;
    buffer.usage = usage_staging;
    buffer.cpu_access = cpu_read;
    CHECK(av_d3d_CreateResource(wire, 11u, buffer, 0u, 0u, 0u));
    const Box whole = {0u, 0u, 0u, bytes, 1u, 1u};
    CHECK(av_d3d_UpdateSubresource(wire, 10u, 0u, 1u, whole, 0u, 0u, 0u, sent, bytes));
    CHECK(av_d3d_CopyResource(wire, 11u, 10u));
    CHECK(av_d3d_ReadSubresource(wire, 11u, 0u, &hresult, &row_pitch, &depth_pitch, back, sizeof(back), &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(std::memcmp(back, sent, bytes), 0);
    CHECK(av_d3d_CopySubresourceRegion(wire, 10u, 0u, shift, 0u, 0u, 10u, 0u, 1u, whole, 0u));
    CHECK(av_d3d_CopyResource(wire, 11u, 10u));
    CHECK(av_d3d_ReadSubresource(wire, 11u, 0u, &hresult, &row_pitch, &depth_pitch, back, sizeof(back), &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(std::memcmp(back + shift, sent, bytes), 0);
    CHECK(!held.backend().lost());
    held.backend().shut_down();
}

TEST(d3d_backend_device, a_copy_the_shared_command_thread_skips_for_want_of_memory_is_logged_and_removes_no_session)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    av::VramLedger *const vram = apis.vram_ledger(index);
    constexpr std::uint64_t needed = std::uint64_t{192} << 20u;
    if (vram->free_bytes() < needed) {
        std::fprintf(stderr, "less than 192 MiB of video memory free: nothing judged\n");
        return;
    }
    if (!squeezes_temporaries(*device)) return;
    {
        HeldBackend     copier(first_backend, rig.log);
        HeldBackend     other(second_backend, rig.log);
        av::SessionShares unshared_a, unshared_b;
        CHECK(copier.backend().initialize(unshared_a, rig.imports, device));
        CHECK(other.backend().initialize(unshared_b, rig.imports, device));
        av::D3dLoopback copier_wire(copier.backend(), rig.imports);
        av::D3dLoopback other_wire(other.backend(), rig.imports);
        std::uint32_t hresult = 1u, level = 0u, removed = 1u;
        CHECK(av_d3d_CreateDevice11(copier_wire, 1u, 0u, 0u, &hresult, &level));
        CHECK(av_d3d_CreateDevice11(other_wire, 1u, 0u, 0u, &hresult, &level));
        ResourceDesc buffer = {};
        buffer.dimension = 1u;
        buffer.width = 96u << 20u;
        buffer.bind_flags = bind_vertex;
        CHECK(av_d3d_CreateResource(copier_wire, 10u, buffer, 0u, 0u, 0u));
        ResourceDesc target = {};
        target.dimension = 3u;
        target.width = size;
        target.height = size;
        target.depth_or_array = 1u;
        target.mip_levels = 1u;
        target.format = format_b8g8r8a8;
        target.sample_count = 1u;
        target.bind_flags = bind_render_target;
        CHECK(av_d3d_CreateResource(copier_wire, 11u, target, 0u, 0u, 0u));
        CHECK(av_d3d_Finish11(copier_wire, &removed));
        CHECK_EQ(removed, 0u);
        std::uint64_t refusals = 0u;
        {
            const av::MemorySqueeze squeeze(*vram);
            refusals = vram->refusals();
            const Box overlapping = {0u, 0u, 0u, 64u << 20u, 1u, 1u};
            CHECK(av_d3d_CopySubresourceRegion(copier_wire, 10u, 0u, 16u, 0u, 0u, 10u, 0u, 1u, overlapping, 0u));
            static std::uint8_t pixels[size * size * 4u];
            std::uint32_t row_pitch = 0u, depth_pitch = 0u;
            std::uint64_t read = 0u;
            CHECK(av_d3d_ReadSubresource(copier_wire, 11u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
        }
        CHECK_EQ(hresult, 0u);
        CHECK(vram->refusals() > refusals);
        CHECK_EQ(rig.sink.holding("operations skipped on the device's command thread for want of memory: 1;"), 1u);
        char state[4096];
        av::StateWriter writer(state, sizeof state);
        writer.open("d3d11", 0u);
        device->report(writer);
        writer.close();
        CHECK(std::strstr(writer.dump(), "skipped_for_memory=1") != nullptr);
        CHECK(av_d3d_Finish11(other_wire, &removed));
        CHECK_EQ(removed, 0u);
        CHECK(av_d3d_Finish11(copier_wire, &removed));
        CHECK_EQ(removed, 0u);
        CHECK(!copier.backend().lost());
        CHECK(!other.backend().lost());
        copier.backend().shut_down();
        other.backend().shut_down();
    }
}

TEST(d3d_backend_device, a_buffer_update_that_discards_when_the_host_has_no_memory_left_faults_its_session_and_not_the_others)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    av::VramLedger *const vram = apis.vram_ledger(index);
    constexpr std::uint32_t buffer_bytes = 128u << 20u;
    if (vram->free_bytes() < 3u * std::uint64_t{buffer_bytes}) {
        std::fprintf(stderr, "less than 384 MiB of video memory free: nothing judged\n");
        return;
    }
    constexpr std::uint32_t out_of_memory = 0x8007000Eu;
    constexpr std::uint32_t usage_dynamic = 2u;
    av::HostRamLedger *const host = apis.host_ram_ledger();
    {
        HeldBackend     greedy(first_backend, rig.log);
        HeldBackend     bystander(second_backend, rig.log);
        av::SessionShares unshared_a, unshared_b;
        CHECK(greedy.backend().initialize(unshared_a, rig.imports, device));
        CHECK(bystander.backend().initialize(unshared_b, rig.imports, device));
        av::D3dLoopback greedy_wire(greedy.backend(), rig.imports);
        av::D3dLoopback bystander_wire(bystander.backend(), rig.imports);
        std::uint32_t hresult = 1u, level = 0u, removed = 1u;
        CHECK(av_d3d_CreateDevice11(greedy_wire, 1u, 0u, 0u, &hresult, &level));
        CHECK(av_d3d_CreateDevice11(bystander_wire, 1u, 0u, 0u, &hresult, &level));
        ResourceDesc buffer = {};
        buffer.dimension = 1u;
        buffer.width = buffer_bytes;
        buffer.usage = usage_dynamic;
        buffer.bind_flags = bind_vertex;
        CHECK(av_d3d_CreateResource(greedy_wire, 100u, buffer, 0u, 0u, 0u));
        CHECK(av_d3d_CreateResource(greedy_wire, 101u, buffer, 0u, 0u, 0u));
        CHECK(av_d3d_Finish11(greedy_wire, &removed));
        CHECK_EQ(removed, 0u);
        std::uint64_t refusals = 0u;
        {
            const av::MemorySqueeze squeeze(*vram, *host);
            refusals = vram->refusals() + host->refusals();
            static std::uint8_t bytes[4096u];
            const Box head = {0u, 0u, 0u, sizeof(bytes), 1u, 1u};
            CHECK(av_d3d_UpdateSubresource(greedy_wire, 100u, 0u, 1u, head, 0u, 0u, D3D11_COPY_DISCARD, bytes,
                                           sizeof(bytes)));
            CHECK(av_d3d_Finish11(greedy_wire, &removed));
        }
        CHECK(vram->refusals() + host->refusals() > refusals);
        CHECK_EQ(removed, out_of_memory);
        CHECK(greedy.backend().lost());
        CHECK(av_d3d_Finish11(bystander_wire, &removed));
        CHECK_EQ(removed, 0u);
        CHECK(!bystander.backend().lost());
        make_triangle(bystander_wire);
        bind_triangle(bystander_wire);
        CHECK(av_d3d_Draw(bystander_wire, 3u, 0u));
        CHECK(av_d3d_Finish11(bystander_wire, &removed));
        CHECK_EQ(removed, 0u);
        greedy.backend().shut_down();
        bystander.backend().shut_down();
    }
}

TEST(d3d_backend_device, a_deferred_buffer_update_that_discards_when_the_host_has_no_memory_left_is_skipped_and_counted_for_its_thread)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    av::VramLedger *const vram = apis.vram_ledger(index);
    constexpr UINT buffer_bytes = 128u << 20u;
    if (vram->free_bytes() < 3u * std::uint64_t{buffer_bytes}) {
        std::fprintf(stderr, "less than 384 MiB of video memory free: nothing judged\n");
        return;
    }
    av::HostRamLedger *const host = apis.host_ram_ledger();
    device->lock(nullptr);
    const D3D11_BUFFER_DESC desc = {buffer_bytes, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER,
                                    D3D11_CPU_ACCESS_WRITE, 0u, 0u};
    ID3D11Buffer *updated = nullptr;
    ID3D11Buffer *beside = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateBuffer(&desc, nullptr, &updated)));
    CHECK(SUCCEEDED(device->device()->CreateBuffer(&desc, nullptr, &beside)));
    ID3D11DeviceContext *deferred = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateDeferredContext(0u, &deferred)));
    ID3D11DeviceContext1 *recorder = nullptr;
    CHECK(SUCCEEDED(deferred->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void **>(&recorder))));
    static_cast<void>(device->refused_memory());
    std::uint64_t refusals = 0u;
    {
        const av::MemorySqueeze squeeze(*vram, *host);
        refusals = vram->refusals() + host->refusals();
        static std::uint8_t bytes[4096u];
        const D3D11_BOX head = {0u, 0u, 0u, sizeof(bytes), 1u, 1u};
        recorder->UpdateSubresource1(updated, 0u, &head, bytes, 0u, 0u, D3D11_COPY_DISCARD);
    }
    CHECK(vram->refusals() + host->refusals() > refusals);
    CHECK(device->refused_memory());
    ID3D11CommandList *list = nullptr;
    CHECK(SUCCEEDED(recorder->FinishCommandList(FALSE, &list)));
    if (list != nullptr) {
        device->context()->ExecuteCommandList(list, FALSE);
        list->Release();
    }
    recorder->Release();
    deferred->Release();
    beside->Release();
    updated->Release();
    device->unlock();
    CHECK(!device->lost());
}

namespace {

struct DiscardMapOutcome {
    std::uint32_t result = 0u;
    bool          counted = false;
    bool          cleared = false;
    bool          mapped_again = false;
};

class SqueezedDiscardMap {
public:
    SqueezedDiscardMap(av::LoaderHostApis &apis, std::uint32_t index)
        : vram_(apis.vram_ledger(index)), host_(apis.host_ram_ledger())
    {
    }

    DiscardMapOutcome map(ID3D11DeviceContext *context, ID3D11Resource *texture) const
    {
        DiscardMapOutcome outcome;
        std::uint64_t refusals = 0u;
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        {
            const av::MemorySqueeze squeeze(*vram_, *host_);
            refusals = vram_->refusals() + host_->refusals();
            mapped.pData = &mapped;
            outcome.result = static_cast<std::uint32_t>(context->Map(texture, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped));
        }
        outcome.counted = vram_->refusals() + host_->refusals() > refusals;
        outcome.cleared = mapped.pData == nullptr;
        mapped = {};
        outcome.mapped_again = SUCCEEDED(context->Map(texture, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped)) &&
                               mapped.pData != nullptr;
        if (outcome.mapped_again) {
            static_cast<std::uint8_t *>(mapped.pData)[0] = 1u;
            context->Unmap(texture, 0u);
        }
        return outcome;
    }

private:
    av::VramLedger    *vram_;
    av::HostRamLedger *host_;
};

constexpr D3D11_TEXTURE2D_DESC directly_mapped_texture = {4096u, 3072u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u},
                                                          D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE,
                                                          D3D11_CPU_ACCESS_WRITE, 0u};

}

TEST(d3d_backend_device, a_discarding_map_of_a_directly_mapped_texture_when_the_host_has_no_memory_left_fails_and_the_next_map_works)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    device->lock(nullptr);
    ID3D11Texture2D *texture = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&directly_mapped_texture, nullptr, &texture)));
    const DiscardMapOutcome outcome = SqueezedDiscardMap(apis, index).map(device->context(), texture);
    CHECK(outcome.counted);
    CHECK_EQ(outcome.result, 0x8007000Eu);
    CHECK(outcome.cleared);
    CHECK(outcome.mapped_again);
    texture->Release();
    device->unlock();
    CHECK(!device->lost());
}

TEST(d3d_backend_device, a_deferred_discarding_map_of_a_directly_mapped_texture_when_the_host_has_no_memory_left_fails_and_the_next_map_works)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    device->lock(nullptr);
    ID3D11Texture2D *texture = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&directly_mapped_texture, nullptr, &texture)));
    ID3D11DeviceContext *deferred = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateDeferredContext(0u, &deferred)));
    const DiscardMapOutcome outcome = SqueezedDiscardMap(apis, index).map(deferred, texture);
    CHECK(outcome.counted);
    CHECK_EQ(outcome.result, 0x8007000Eu);
    CHECK(outcome.cleared);
    CHECK(outcome.mapped_again);
    ID3D11CommandList *list = nullptr;
    CHECK(SUCCEEDED(deferred->FinishCommandList(FALSE, &list)));
    if (list != nullptr) {
        device->context()->ExecuteCommandList(list, FALSE);
        list->Release();
    }
    deferred->Release();
    texture->Release();
    device->unlock();
    CHECK(!device->lost());
}

TEST(d3d_backend_device, a_map_of_a_dynamic_texture_that_gets_no_host_memory_for_its_upload_buffer_fails_and_leaves_it_unmapped)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    av::VramLedger *const vram = apis.vram_ledger(index);
    constexpr std::uint32_t textures = 256u;
    constexpr std::uint64_t texture_bytes = 1u << 20u;
    if (vram->free_bytes() < 2u * textures * texture_bytes) {
        std::fprintf(stderr, "less than 512 MiB of video memory free: nothing judged\n");
        return;
    }
    av::HostRamLedger *const host = apis.host_ram_ledger();
    device->lock(nullptr);
    const D3D11_TEXTURE2D_DESC desc = {512u, 512u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u}, D3D11_USAGE_DYNAMIC,
                                       D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, 0u};
    std::vector<ID3D11Texture2D *> made(textures, nullptr);
    for (ID3D11Texture2D *&texture : made) CHECK(SUCCEEDED(device->device()->CreateTexture2D(&desc, nullptr, &texture)));
    ID3D11DeviceContext *const context = device->context();
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    CHECK(SUCCEEDED(context->Map(made[0], 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped)));
    std::uint64_t refusals = 0u;
    std::uint32_t failed = 1u;
    HRESULT result = S_OK;
    {
        const av::MemorySqueeze squeeze(*vram, *host);
        refusals = vram->refusals() + host->refusals();
        for (; failed < textures; failed++) {
            mapped.pData = &mapped;
            result = context->Map(made[failed], 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped);
            if (FAILED(result)) break;
        }
    }
    CHECK(vram->refusals() + host->refusals() > refusals);
    CHECK_EQ(static_cast<std::uint32_t>(result), 0x8007000Eu);
    CHECK(mapped.pData == nullptr);
    if (failed < textures) {
        context->Unmap(made[failed], 0u);
        for (std::uint32_t texture = 0u; texture < failed; texture++) context->Unmap(made[texture], 0u);
        mapped = {};
        CHECK(SUCCEEDED(context->Map(made[failed], 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped)));
        CHECK(mapped.pData != nullptr);
        if (mapped.pData != nullptr) {
            static_cast<std::uint8_t *>(mapped.pData)[0] = 1u;
            context->Unmap(made[failed], 0u);
        }
    }
    for (ID3D11Texture2D *texture : made)
        if (texture != nullptr) texture->Release();
    device->unlock();
    CHECK(!device->lost());
}

// A read copies its resource through a staging copy made when the read comes: where the host has no memory for that
// copy the read is out of memory, as D3D11 answers it, and the device and the resource stay for the next read.
TEST(d3d_backend_device, a_read_whose_staging_copy_the_host_has_no_memory_for_is_out_of_memory_and_the_next_read_works)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    av::VramLedger *const vram = apis.vram_ledger(index);
    constexpr std::uint32_t edge = 4096u;
    constexpr std::uint64_t texture_bytes = std::uint64_t{edge} * edge * 4u;
    if (vram->free_bytes() < 2u * texture_bytes) {
        std::fprintf(stderr, "less than 128 MiB of video memory free: nothing judged\n");
        return;
    }
    av::HostRamLedger *const host = apis.host_ram_ledger();
    constexpr std::uint32_t out_of_memory = 0x8007000Eu;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u, removed = 1u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    ResourceDesc texture = {};
    texture.dimension = 3u;
    texture.width = edge;
    texture.height = edge;
    texture.depth_or_array = 1u;
    texture.mip_levels = 1u;
    texture.format = format_b8g8r8a8;
    texture.sample_count = 1u;
    texture.bind_flags = bind_render_target;
    CHECK(av_d3d_CreateResource(wire, 30u, texture, 0u, 0u, 0u));
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    std::uint8_t  piece[16];
    std::uint32_t row_pitch = 1u, depth_pitch = 1u;
    std::uint64_t read = 1u;
    std::uint64_t refusals = 0u;
    {
        const av::MemorySqueeze squeeze(*vram, *host);
        refusals = vram->refusals() + host->refusals();
        CHECK(av_d3d_ReadSubresourceRange(wire, 30u, 0u, 0u, &hresult, &row_pitch, &depth_pitch, piece, sizeof piece,
                                          &read));
    }
    CHECK(vram->refusals() + host->refusals() > refusals);
    CHECK_EQ(hresult, out_of_memory);
    CHECK_EQ(read, 0u);
    CHECK_EQ(row_pitch, 0u);
    hresult = 1u;
    CHECK(av_d3d_ReadSubresourceRange(wire, 30u, 0u, 0u, &hresult, &row_pitch, &depth_pitch, piece, sizeof piece, &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(read, sizeof piece);
    CHECK_EQ(row_pitch, edge * 4u);
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK(!backend.lost());
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
}

TEST(d3d_backend_device, a_first_video_blit_when_the_host_has_no_memory_left_fails_and_the_next_blit_works)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    av::VramLedger *const vram = apis.vram_ledger(index);
    av::HostRamLedger *const host = apis.host_ram_ledger();
    device->lock(nullptr);
    ID3D11VideoDevice *video = nullptr;
    ID3D11VideoContext *video_context = nullptr;
    CHECK(SUCCEEDED(device->device()->QueryInterface(__uuidof(ID3D11VideoDevice), reinterpret_cast<void **>(&video))));
    CHECK(SUCCEEDED(
        device->context()->QueryInterface(__uuidof(ID3D11VideoContext), reinterpret_cast<void **>(&video_context))));
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content = {};
    content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content.InputWidth = 64u;
    content.InputHeight = 64u;
    content.OutputWidth = 64u;
    content.OutputHeight = 64u;
    content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    ID3D11VideoProcessorEnumerator *enumerator = nullptr;
    ID3D11VideoProcessor *processor = nullptr;
    CHECK(SUCCEEDED(video->CreateVideoProcessorEnumerator(&content, &enumerator)));
    CHECK(SUCCEEDED(video->CreateVideoProcessor(enumerator, 0u, &processor)));
    const D3D11_TEXTURE2D_DESC desc = {64u, 64u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u}, D3D11_USAGE_DEFAULT,
                                       D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0u, 0u};
    ID3D11Texture2D *source = nullptr;
    ID3D11Texture2D *target = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&desc, nullptr, &source)));
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&desc, nullptr, &target)));
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC input = {};
    input.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC output = {};
    output.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    ID3D11VideoProcessorInputView *input_view = nullptr;
    ID3D11VideoProcessorOutputView *output_view = nullptr;
    CHECK(SUCCEEDED(video->CreateVideoProcessorInputView(source, enumerator, &input, &input_view)));
    CHECK(SUCCEEDED(video->CreateVideoProcessorOutputView(target, enumerator, &output, &output_view)));
    D3D11_VIDEO_PROCESSOR_STREAM stream = {};
    stream.Enable = TRUE;
    stream.pInputSurface = input_view;
    std::uint64_t refusals = 0u;
    HRESULT squeezed_blit = S_OK;
    {
        const av::MemorySqueeze squeeze(*vram, *host);
        refusals = vram->refusals() + host->refusals();
        squeezed_blit = video_context->VideoProcessorBlt(processor, output_view, 0u, 1u, &stream);
    }
    CHECK(vram->refusals() + host->refusals() > refusals);
    CHECK_EQ(static_cast<std::uint32_t>(squeezed_blit), 0x8007000Eu);
    CHECK(SUCCEEDED(video_context->VideoProcessorBlt(processor, output_view, 0u, 1u, &stream)));
    device->context()->Flush();
    output_view->Release();
    input_view->Release();
    target->Release();
    source->Release();
    processor->Release();
    enumerator->Release();
    video_context->Release();
    video->Release();
    device->unlock();
    CHECK(!device->lost());
}

namespace {

constexpr std::uint32_t kept_constants = 20u;
constexpr std::uint32_t beside_constants = 21u;
constexpr std::uint32_t kept_bytes = 256u;
constexpr std::uint8_t  kept_marker = 0x5Au;
constexpr std::uint64_t kept_store_bytes = 64u * 1024u;
constexpr std::size_t   kept_region_bytes = std::size_t{1} << 20u;
constexpr char          kept_unwritten[] = "was not written back from the constant ring";
constexpr std::uint32_t large_slice_bytes = 256u << 10u;
constexpr std::uint32_t most_large_slices = 256u;
constexpr std::uint32_t most_small_slices = 16384u;

enum class KeptUse : std::uint32_t {
    read_back,
    copied_from,
    copied_into,
    region_copied_from,
    region_copied_into,
    updated_in_place,
    bound_to_slice,
    count
};

class KeptBuffer {
public:
    KeptBuffer(av::D3dLoopback &wire, std::uint64_t store) : wire_(wire), store_(store) {}

    std::uint32_t use(KeptUse use) const
    {
        static std::uint8_t bytes[kept_bytes];
        std::uint32_t       hresult = 0u, row_pitch = 0u, depth_pitch = 0u;
        std::uint64_t       read = 0u;
        const Box           middle = {16u, 0u, 0u, 32u, 1u, 1u};
        switch (use) {
        case KeptUse::read_back:
            CHECK(av_d3d_ReadSubresource(wire_, kept_constants, 0u, &hresult, &row_pitch, &depth_pitch, bytes,
                                         sizeof(bytes), &read));
            break;
        case KeptUse::copied_from: CHECK(av_d3d_CopyResource(wire_, beside_constants, kept_constants)); break;
        case KeptUse::copied_into: CHECK(av_d3d_CopyResource(wire_, kept_constants, beside_constants)); break;
        case KeptUse::region_copied_from:
            CHECK(av_d3d_CopySubresourceRegion(wire_, beside_constants, 0u, 16u, 0u, 0u, kept_constants, 0u, 1u,
                                               middle, 0u));
            break;
        case KeptUse::region_copied_into:
            CHECK(av_d3d_CopySubresourceRegion(wire_, kept_constants, 0u, 16u, 0u, 0u, beside_constants, 0u, 1u,
                                               middle, 0u));
            break;
        case KeptUse::updated_in_place:
            CHECK(av_d3d_UpdateSubresource(wire_, kept_constants, 0u, 1u, middle, 0u, 0u, D3D11_COPY_NO_OVERWRITE,
                                           bytes, 16u));
            break;
        case KeptUse::bound_to_slice:
            CHECK(av_d3d_BindBufferSlice(wire_, kept_constants, store_, 0u, kept_bytes));
            break;
        case KeptUse::count: break;
        }
        return hresult;
    }

private:
    av::D3dLoopback &wire_;
    std::uint64_t    store_;
};

}

TEST(d3d_backend_device, constants_the_ring_kept_that_get_no_memory_to_be_written_back_fault_their_session_whatever_uses_the_buffer)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    constexpr std::uint32_t out_of_memory = 0x8007000Eu;
    constexpr std::uint32_t usage_dynamic = 2u;
    av::VramLedger *const       vram = apis.vram_ledger(index);
    av::HostRamLedger *const    host = apis.host_ram_ledger();
    av::HostMemorySource *const source = apis.memory_source(index);
    const bool                  slices = source != nullptr && device->slices();
    if (slices) source->honour_guest_pat();
    if (!slices) std::fprintf(stderr, "no DXVK here renames a buffer to imported storage: the slice bind is not judged\n");
    const av::HostMemoryRequest upload(av::HostMemoryRequest::Kind::upload, 0u);
    for (std::uint32_t use = 0u; use < static_cast<std::uint32_t>(KeptUse::count); use++) {
        const KeptUse kept_use = static_cast<KeptUse>(use);
        if (kept_use == KeptUse::bound_to_slice && !slices) continue;
        HeldBackend       owner(first_backend, rig.log);
        HeldBackend       bystander(second_backend, rig.log);
        av::SessionShares unshared_a, unshared_b;
        CHECK(owner.backend().initialize(unshared_a, rig.imports, device));
        CHECK(bystander.backend().initialize(unshared_b, rig.imports, device));
        av::D3dLoopback owner_wire(owner.backend(), rig.imports, slices ? source : nullptr,
                                   slices ? kept_region_bytes : 0u, slices ? kept_region_bytes / 2u : 0u);
        av::D3dLoopback bystander_wire(bystander.backend(), rig.imports);
        std::uint32_t hresult = 1u, level = 0u, removed = 1u, supported = 0u;
        if (slices) CHECK(av_d3d_QueryBufferSlices11(owner_wire, &supported));
        CHECK(av_d3d_CreateDevice11(owner_wire, 1u, 0u, 0u, &hresult, &level));
        CHECK(av_d3d_CreateDevice11(bystander_wire, 1u, 0u, 0u, &hresult, &level));
        ResourceDesc constants = {};
        constants.dimension = 1u;
        constants.width = kept_bytes;
        constants.usage = usage_dynamic;
        constants.bind_flags = bind_constant;
        constants.cpu_access = D3D11_CPU_ACCESS_WRITE;
        CHECK(av_d3d_CreateResource(owner_wire, kept_constants, constants, 0u, 0u, 0u));
        constants.usage = 0u;
        constants.cpu_access = 0u;
        CHECK(av_d3d_CreateResource(owner_wire, beside_constants, constants, 0u, 0u, 0u));
        std::uint64_t store = 0u;
        if (kept_use == KeptUse::bound_to_slice) {
            store = owner_wire.open_memory(upload, kept_store_bytes);
            CHECK(store != 0u);
            CHECK(av_d3d_BindBufferSlice(owner_wire, kept_constants, store, 0u, kept_bytes));
        }
        std::uint8_t marked[kept_bytes];
        std::memset(marked, kept_marker, sizeof(marked));
        CHECK(av_d3d_UpdateSubresource(owner_wire, kept_constants, 0u, 0u, Box{}, 0u, 0u, D3D11_COPY_DISCARD, marked,
                                       sizeof(marked)));
        CHECK(av_d3d_Finish11(owner_wire, &removed));
        CHECK_EQ(removed, 0u);
        const std::uint32_t lines = rig.sink.holding(kept_unwritten);
        std::uint32_t       answered = 0u, answered_again = 1u;
        bool                filled = false, refused = false;
        {
            av::SliceFiller large(*device, large_slice_bytes, most_large_slices);
            av::SliceFiller small(*device, kept_bytes, most_small_slices);
            large.settle();
            const av::MemorySqueeze squeeze(*vram, *host);
            filled = large.fill() && small.fill();
            const std::uint64_t refusals = vram->refusals() + host->refusals();
            answered = KeptBuffer(owner_wire, store).use(kept_use);
            refused = vram->refusals() + host->refusals() > refusals;
            CHECK(av_d3d_UpdateSubresource(owner_wire, kept_constants, 0u, 0u, Box{}, 0u, 0u, D3D11_COPY_DISCARD,
                                           marked, sizeof(marked)));
            answered_again = KeptBuffer(owner_wire, store).use(kept_use);
        }
        CHECK(filled);
        CHECK(refused);
        CHECK_EQ(answered, kept_use == KeptUse::read_back ? out_of_memory : 0u);
        CHECK_EQ(answered_again, answered);
        CHECK_EQ(rig.sink.holding(kept_unwritten), lines + 1u);
        CHECK_EQ(owner_wire.refused(), 0u);
        CHECK(av_d3d_Finish11(owner_wire, &removed));
        CHECK_EQ(removed, out_of_memory);
        CHECK(owner.backend().lost());
        CHECK(av_d3d_Finish11(bystander_wire, &removed));
        CHECK_EQ(removed, 0u);
        CHECK(!bystander.backend().lost());
        if (store != 0u) owner_wire.close_memory(store);
        owner.backend().shut_down();
        bystander.backend().shut_down();
    }
}

TEST(d3d_backend_device, a_constant_update_the_ring_has_no_memory_to_start_over_for_is_drawn_from_the_buffer_not_from_the_ring)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    constexpr std::uint32_t usage_dynamic = 2u;
    constexpr std::uint32_t tint_constants = 30u;
    constexpr std::uint32_t tint_bytes = 4096u;
    constexpr std::uint32_t updates_filling_the_ring = (1u << 20u) / tint_bytes;
    av::VramLedger *const    vram = apis.vram_ledger(index);
    av::HostRamLedger *const host = apis.host_ram_ledger();
    HeldBackend       held(first_backend, rig.log);
    av::SessionShares unshared;
    CHECK(held.backend().initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(held.backend(), rig.imports);
    std::uint32_t hresult = 1u, level = 0u, removed = 1u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    bind_triangle(wire);
    ResourceDesc constants = {};
    constants.dimension = 1u;
    constants.width = tint_bytes;
    constants.usage = usage_dynamic;
    constants.bind_flags = bind_constant;
    constants.cpu_access = D3D11_CPU_ACCESS_WRITE;
    CHECK(av_d3d_CreateResource(wire, tint_constants, constants, 0u, 0u, 0u));
    const ConstantBufferBinding tint_binding = {tint_constants, 0u, 0u};
    CHECK(av_d3d_SetConstantBuffers(wire, 4u, 0u, 1u, &tint_binding));
    static float tint[tint_bytes / sizeof(float)];
    for (float &channel : tint) channel = 1.0f;
    for (std::uint32_t update = 0u; update < updates_filling_the_ring; update++)
        CHECK(av_d3d_UpdateSubresource(wire, tint_constants, 0u, 0u, Box{}, 0u, 0u, D3D11_COPY_DISCARD, tint,
                                       sizeof(tint)));
    static std::uint8_t pixels[size * size * 4u];
    std::uint32_t       row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t       read = 0u;
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(pixel(pixels, 4u, size / 2u), 0xffff0000u);
    tint[0] = tint[1] = tint[2] = 0.0f;
    bool filled = false, refused = false;
    {
        av::SliceFiller large(*device, large_slice_bytes, most_large_slices);
        large.settle();
        const av::MemorySqueeze squeeze(*vram, *host);
        filled = large.fill();
        const std::uint64_t refusals = vram->refusals() + host->refusals();
        CHECK(av_d3d_UpdateSubresource(wire, tint_constants, 0u, 0u, Box{}, 0u, 0u, D3D11_COPY_DISCARD, tint,
                                       sizeof(tint)));
        refused = vram->refusals() + host->refusals() > refusals;
    }
    CHECK(filled);
    CHECK(refused);
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(pixel(pixels, 4u, size / 2u), 0xff000000u);
    CHECK_EQ(wire.refused(), 0u);
    held.backend().shut_down();
}

namespace {

constexpr std::uint32_t query_occlusion_predicate = 5u;
constexpr std::uint32_t format_r32_uint = 42u;
constexpr std::uint32_t format_d32_float = 40u;
constexpr std::uint32_t bind_depth_stencil = 0x40u;
constexpr std::uint32_t bind_unordered_access = 0x80u;
constexpr std::uint32_t dsv_texture2d = 3u;
constexpr std::uint32_t uav_texture2d = 4u;
constexpr std::uint32_t clear_depth = 0x1u;
constexpr std::uint32_t predicate_query = 50u;

ResourceDesc texture_desc(std::uint32_t format, std::uint32_t bind_flags, std::uint32_t samples = 1u)
{
    ResourceDesc desc = {};
    desc.dimension = 3u;
    desc.width = size;
    desc.height = size;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.format = format;
    desc.sample_count = samples;
    desc.bind_flags = bind_flags;
    return desc;
}

ViewDesc view_desc(std::uint32_t resource, std::uint32_t format, std::uint32_t dimension)
{
    ViewDesc desc = {};
    desc.resource = resource;
    desc.format = format;
    desc.dimension = dimension;
    return desc;
}

std::uint32_t first_texel(av::D3dLoopback &wire, std::uint32_t resource)
{
    static std::uint8_t texels[size * size * 4u];
    std::uint32_t hresult = 1u, row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    CHECK(av_d3d_ReadSubresource(wire, resource, 0u, &hresult, &row_pitch, &depth_pitch, texels, sizeof(texels), &read));
    CHECK_EQ(hresult, 0u);
    std::uint32_t value = 0u;
    std::memcpy(&value, texels + (size / 2u) * row_pitch + (size / 2u) * 4u, sizeof(value));
    return value;
}

void check_predicated_operations(bool drawn, std::uint32_t predicate_value)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    bind_triangle(wire);

    constexpr std::uint32_t cleared = 20u, copy_dst = 22u, copy_src = 24u, depth = 26u, storage = 28u, multisampled = 30u,
                            resolve_dst = 32u;
    CHECK(av_d3d_CreateResource(wire, cleared, texture_desc(format_b8g8r8a8, bind_render_target), 0u, 0u, 0u));
    CHECK(av_d3d_CreateRenderTargetView(wire, 21u, view_desc(cleared, format_b8g8r8a8, rtv_texture2d)));
    CHECK(av_d3d_CreateResource(wire, copy_dst, texture_desc(format_b8g8r8a8, bind_render_target), 0u, 0u, 0u));
    CHECK(av_d3d_CreateRenderTargetView(wire, 23u, view_desc(copy_dst, format_b8g8r8a8, rtv_texture2d)));
    CHECK(av_d3d_CreateResource(wire, copy_src, texture_desc(format_b8g8r8a8, bind_render_target), 0u, 0u, 0u));
    CHECK(av_d3d_CreateRenderTargetView(wire, 25u, view_desc(copy_src, format_b8g8r8a8, rtv_texture2d)));
    CHECK(av_d3d_CreateResource(wire, depth, texture_desc(format_d32_float, bind_depth_stencil), 0u, 0u, 0u));
    CHECK(av_d3d_CreateDepthStencilView(wire, 27u, view_desc(depth, format_d32_float, dsv_texture2d)));
    CHECK(av_d3d_CreateResource(wire, storage, texture_desc(format_r32_uint, bind_unordered_access), 0u, 0u, 0u));
    CHECK(av_d3d_CreateUnorderedAccessView(wire, 29u, view_desc(storage, format_r32_uint, uav_texture2d)));
    CHECK(av_d3d_CreateResource(wire, multisampled, texture_desc(format_b8g8r8a8, bind_render_target, 4u), 0u, 0u, 0u));
    CHECK(av_d3d_CreateRenderTargetView(wire, 31u, view_desc(multisampled, format_b8g8r8a8, 6u)));
    CHECK(av_d3d_CreateResource(wire, resolve_dst, texture_desc(format_b8g8r8a8, bind_render_target), 0u, 0u, 0u));
    CHECK(av_d3d_CreateRenderTargetView(wire, 33u, view_desc(resolve_dst, format_b8g8r8a8, rtv_texture2d)));
    CHECK_EQ(wire.refused(), 0u);

    const Float4 red = {{1.0f, 0.0f, 0.0f, 1.0f}}, green = {{0.0f, 1.0f, 0.0f, 1.0f}}, blue = {{0.0f, 0.0f, 1.0f, 1.0f}},
                 yellow = {{1.0f, 1.0f, 0.0f, 1.0f}};
    CHECK(av_d3d_ClearRenderTargetView(wire, 21u, red));
    CHECK(av_d3d_ClearRenderTargetView(wire, 23u, blue));
    CHECK(av_d3d_ClearRenderTargetView(wire, 25u, yellow));
    CHECK(av_d3d_ClearDepthStencilView(wire, 27u, clear_depth, 0.25f, 0u));
    CHECK(av_d3d_ClearUnorderedAccessViewUint(wire, 29u, Uint4{{7u, 7u, 7u, 7u}}));
    CHECK(av_d3d_ClearRenderTargetView(wire, 31u, red));
    CHECK(av_d3d_ClearRenderTargetView(wire, 33u, blue));

    CHECK(av_d3d_CreateQuery(wire, predicate_query, query_occlusion_predicate, 0u));
    const Viewport away = {float(size) * 4.0f, 0.0f, float(size), float(size), 0.0f, 1.0f};
    const Viewport onto = {0.0f, 0.0f, float(size), float(size), 0.0f, 1.0f};
    CHECK(av_d3d_SetViewports(wire, 1u, drawn ? &onto : &away));
    CHECK(av_d3d_BeginQuery(wire, predicate_query));
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK(av_d3d_EndQuery(wire, predicate_query));

    const bool performed = drawn != (predicate_value != 0u);
    CHECK(av_d3d_SetPredication(wire, predicate_query, predicate_value));
    CHECK(av_d3d_ClearRenderTargetView(wire, 21u, green));
    CHECK(av_d3d_CopySubresourceRegion(wire, copy_dst, 0u, 0u, 0u, 0u, copy_src, 0u, 0u, Box{}, 0u));
    CHECK(av_d3d_ClearDepthStencilView(wire, 27u, clear_depth, 0.75f, 0u));
    CHECK(av_d3d_ClearUnorderedAccessViewUint(wire, 29u, Uint4{{9u, 9u, 9u, 9u}}));
    CHECK(av_d3d_ResolveSubresource(wire, resolve_dst, 0u, multisampled, 0u, format_b8g8r8a8));
    CHECK(av_d3d_SetPredication(wire, 0u, 0u));

    CHECK_EQ(first_texel(wire, cleared), performed ? 0xff00ff00u : 0xffff0000u);
    CHECK_EQ(first_texel(wire, copy_dst), performed ? 0xffffff00u : 0xff0000ffu);
    CHECK_EQ(first_texel(wire, depth), std::bit_cast<std::uint32_t>(performed ? 0.75f : 0.25f));
    CHECK_EQ(first_texel(wire, storage), performed ? 9u : 7u);
    CHECK_EQ(first_texel(wire, resolve_dst), performed ? 0xffff0000u : 0xff0000ffu);
    CHECK_EQ(wire.refused(), 0u);

    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    backend.shut_down();
}

}

TEST(d3d_backend_device, predicated_clears_copies_and_resolves_are_skipped_when_the_predicate_equals_the_value)
{
    check_predicated_operations(false, 0u);
    check_predicated_operations(true, 1u);
}

TEST(d3d_backend_device, predicated_clears_copies_and_resolves_run_when_the_predicate_differs_from_the_value)
{
    check_predicated_operations(false, 1u);
    check_predicated_operations(true, 0u);
}

namespace {

constexpr std::uint32_t tiled_side = 128u;
constexpr std::uint32_t tiled_pool_bit = 0x20000u;
constexpr std::uint32_t tiled_bit = 0x40000u;
constexpr std::uint32_t format_r8g8b8a8_unorm = 28u;
constexpr std::uint32_t texel_red = 0xff0000ffu, texel_green = 0xff00ff00u, texel_blue = 0xffff0000u,
                        texel_yellow = 0xff00ffffu;

ResourceDesc tiled_texture_desc(std::uint32_t bind_flags, std::uint32_t misc_flags, std::uint32_t samples = 1u)
{
    ResourceDesc desc = {};
    desc.dimension = 3u;
    desc.width = tiled_side;
    desc.height = tiled_side;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.format = format_r8g8b8a8_unorm;
    desc.sample_count = samples;
    desc.bind_flags = bind_flags;
    desc.misc_flags = misc_flags;
    return desc;
}

// A tiled texture is read through a buffer its one tile is copied to, and the
// texel at its center through a buffer that holds only that texel
std::uint32_t tiled_texel(av::D3dLoopback &wire, std::uint32_t resource, std::uint32_t linear, std::uint32_t texel)
{
    constexpr std::uint32_t tiled_to_linear = 0x4u;
    const TileCoordinate start = {0u, 0u, 0u, 0u};
    const TileSize one = {1u, 0u, 0u, 0u, 0u};
    CHECK(av_d3d_CopyTiles11(wire, resource, start, one, linear, 0u, tiled_to_linear));
    const std::uint32_t center = ((tiled_side / 2u) * tiled_side + tiled_side / 2u) * 4u;
    const Box at_center = {center, 0u, 0u, center + 4u, 1u, 1u};
    CHECK(av_d3d_CopySubresourceRegion(wire, texel, 0u, 0u, 0u, 0u, linear, 0u, 1u, at_center, 0u));
    std::uint32_t value = 0u, hresult = 1u, row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    CHECK(av_d3d_ReadSubresource(wire, texel, 0u, &hresult, &row_pitch, &depth_pitch, &value, sizeof(value), &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(read, static_cast<std::uint64_t>(sizeof(value)));
    return value;
}

// Textures made of tiles cannot be moved to memory that can be drawn to, so a resolve,
// copy or update into one is a transfer, which conditional rendering does not skip
void check_predicated_transfers(bool drawn, std::uint32_t predicate_value)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    Caps11 caps = {};
    static FormatCaps formats[256];
    std::uint64_t answered = 0u;
    CHECK(av_d3d_QueryCaps11(wire, &caps, formats, sizeof(formats), &answered));
    if (caps.tiled_resources_tier == 0u) {
        std::fprintf(stderr, "this GPU has no sparse binding under DXVK: nothing judged\n");
        backend.shut_down();
        return;
    }
    make_triangle(wire);
    bind_triangle(wire);

    constexpr std::uint32_t tile_bytes = av::D3d11Tiles::tile_bytes;
    constexpr std::uint32_t pool = 40u, resolve_dst = 41u, copy_dst = 42u, update_dst = 43u, multisampled = 44u,
                            copy_src = 46u, linear = 51u, texel = 52u;
    ResourceDesc pool_desc = {};
    pool_desc.dimension = 1u;
    pool_desc.width = 3u * tile_bytes;
    pool_desc.misc_flags = tiled_pool_bit;
    CHECK(av_d3d_CreateResource(wire, pool, pool_desc, 0u, 0u, 0u));
    static std::uint8_t red_tile[tile_bytes];
    for (std::uint32_t at = 0u; at < tile_bytes; at += 4u) std::memcpy(red_tile + at, &texel_red, 4u);
    const TileRegion whole = {{0u, 0u, 0u, 0u}, {1u, 0u, 0u, 0u, 0u}};
    const std::uint32_t tiled[] = {resolve_dst, copy_dst, update_dst};
    for (std::uint32_t index = 0u; index < 3u; index++) {
        CHECK(av_d3d_CreateResource(wire, tiled[index], tiled_texture_desc(0u, tiled_bit), 0u, 0u, 0u));
        const TileRange range = {0u, index, 1u};
        CHECK(av_d3d_UpdateTileMappings11(wire, tiled[index], 1u, &whole, pool, 1u, &range, 0u));
        CHECK(av_d3d_UpdateTiles11(wire, tiled[index], whole.start, whole.size, 0u, red_tile, sizeof(red_tile)));
    }
    CHECK(av_d3d_CreateResource(wire, multisampled, tiled_texture_desc(bind_render_target, 0u, 4u), 0u, 0u, 0u));
    CHECK(av_d3d_CreateRenderTargetView(wire, 45u, view_desc(multisampled, format_r8g8b8a8_unorm, 6u)));
    CHECK(av_d3d_CreateResource(wire, copy_src, tiled_texture_desc(bind_render_target, 0u), 0u, 0u, 0u));
    CHECK(av_d3d_CreateRenderTargetView(wire, 47u, view_desc(copy_src, format_r8g8b8a8_unorm, rtv_texture2d)));
    ResourceDesc linear_desc = {};
    linear_desc.dimension = 1u;
    linear_desc.width = tile_bytes;
    CHECK(av_d3d_CreateResource(wire, linear, linear_desc, 0u, 0u, 0u));
    linear_desc.width = sizeof(std::uint32_t);
    CHECK(av_d3d_CreateResource(wire, texel, linear_desc, 0u, 0u, 0u));
    CHECK_EQ(wire.refused(), 0u);

    const Float4 green = {{0.0f, 1.0f, 0.0f, 1.0f}}, blue = {{0.0f, 0.0f, 1.0f, 1.0f}};
    CHECK(av_d3d_ClearRenderTargetView(wire, 45u, green));
    CHECK(av_d3d_ClearRenderTargetView(wire, 47u, blue));
    static std::uint8_t yellow_tile[tile_bytes];
    for (std::uint32_t at = 0u; at < tile_bytes; at += 4u) std::memcpy(yellow_tile + at, &texel_yellow, 4u);

    CHECK(av_d3d_CreateQuery(wire, predicate_query, query_occlusion_predicate, 0u));
    const Viewport away = {float(size) * 4.0f, 0.0f, float(size), float(size), 0.0f, 1.0f};
    const Viewport onto = {0.0f, 0.0f, float(size), float(size), 0.0f, 1.0f};
    CHECK(av_d3d_SetViewports(wire, 1u, drawn ? &onto : &away));
    CHECK(av_d3d_BeginQuery(wire, predicate_query));
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK(av_d3d_EndQuery(wire, predicate_query));

    const bool performed = drawn != (predicate_value != 0u);
    CHECK(av_d3d_SetPredication(wire, predicate_query, predicate_value));
    CHECK(av_d3d_ResolveSubresource(wire, resolve_dst, 0u, multisampled, 0u, format_r8g8b8a8_unorm));
    CHECK(av_d3d_CopySubresourceRegion(wire, copy_dst, 0u, 0u, 0u, 0u, copy_src, 0u, 0u, Box{}, 0u));
    CHECK(av_d3d_UpdateSubresource(wire, update_dst, 0u, 0u, Box{}, tiled_side * 4u, tile_bytes, 0u, yellow_tile,
                                   sizeof(yellow_tile)));
    CHECK(av_d3d_SetPredication(wire, 0u, 0u));

    CHECK_EQ(tiled_texel(wire, resolve_dst, linear, texel), performed ? texel_green : texel_red);
    CHECK_EQ(tiled_texel(wire, copy_dst, linear, texel), performed ? texel_blue : texel_red);
    CHECK_EQ(tiled_texel(wire, update_dst, linear, texel), performed ? texel_yellow : texel_red);
    CHECK_EQ(wire.refused(), 0u);

    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    backend.shut_down();
}

}

TEST(d3d_backend_device, predicated_transfers_into_what_cannot_be_drawn_to_are_skipped_when_the_predicate_equals_the_value)
{
    check_predicated_transfers(false, 0u);
    check_predicated_transfers(true, 1u);
}

TEST(d3d_backend_device, predicated_transfers_into_what_cannot_be_drawn_to_run_when_the_predicate_differs_from_the_value)
{
    check_predicated_transfers(false, 1u);
    check_predicated_transfers(true, 0u);
}

namespace {

// A depth texture has no copy shader into a buffer that conditional rendering skips, so its copy into a staging
// texture, which keeps its subresources in a buffer, is a transfer
void check_predicated_staging_copy_of_a_depth_texture(BOOL predicate_value)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    device->lock(nullptr);
    constexpr UINT side = 64u;
    const D3D11_TEXTURE2D_DESC depth_desc = {side, side, 1u, 1u, DXGI_FORMAT_D32_FLOAT, {1u, 0u},
                                             D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0u, 0u};
    D3D11_TEXTURE2D_DESC staging_desc = depth_desc;
    staging_desc.Usage = D3D11_USAGE_STAGING;
    staging_desc.BindFlags = 0u;
    staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *depth = nullptr, *staging = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&depth_desc, nullptr, &depth)));
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&staging_desc, nullptr, &staging)));
    ID3D11DepthStencilView *view = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateDepthStencilView(depth, nullptr, &view)));
    const D3D11_QUERY_DESC predicate_desc = {D3D11_QUERY_OCCLUSION_PREDICATE, 0u};
    ID3D11Predicate *predicate = nullptr;
    CHECK(SUCCEEDED(device->device()->CreatePredicate(&predicate_desc, &predicate)));

    ID3D11DeviceContext4 *const context = device->context();
    context->ClearDepthStencilView(view, D3D11_CLEAR_DEPTH, 0.25f, 0u);
    context->CopyResource(staging, depth);
    context->ClearDepthStencilView(view, D3D11_CLEAR_DEPTH, 0.75f, 0u);
    // Nothing is drawn between its begin and end, so the predicate is false
    context->Begin(predicate);
    context->End(predicate);
    context->SetPredication(predicate, predicate_value);
    context->CopyResource(staging, depth);
    context->SetPredication(nullptr, FALSE);

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    CHECK(SUCCEEDED(context->Map(staging, 0u, D3D11_MAP_READ, 0u, &mapped)));
    std::uint32_t texel = 0u;
    if (mapped.pData != nullptr)
        std::memcpy(&texel, static_cast<const std::uint8_t *>(mapped.pData) + (side / 2u) * mapped.RowPitch + (side / 2u) * 4u,
                    sizeof(texel));
    context->Unmap(staging, 0u);
    CHECK_EQ(texel, std::bit_cast<std::uint32_t>(predicate_value ? 0.75f : 0.25f));

    predicate->Release();
    view->Release();
    staging->Release();
    depth->Release();
    device->unlock();
    CHECK(!device->lost());
}

}

TEST(d3d_backend_device, a_predicated_staging_copy_of_a_depth_texture_is_skipped_when_the_predicate_equals_the_value)
{
    check_predicated_staging_copy_of_a_depth_texture(FALSE);
}

TEST(d3d_backend_device, a_predicated_staging_copy_of_a_depth_texture_runs_when_the_predicate_differs_from_the_value)
{
    check_predicated_staging_copy_of_a_depth_texture(TRUE);
}

namespace {

constexpr UINT predicated_side = 16u;

// Nothing is drawn between its begin and end, so the predicate is false and, set with the value FALSE, skips what
// Direct3D 11 predicates
ID3D11Predicate *false_predicate(av::D3d11HostDevice &device)
{
    const D3D11_QUERY_DESC desc = {D3D11_QUERY_OCCLUSION_PREDICATE, 0u};
    ID3D11Predicate *predicate = nullptr;
    CHECK(SUCCEEDED(device.device()->CreatePredicate(&desc, &predicate)));
    if (predicate == nullptr) return nullptr;
    device.context()->Begin(predicate);
    device.context()->End(predicate);
    return predicate;
}

// The first texel of a subresource, read through a staging copy made while nothing is predicated
std::uint32_t first_texel_of(av::D3d11HostDevice &device, ID3D11Texture2D *texture, UINT subresource)
{
    D3D11_TEXTURE2D_DESC desc = {};
    texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0u;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0u;
    ID3D11Texture2D *staging = nullptr;
    CHECK(SUCCEEDED(device.device()->CreateTexture2D(&desc, nullptr, &staging)));
    if (staging == nullptr) return 0u;
    ID3D11DeviceContext4 *const context = device.context();
    context->CopySubresourceRegion(staging, subresource, 0u, 0u, 0u, texture, subresource, nullptr);
    std::uint32_t texel = 0u;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    CHECK(SUCCEEDED(context->Map(staging, subresource, D3D11_MAP_READ, 0u, &mapped)));
    if (mapped.pData != nullptr) {
        std::memcpy(&texel, mapped.pData, sizeof(texel));
        context->Unmap(staging, subresource);
    }
    staging->Release();
    return texel;
}

// A row-major texture of the default usage keeps a copy of its subresource in a buffer, which a map reads back into
// and an unmap uploads from: copies Direct3D 11 does not predicate
ID3D11Texture2D *mappable_default_texture(av::D3d11HostDevice &device, std::uint32_t made, std::uint32_t holds)
{
    std::uint32_t texels[predicated_side * predicated_side];
    for (std::uint32_t &texel : texels) texel = made;
    const D3D11_SUBRESOURCE_DATA initial = {texels, predicated_side * 4u, 0u};
    const D3D11_TEXTURE2D_DESC1 desc = {predicated_side, predicated_side, 1u, 1u, DXGI_FORMAT_R8G8B8A8_UNORM, {1u, 0u},
                                        D3D11_USAGE_DEFAULT, 0u, D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE, 0u,
                                        D3D11_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D11Texture2D1 *texture = nullptr;
    CHECK(SUCCEEDED(device.device()->CreateTexture2D1(&desc, &initial, &texture)));
    if (texture == nullptr) return nullptr;
    for (std::uint32_t &texel : texels) texel = holds;
    device.context()->UpdateSubresource(texture, 0u, nullptr, texels, predicated_side * 4u, 0u);
    return texture;
}

}

TEST(d3d_backend_device, a_map_under_a_predicate_that_skips_reads_back_what_the_texture_holds)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    device->lock(nullptr);
    ID3D11Texture2D *const texture = mappable_default_texture(*device, texel_red, texel_blue);
    ID3D11Predicate *const predicate = false_predicate(*device);
    ID3D11DeviceContext4 *const context = device->context();

    context->SetPredication(predicate, FALSE);
    std::uint32_t texel = 0u;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    CHECK(SUCCEEDED(context->Map(texture, 0u, D3D11_MAP_READ, 0u, &mapped)));
    if (mapped.pData != nullptr) {
        std::memcpy(&texel, mapped.pData, sizeof(texel));
        context->Unmap(texture, 0u);
    }
    context->SetPredication(nullptr, FALSE);
    CHECK_EQ(texel, texel_blue);

    predicate->Release();
    texture->Release();
    device->unlock();
    CHECK(!device->lost());
}

TEST(d3d_backend_device, an_unmap_under_a_predicate_that_skips_uploads_what_the_map_wrote)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    device->lock(nullptr);
    ID3D11Texture2D *const texture = mappable_default_texture(*device, texel_red, texel_blue);
    ID3D11Predicate *const predicate = false_predicate(*device);
    ID3D11DeviceContext4 *const context = device->context();

    context->SetPredication(predicate, FALSE);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    CHECK(SUCCEEDED(context->Map(texture, 0u, D3D11_MAP_WRITE, 0u, &mapped)));
    if (mapped.pData != nullptr) {
        for (UINT row = 0u; row < predicated_side; row++)
            for (UINT column = 0u; column < predicated_side; column++)
                std::memcpy(static_cast<std::uint8_t *>(mapped.pData) + row * mapped.RowPitch + column * 4u, &texel_green,
                            sizeof(texel_green));
        context->Unmap(texture, 0u);
    }
    context->SetPredication(nullptr, FALSE);
    CHECK_EQ(first_texel_of(*device, texture, 0u), texel_green);

    predicate->Release();
    texture->Release();
    device->unlock();
    CHECK(!device->lost());
}

TEST(d3d_backend_device, a_command_list_run_under_a_predicate_that_skips_runs_what_it_recorded_and_the_predicate_holds_after)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    device->lock(nullptr);
    const D3D11_TEXTURE2D_DESC desc = {predicated_side, predicated_side, 1u, 1u, DXGI_FORMAT_R8G8B8A8_UNORM, {1u, 0u},
                                       D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0u, 0u};
    ID3D11Texture2D *target = nullptr;
    ID3D11RenderTargetView *view = nullptr;
    ID3D11DeviceContext *deferred = nullptr;
    ID3D11CommandList *list = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&desc, nullptr, &target)));
    CHECK(SUCCEEDED(device->device()->CreateRenderTargetView(target, nullptr, &view)));
    CHECK(SUCCEEDED(device->device()->CreateDeferredContext(0u, &deferred)));
    constexpr float red[4] = {1.0f, 0.0f, 0.0f, 1.0f}, green[4] = {0.0f, 1.0f, 0.0f, 1.0f},
                    blue[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    deferred->ClearRenderTargetView(view, red);
    CHECK(SUCCEEDED(deferred->FinishCommandList(FALSE, &list)));
    ID3D11Predicate *const predicate = false_predicate(*device);
    ID3D11DeviceContext4 *const context = device->context();

    context->ClearRenderTargetView(view, blue);
    context->SetPredication(predicate, FALSE);
    context->ExecuteCommandList(list, TRUE);
    context->ClearRenderTargetView(view, green);
    context->SetPredication(nullptr, FALSE);
    CHECK_EQ(first_texel_of(*device, target, 0u), texel_red);

    predicate->Release();
    list->Release();
    deferred->Release();
    view->Release();
    target->Release();
    device->unlock();
    CHECK(!device->lost());
}

TEST(d3d_backend_device, a_video_blit_under_a_predicate_that_skips_writes_its_output_and_the_predicate_holds_after)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    device->lock(nullptr);
    ID3D11VideoDevice *video = nullptr;
    ID3D11VideoContext *video_context = nullptr;
    CHECK(SUCCEEDED(device->device()->QueryInterface(__uuidof(ID3D11VideoDevice), reinterpret_cast<void **>(&video))));
    CHECK(SUCCEEDED(
        device->context()->QueryInterface(__uuidof(ID3D11VideoContext), reinterpret_cast<void **>(&video_context))));
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content = {};
    content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content.InputWidth = predicated_side;
    content.InputHeight = predicated_side;
    content.OutputWidth = predicated_side;
    content.OutputHeight = predicated_side;
    content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    ID3D11VideoProcessorEnumerator *enumerator = nullptr;
    ID3D11VideoProcessor *processor = nullptr;
    CHECK(SUCCEEDED(video->CreateVideoProcessorEnumerator(&content, &enumerator)));
    CHECK(SUCCEEDED(video->CreateVideoProcessor(enumerator, 0u, &processor)));
    const D3D11_TEXTURE2D_DESC desc = {predicated_side, predicated_side, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u},
                                       D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0u, 0u};
    ID3D11Texture2D *source = nullptr, *target = nullptr, *reference = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&desc, nullptr, &source)));
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&desc, nullptr, &target)));
    CHECK(SUCCEEDED(device->device()->CreateTexture2D(&desc, nullptr, &reference)));
    ID3D11RenderTargetView *source_view = nullptr, *target_view = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateRenderTargetView(source, nullptr, &source_view)));
    CHECK(SUCCEEDED(device->device()->CreateRenderTargetView(target, nullptr, &target_view)));
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC input = {};
    input.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC output = {};
    output.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    ID3D11VideoProcessorInputView *input_view = nullptr;
    ID3D11VideoProcessorOutputView *output_view = nullptr, *reference_view = nullptr;
    CHECK(SUCCEEDED(video->CreateVideoProcessorInputView(source, enumerator, &input, &input_view)));
    CHECK(SUCCEEDED(video->CreateVideoProcessorOutputView(target, enumerator, &output, &output_view)));
    CHECK(SUCCEEDED(video->CreateVideoProcessorOutputView(reference, enumerator, &output, &reference_view)));
    D3D11_VIDEO_PROCESSOR_STREAM stream = {};
    stream.Enable = TRUE;
    stream.pInputSurface = input_view;
    constexpr float red[4] = {1.0f, 0.0f, 0.0f, 1.0f}, green[4] = {0.0f, 1.0f, 0.0f, 1.0f},
                    blue[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    constexpr std::uint32_t bgra_blue = 0xff0000ffu;
    ID3D11DeviceContext4 *const context = device->context();
    context->ClearRenderTargetView(source_view, red);
    context->ClearRenderTargetView(target_view, blue);
    CHECK(SUCCEEDED(video_context->VideoProcessorBlt(processor, reference_view, 0u, 1u, &stream)));
    ID3D11Predicate *const predicate = false_predicate(*device);

    context->SetPredication(predicate, FALSE);
    CHECK(SUCCEEDED(video_context->VideoProcessorBlt(processor, output_view, 0u, 1u, &stream)));
    context->ClearRenderTargetView(target_view, green);
    context->SetPredication(nullptr, FALSE);
    const std::uint32_t blitted = first_texel_of(*device, target, 0u);
    CHECK_EQ(blitted, first_texel_of(*device, reference, 0u));
    CHECK(blitted != bgra_blue);

    predicate->Release();
    reference_view->Release();
    output_view->Release();
    input_view->Release();
    target_view->Release();
    source_view->Release();
    reference->Release();
    target->Release();
    source->Release();
    processor->Release();
    enumerator->Release();
    video_context->Release();
    video->Release();
    device->unlock();
    CHECK(!device->lost());
}

namespace {

// A buffer of dwords counting up from the first
ID3D11Buffer *counting_buffer(av::D3d11HostDevice &device, UINT dwords, std::uint32_t first, UINT bind, UINT cpu = 0u,
                              UINT misc = 0u)
{
    std::vector<std::uint32_t> values(dwords);
    for (UINT at = 0u; at < dwords; at++) values[at] = first + at;
    const D3D11_SUBRESOURCE_DATA initial = {values.data(), 0u, 0u};
    const D3D11_BUFFER_DESC desc = {dwords * 4u, D3D11_USAGE_DEFAULT, bind, cpu, misc, misc ? 4u : 0u};
    ID3D11Buffer *buffer = nullptr;
    CHECK(SUCCEEDED(device.device()->CreateBuffer(&desc, &initial, &buffer)));
    return buffer;
}

// A dword of a buffer, read through a staging copy made while nothing is predicated
std::uint32_t dword_of(av::D3d11HostDevice &device, ID3D11Buffer *buffer, UINT dword)
{
    const D3D11_BUFFER_DESC desc = {4u, D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u, 0u};
    ID3D11Buffer *staging = nullptr;
    CHECK(SUCCEEDED(device.device()->CreateBuffer(&desc, nullptr, &staging)));
    if (staging == nullptr || buffer == nullptr) return 0u;
    ID3D11DeviceContext4 *const context = device.context();
    const D3D11_BOX box = {dword * 4u, 0u, 0u, dword * 4u + 4u, 1u, 1u};
    context->CopySubresourceRegion(staging, 0u, 0u, 0u, 0u, buffer, 0u, &box);
    std::uint32_t value = 0u;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    CHECK(SUCCEEDED(context->Map(staging, 0u, D3D11_MAP_READ, 0u, &mapped)));
    if (mapped.pData != nullptr) {
        std::memcpy(&value, mapped.pData, sizeof(value));
        context->Unmap(staging, 0u);
    }
    staging->Release();
    return value;
}

ID3D11UnorderedAccessView *counted_view(av::D3d11HostDevice &device, ID3D11Buffer *buffer, UINT elements)
{
    D3D11_UNORDERED_ACCESS_VIEW_DESC desc = {};
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    desc.Buffer = {0u, elements, D3D11_BUFFER_UAV_FLAG_COUNTER};
    ID3D11UnorderedAccessView *view = nullptr;
    CHECK(SUCCEEDED(device.device()->CreateUnorderedAccessView(buffer, &desc, &view)));
    return view;
}

void set_count(ID3D11DeviceContext *context, ID3D11UnorderedAccessView *view, UINT count)
{
    ID3D11UnorderedAccessView *const none = nullptr;
    context->CSSetUnorderedAccessViews(0u, 1u, &view, &count);
    context->CSSetUnorderedAccessViews(0u, 1u, &none, nullptr);
}

// A texture of two levels Direct3D 11 generates mips for, its first level red and its second blue
ID3D11Texture2D *mip_texture(av::D3d11HostDevice &device, DXGI_FORMAT format, ID3D11ShaderResourceView *&view)
{
    const D3D11_TEXTURE2D_DESC desc = {predicated_side, predicated_side, 2u, 1u, format, {1u, 0u},
                                       D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0u,
                                       D3D11_RESOURCE_MISC_GENERATE_MIPS};
    ID3D11Texture2D *texture = nullptr;
    CHECK(SUCCEEDED(device.device()->CreateTexture2D(&desc, nullptr, &texture)));
    if (texture == nullptr) return nullptr;
    CHECK(SUCCEEDED(device.device()->CreateShaderResourceView(texture, nullptr, &view)));
    std::uint32_t texels[predicated_side * predicated_side];
    for (std::uint32_t &texel : texels) texel = texel_red;
    device.context()->UpdateSubresource(texture, 0u, nullptr, texels, predicated_side * 4u, 0u);
    for (std::uint32_t &texel : texels) texel = texel_blue;
    device.context()->UpdateSubresource(texture, 1u, nullptr, texels, predicated_side * 2u, 0u);
    return texture;
}

ID3D11Texture2D *staging_texture(av::D3d11HostDevice &device, std::uint32_t holds)
{
    const D3D11_TEXTURE2D_DESC desc = {predicated_side, predicated_side, 1u, 1u, DXGI_FORMAT_R8G8B8A8_UNORM, {1u, 0u},
                                       D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE, 0u};
    ID3D11Texture2D *texture = nullptr;
    CHECK(SUCCEEDED(device.device()->CreateTexture2D(&desc, nullptr, &texture)));
    if (texture == nullptr) return nullptr;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    CHECK(SUCCEEDED(device.context()->Map(texture, 0u, D3D11_MAP_WRITE, 0u, &mapped)));
    if (mapped.pData != nullptr) {
        for (UINT row = 0u; row < predicated_side; row++)
            for (UINT column = 0u; column < predicated_side; column++)
                std::memcpy(static_cast<std::uint8_t *>(mapped.pData) + row * mapped.RowPitch + column * 4u, &holds,
                            sizeof(holds));
        device.context()->Unmap(texture, 0u);
    }
    return texture;
}

// Conditional rendering skips draws and dispatches only. Buffer copies and updates, the structure count copy, the
// clear of a raw buffer view, copies between staging textures and mip generation by blits are transfers, and an
// update of a buffer the CPU may write goes through its mapping.
void check_predicated_buffer_operations(BOOL predicate_value)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    device->lock(nullptr);
    const bool performed = predicate_value != FALSE;
    ID3D11Buffer *const copy_dst = counting_buffer(*device, 64u, 1000u, 0u);
    ID3D11Buffer *const copy_src = counting_buffer(*device, 64u, 2000u, 0u);
    ID3D11Buffer *const region = counting_buffer(*device, 64u, 3000u, 0u);
    ID3D11Buffer *const small_update = counting_buffer(*device, 64u, 4000u, 0u);
    ID3D11Buffer *const large_update = counting_buffer(*device, 256u, 5000u, 0u);
    ID3D11Buffer *const count_dst = counting_buffer(*device, 4u, 6000u, 0u);
    ID3D11Buffer *const counted = counting_buffer(*device, 16u, 0u, D3D11_BIND_UNORDERED_ACCESS, 0u,
                                                  D3D11_RESOURCE_MISC_BUFFER_STRUCTURED);
    ID3D11Buffer *const recounted = counting_buffer(*device, 16u, 0u, D3D11_BIND_UNORDERED_ACCESS, 0u,
                                                    D3D11_RESOURCE_MISC_BUFFER_STRUCTURED);
    ID3D11Buffer *const cleared = counting_buffer(*device, 16u, 7000u, D3D11_BIND_UNORDERED_ACCESS);
    ID3D11Buffer *const mapped_update = counting_buffer(*device, 16u, 8000u, 0u, D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE);
    ID3D11UnorderedAccessView *const count_view = counted_view(*device, counted, 16u);
    ID3D11UnorderedAccessView *const recount_view = counted_view(*device, recounted, 16u);
    D3D11_UNORDERED_ACCESS_VIEW_DESC clear_desc = {};
    clear_desc.Format = DXGI_FORMAT_R32_UINT;
    clear_desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    clear_desc.Buffer = {0u, 16u, 0u};
    ID3D11UnorderedAccessView *clear_view = nullptr;
    CHECK(SUCCEEDED(device->device()->CreateUnorderedAccessView(cleared, &clear_desc, &clear_view)));
    ID3D11ShaderResourceView *computed_mips_view = nullptr, *rendered_mips_view = nullptr;
    ID3D11Texture2D *const computed_mips = mip_texture(*device, DXGI_FORMAT_R8G8B8A8_UNORM, computed_mips_view);
    ID3D11Texture2D *const rendered_mips = mip_texture(*device, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, rendered_mips_view);
    ID3D11Texture2D *const staged_src = staging_texture(*device, texel_green);
    ID3D11Texture2D *const staged_dst = staging_texture(*device, texel_blue);
    ID3D11DeviceContext4 *const context = device->context();
    set_count(context, count_view, 7u);
    ID3D11Predicate *const predicate = false_predicate(*device);

    context->SetPredication(predicate, predicate_value);
    context->CopyResource(copy_dst, copy_src);
    const D3D11_BOX overlapping = {64u, 0u, 0u, 192u, 1u, 1u};
    context->CopySubresourceRegion(region, 0u, 0u, 0u, 0u, region, 0u, &overlapping);
    const std::uint32_t small_data[4] = {77u, 78u, 79u, 80u};
    const D3D11_BOX small_box = {8u, 0u, 0u, 24u, 1u, 1u};
    context->UpdateSubresource(small_update, 0u, &small_box, small_data, 0u, 0u);
    std::uint32_t large_data[128];
    for (std::uint32_t at = 0u; at < 128u; at++) large_data[at] = 88u + at;
    const D3D11_BOX large_box = {0u, 0u, 0u, sizeof(large_data), 1u, 1u};
    context->UpdateSubresource(large_update, 0u, &large_box, large_data, 0u, 0u);
    context->CopyStructureCount(count_dst, 4u, count_view);
    const UINT clear_value[4] = {55u, 55u, 55u, 55u};
    context->ClearUnorderedAccessViewUint(clear_view, clear_value);
    std::uint32_t mapped_data[16];
    for (std::uint32_t at = 0u; at < 16u; at++) mapped_data[at] = 99u + at;
    context->UpdateSubresource(mapped_update, 0u, nullptr, mapped_data, 0u, 0u);
    context->GenerateMips(computed_mips_view);
    context->GenerateMips(rendered_mips_view);
    context->CopyResource(staged_dst, staged_src);
    // Binding a view with a count sets the count, which Direct3D 11 does not predicate
    set_count(context, recount_view, 9u);
    context->SetPredication(nullptr, FALSE);

    CHECK_EQ(dword_of(*device, copy_dst, 5u), performed ? 2005u : 1005u);
    CHECK_EQ(dword_of(*device, region, 0u), performed ? 3016u : 3000u);
    CHECK_EQ(dword_of(*device, small_update, 2u), performed ? 77u : 4002u);
    CHECK_EQ(dword_of(*device, large_update, 3u), performed ? 91u : 5003u);
    CHECK_EQ(dword_of(*device, count_dst, 1u), performed ? 7u : 6001u);
    CHECK_EQ(dword_of(*device, cleared, 4u), performed ? 55u : 7004u);
    CHECK_EQ(dword_of(*device, mapped_update, 2u), performed ? 101u : 8002u);
    CHECK_EQ(first_texel_of(*device, computed_mips, 1u), performed ? texel_red : texel_blue);
    CHECK_EQ(first_texel_of(*device, rendered_mips, 1u), performed ? texel_red : texel_blue);
    CHECK_EQ(first_texel_of(*device, staged_dst, 0u), performed ? texel_green : texel_blue);
    context->CopyStructureCount(count_dst, 0u, recount_view);
    CHECK_EQ(dword_of(*device, count_dst, 0u), 9u);

    predicate->Release();
    staged_dst->Release();
    staged_src->Release();
    rendered_mips_view->Release();
    rendered_mips->Release();
    computed_mips_view->Release();
    computed_mips->Release();
    clear_view->Release();
    recount_view->Release();
    count_view->Release();
    for (ID3D11Buffer *buffer : {copy_dst, copy_src, region, small_update, large_update, count_dst, counted, recounted,
                                 cleared, mapped_update})
        buffer->Release();
    device->unlock();
    CHECK(!device->lost());
}

}

TEST(d3d_backend_device, predicated_buffer_copies_updates_counts_clears_and_mip_generation_are_skipped_when_the_predicate_equals_the_value)
{
    check_predicated_buffer_operations(FALSE);
}

TEST(d3d_backend_device, predicated_buffer_copies_updates_counts_clears_and_mip_generation_run_when_the_predicate_differs_from_the_value)
{
    check_predicated_buffer_operations(TRUE);
}

namespace {

constexpr std::uint32_t query_occlusion = 1u;
constexpr std::uint32_t query_pairs_past_one_predicate_buffer = 2100u;

class DxvkConfigScope {
public:
    explicit DxvkConfigScope(const char *line);
    ~DxvkConfigScope();
    DxvkConfigScope(const DxvkConfigScope &) = delete;
    DxvkConfigScope &operator=(const DxvkConfigScope &) = delete;

private:
    bool had_ = false;
    char previous_[512] = {};
};

DxvkConfigScope::DxvkConfigScope(const char *line)
{
    const char *const was = std::getenv("DXVK_CONFIG");
    had_ = was != nullptr;
    if (had_) std::snprintf(previous_, sizeof previous_, "%s", was);
    setenv("DXVK_CONFIG", line, 1);
}

DxvkConfigScope::~DxvkConfigScope()
{
    if (had_) setenv("DXVK_CONFIG", previous_, 1);
    else unsetenv("DXVK_CONFIG");
}

void check_predicate_over_many_query_slots(std::uint32_t predicate_value)
{
    // Without implicit flushes no slot completes, and folds into the query's accumulated result,
    // before the predicate is set: the predicate spans every slot, as on a GPU that lags behind
    const DxvkConfigScope unflushed("d3d11.reproducibleCommandStream = True");
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    bind_triangle(wire);

    constexpr std::uint32_t cleared = 20u, nested_query = 51u;
    CHECK(av_d3d_CreateResource(wire, cleared, texture_desc(format_b8g8r8a8, bind_render_target), 0u, 0u, 0u));
    CHECK(av_d3d_CreateRenderTargetView(wire, 21u, view_desc(cleared, format_b8g8r8a8, rtv_texture2d)));
    CHECK(av_d3d_ClearRenderTargetView(wire, 21u, Float4{{1.0f, 0.0f, 0.0f, 1.0f}}));
    CHECK(av_d3d_CreateQuery(wire, predicate_query, query_occlusion_predicate, 0u));
    CHECK(av_d3d_CreateQuery(wire, nested_query, query_occlusion, 0u));

    // Each begin and end of another occlusion query inside the render pass the draw opened
    // restarts the GPU query, so the predicate spans two more slots per pair. One batch
    // keeps the executor from signalling, and so flushing, between them.
    wire.open_batch();
    CHECK(av_d3d_BeginQuery(wire, predicate_query));
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    bool nested = true;
    for (std::uint32_t pair = 0u; pair < query_pairs_past_one_predicate_buffer; pair++)
        nested = av_d3d_BeginQuery(wire, nested_query) && av_d3d_EndQuery(wire, nested_query) && nested;
    CHECK(nested);
    CHECK(av_d3d_EndQuery(wire, predicate_query));

    CHECK(av_d3d_SetPredication(wire, predicate_query, predicate_value));
    CHECK(av_d3d_ClearRenderTargetView(wire, 21u, Float4{{0.0f, 1.0f, 0.0f, 1.0f}}));
    CHECK(av_d3d_SetPredication(wire, 0u, 0u));
    wire.close_batch();
    CHECK_EQ(first_texel(wire, cleared), predicate_value != 0u ? 0xffff0000u : 0xff00ff00u);
    CHECK_EQ(wire.refused(), 0u);

    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    backend.shut_down();
}

}

TEST(d3d_backend_device, a_predicate_whose_query_spans_more_gpu_queries_than_one_predicate_buffer_holds_still_predicates)
{
    check_predicate_over_many_query_slots(1u);
    check_predicate_over_many_query_slots(0u);
}

namespace {

struct CountedGate {
    std::uint8_t               uuid[16] = {};
    std::atomic<std::uint32_t> held{0u};
    std::atomic<std::uint32_t> entries{0u};
    std::atomic<std::uint32_t> unbalanced{0u};
    std::atomic<bool>          refuses{false};
    std::atomic<std::uint32_t> admitted{0u};
    std::atomic<std::uint32_t> returned{0u};
    std::atomic<std::uint32_t> ungated{0u};
    std::atomic<bool>          full{false};
    std::atomic<std::uint32_t> refusals{0u};
    std::atomic<std::uint32_t> turned_away{0u};
};

void *counted_gate_of(void *self, const std::uint8_t *uuid)
{
    CountedGate &gate = *static_cast<CountedGate *>(self);
    return std::memcmp(uuid, gate.uuid, sizeof gate.uuid) == 0 ? &gate : nullptr;
}

int counted_enter(void *self)
{
    CountedGate &gate = *static_cast<CountedGate *>(self);
    if (gate.refuses.load()) {
        gate.refusals++;
        return 0;
    }
    if (gate.held.fetch_add(1u) != 0u) gate.unbalanced++;
    return 1;
}

void counted_leave(void *self)
{
    CountedGate &gate = *static_cast<CountedGate *>(self);
    if (gate.held.fetch_sub(1u) != 1u) gate.unbalanced++;
    gate.entries++;
}

int  counted_share(void *) { return 1; }
void counted_unshare(void *) {}

int counted_admit_device(void *self, VkPhysicalDevice_T *, const VkDeviceCreateInfo *create, std::uint32_t *slots)
{
    CountedGate &gate = *static_cast<CountedGate *>(self);
    if (gate.held.load() != 1u) gate.ungated++;
    if (gate.full.load()) {
        gate.turned_away++;
        return 0;
    }
    *slots = create->queueCreateInfoCount;
    gate.admitted += *slots;
    return 1;
}

void counted_return_device(void *self, std::uint32_t slots)
{
    CountedGate &gate = *static_cast<CountedGate *>(self);
    if (gate.held.load() != 1u) gate.ungated++;
    gate.returned += slots;
}

}

TEST(d3d_backend_device, every_host_d3d_runtime_creates_and_destroys_its_vulkan_devices_inside_the_lifecycle_gate_of_their_gpu)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    if (host_device(apis) == nullptr) return;
    std::uint32_t index = 0u;
    while (apis.d3d11_device(index) == nullptr) index++;
    av::D3dRuntime runtime;
    CHECK(runtime.open());
    CountedGate counted;
    apis.gpu_uuid(index, counted.uuid);
    const AvLifecycleGates table = {sizeof(AvLifecycleGates), &counted, counted_gate_of, counted_enter,
                                    counted_leave, counted_share, counted_unshare, counted_admit_device,
                                    counted_return_device};
    CHECK_EQ(runtime.give_lifecycle_gates(table), 3u);
    IDXGIAdapter1 *const adapter = runtime.adapter_for(counted.uuid);
    CHECK(adapter != nullptr);
    ID3D11Device        *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    std::uint32_t        level = 0u;
    CHECK(adapter != nullptr && SUCCEEDED(runtime.create_device11(adapter, device, context, level)));
    CHECK_EQ(counted.entries.load(), 1u);
    const std::uint32_t held11 = counted.admitted.load();
    CHECK(held11 >= 1u);
    CHECK_EQ(counted.returned.load(), 0u);
    if (context != nullptr) context->Release();
    if (device != nullptr) device->Release();
    const std::uint32_t after11 = counted.entries.load();
    CHECK_EQ(after11, 2u);
    CHECK_EQ(counted.returned.load(), held11);
    void *device12 = nullptr;
    if (SUCCEEDED(runtime.create_device12(counted.uuid, device12)) && device12 != nullptr) {
        CHECK_EQ(counted.entries.load(), after11 + 1u);
        CHECK(counted.admitted.load() > held11);
        CHECK_EQ(counted.returned.load(), held11);
        static_cast<IUnknown *>(device12)->Release();
        CHECK_EQ(counted.entries.load(), after11 + 2u);
        CHECK_EQ(counted.returned.load(), counted.admitted.load());
    }
    const std::uint32_t before_full = counted.entries.load();
    const std::uint32_t admitted_before_full = counted.admitted.load();
    counted.full = true;
    ID3D11Device        *unadmitted = nullptr;
    ID3D11DeviceContext *unadmitted_context = nullptr;
    CHECK(adapter != nullptr && FAILED(runtime.create_device11(adapter, unadmitted, unadmitted_context, level)));
    CHECK(unadmitted == nullptr);
    void *unadmitted12 = nullptr;
    CHECK(FAILED(runtime.create_device12(counted.uuid, unadmitted12)) || unadmitted12 == nullptr);
    counted.full = false;
    CHECK(counted.entries.load() > before_full);
    CHECK_EQ(counted.admitted.load(), admitted_before_full);
    CHECK_EQ(counted.returned.load(), admitted_before_full);
    CHECK_EQ(counted.ungated.load(), 0u);
    const std::uint32_t before_refusal = counted.entries.load();
    counted.refuses = true;
    ID3D11Device        *refused = nullptr;
    ID3D11DeviceContext *refused_context = nullptr;
    CHECK(adapter != nullptr && FAILED(runtime.create_device11(adapter, refused, refused_context, level)));
    CHECK(refused == nullptr);
    counted.refuses = false;
    CHECK_EQ(counted.entries.load(), before_refusal);
    if (adapter != nullptr) adapter->Release();
    CHECK_EQ(counted.held.load(), 0u);
    CHECK_EQ(counted.unbalanced.load(), 0u);
    static av::HostLifecycleGates none;
    CHECK_EQ(runtime.give_lifecycle_gates(none.abi()), 3u);
}

TEST(d3d_backend_device, a_device_the_lifecycle_gate_refuses_is_asked_for_once_and_not_again_in_safe_mode)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    if (host_device(apis) == nullptr) return;
    std::uint32_t index = 0u;
    while (apis.d3d11_device(index) == nullptr) index++;
    av::D3dRuntime runtime;
    CHECK(runtime.open());
    CountedGate counted;
    apis.gpu_uuid(index, counted.uuid);
    const AvLifecycleGates table = {sizeof(AvLifecycleGates), &counted, counted_gate_of, counted_enter,
                                    counted_leave, counted_share, counted_unshare, counted_admit_device,
                                    counted_return_device};
    CHECK_EQ(runtime.give_lifecycle_gates(table), 3u);
    IDXGIAdapter1 *const adapter = runtime.adapter_for(counted.uuid);
    CHECK(adapter != nullptr);
    ID3D11Device        *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    std::uint32_t        level = 0u;
    counted.refuses = true;
    CHECK(adapter != nullptr && FAILED(runtime.create_device11(adapter, device, context, level)));
    CHECK(device == nullptr);
    CHECK_EQ(counted.refusals.load(), 1u);
    CHECK_EQ(counted.entries.load(), 0u);
    counted.refuses = false;
    counted.full = true;
    CHECK(adapter != nullptr && FAILED(runtime.create_device11(adapter, device, context, level)));
    CHECK(device == nullptr);
    CHECK_EQ(counted.turned_away.load(), 1u);
    CHECK_EQ(counted.entries.load(), 1u);
    counted.full = false;
    CHECK_EQ(counted.admitted.load(), 0u);
    CHECK_EQ(counted.held.load(), 0u);
    CHECK_EQ(counted.unbalanced.load(), 0u);
    if (adapter != nullptr) adapter->Release();
    static av::HostLifecycleGates none;
    CHECK_EQ(runtime.give_lifecycle_gates(none.abi()), 3u);
}

TEST(d3d_backend_device, a_device_of_the_host_runtime_holds_one_account_of_the_gate_while_it_lives_and_gives_every_byte_back_when_destroyed)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    if (chosen_device(apis, index) == nullptr) return;
    av::VramLedger *const    vram = apis.vram_ledger(index);
    av::HostRamLedger *const host = apis.host_ram_ledger();
    av::D3dRuntime runtime;
    CHECK(runtime.open());
    std::uint8_t uuid[16] = {};
    apis.gpu_uuid(index, uuid);
    IDXGIAdapter1 *const adapter = runtime.adapter_for(uuid);
    CHECK(adapter != nullptr);
    const av::VramGate &gate = apis.vram_gate();
    const std::uint32_t live_at_start = gate.live();
    const std::uint64_t leaked_at_start = gate.leaked();
    const std::uint64_t leaked_host_at_start = gate.leaked_host();
    const std::uint64_t charged_at_start = vram->used() + host->used();
    const D3D11_BUFFER_DESC staging = {16u << 10u, D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u, 0u};
    const D3D11_TEXTURE2D_DESC texture = {256u, 256u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1u, 0u},
                                          D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0u, 0u};
    ID3D11Device        *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    std::uint32_t        level = 0u;
    CHECK(adapter != nullptr && SUCCEEDED(runtime.create_device11(adapter, device, context, level)));
    if (device != nullptr) {
        CHECK_EQ(gate.live(), live_at_start + 1u);
        ID3D11Buffer    *buffer = nullptr;
        ID3D11Texture2D *image = nullptr;
        CHECK(SUCCEEDED(device->CreateBuffer(&staging, nullptr, &buffer)));
        CHECK(SUCCEEDED(device->CreateTexture2D(&texture, nullptr, &image)));
        CHECK(vram->used() + host->used() > charged_at_start);
        if (image != nullptr) image->Release();
        if (buffer != nullptr) buffer->Release();
        if (context != nullptr) context->Release();
        device->Release();
    }
    if (adapter != nullptr) adapter->Release();
    CHECK_EQ(gate.live(), live_at_start);
    CHECK_EQ(gate.leaked(), leaked_at_start);
    CHECK_EQ(gate.leaked_host(), leaked_host_at_start);
    CHECK_EQ(vram->used() + host->used(), charged_at_start);
}

TEST(d3d_backend_device, creates_past_the_leased_room_are_refused_up_front_and_the_device_keeps_drawing_its_earlier_objects)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t      index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    make_triangle(wire);
    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));

    constexpr std::uint64_t room = std::uint64_t{160} << 20u;
    av::LeaseRig lease(apis.vram_ledger(index), apis.host_ram_ledger(), room);
    backend.lease_from(&lease.host());
    ResourceDesc texture = {};
    texture.dimension = 3u;
    texture.width = 1024u;
    texture.height = 1024u;
    texture.depth_or_array = 1u;
    texture.mip_levels = 1u;
    texture.format = format_b8g8r8a8;
    texture.sample_count = 1u;
    texture.bind_flags = bind_render_target;
    const std::uint64_t each = av::ResourceFootprint(texture).leased(0u);
    CHECK_EQ(each, std::uint64_t{4} << 20u);
    const std::uint64_t before = lease.in_use();
    constexpr std::uint32_t first = 100u;
    std::uint32_t made = 0u, refused = 0u;
    while (refused < 4u && made < 256u) {
        if (!lease.admit(each)) {
            refused++;
            continue;
        }
        CHECK(av_d3d_CreateResource(wire, first + made, texture, 0u, 0u, 0u));
        made++;
    }
    CHECK(refused == 4u);
    CHECK(made >= 8u);
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    const std::uint64_t used = lease.in_use() - before;
    std::fprintf(stderr, "d3d11 lease: %u textures, %llu bytes estimated, %llu bytes the host runtime took\n", made,
                 static_cast<unsigned long long>(each * made), static_cast<unsigned long long>(used));

    static std::uint8_t pixels[size * size * 4u];
    std::uint32_t row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    hresult = 1u;
    CHECK(av_d3d_ReadSubresourceRange(wire, first + made - 1u, 0u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, 16u,
                                      &read));
    CHECK_EQ(hresult, 0u);
    bind_triangle(wire);
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    hresult = 1u;
    CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(pixel(pixels, size - 4u, size / 2u), 0xff0000ffu);
    CHECK_EQ(pixel(pixels, 4u, size / 2u) & 0xff00ffffu, 0xff000000u);

    const std::uint32_t freed = made / 2u;
    for (std::uint32_t at = 0u; at < freed; at++) {
        CHECK(av_d3d_DestroyObject(wire, first + at));
        lease.credit(each);
    }
    for (std::uint32_t at = 0u; at < freed; at++) {
        CHECK(lease.admit(each));
        CHECK(av_d3d_CreateResource(wire, first + made + at, texture, 0u, 0u, 0u));
    }
    hresult = 1u;
    CHECK(av_d3d_ReadSubresourceRange(wire, first + made + freed - 1u, 0u, 0u, &hresult, &row_pitch, &depth_pitch, pixels,
                                      16u, &read));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK_EQ(lease.guest().left(av::LeaseRecord::Kind::device), lease.host().idle(av::LeaseRecord::Kind::device));
    CHECK(backend.invariants_hold());
    backend.shut_down();
}

TEST(d3d_backend_device, a_texture_or_view_the_host_refuses_to_make_never_removes_the_device_however_it_is_used)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend     held(first_backend, rig.log);
    av::D3dBackend &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);

    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    make_triangle(wire);
    bind_triangle(wire);

    constexpr std::uint32_t refused_texture = 60u, refused_view = 61u, refused_target = 62u, good_texture = 63u,
                            view_of_good = 64u;
    constexpr std::uint32_t bind_shader_resource = 0x8u, stage_pixel = 4u, srv_texture2d = 4u, rgba8 = 28u,
                            depth32 = 40u;
    ResourceDesc texture = {};
    texture.dimension = 3u;
    texture.width = size;
    texture.height = size;
    texture.depth_or_array = 1u;
    texture.mip_levels = 1u;
    texture.format = rgba8;
    texture.sample_count = 3u;
    texture.bind_flags = bind_shader_resource;
    CHECK(av_d3d_CreateResource(wire, refused_texture, texture, 0u, 0u, 0u));
    texture.sample_count = 1u;
    CHECK(av_d3d_CreateResource(wire, good_texture, texture, 0u, 0u, 0u));

    ViewDesc sampled = {};
    sampled.resource = refused_texture;
    sampled.format = rgba8;
    sampled.dimension = srv_texture2d;
    sampled.args[1] = 1u;
    CHECK(av_d3d_CreateShaderResourceView(wire, refused_view, sampled));
    ViewDesc target = sampled;
    CHECK(av_d3d_CreateRenderTargetView(wire, refused_target, target));
    ViewDesc mismatched = sampled;
    mismatched.resource = good_texture;
    mismatched.format = depth32;
    CHECK(av_d3d_CreateShaderResourceView(wire, view_of_good, mismatched));

    static std::uint8_t texels[size * size * 4u];
    const Box           whole = {};
    CHECK(av_d3d_UpdateSubresource(wire, refused_texture, 0u, 0u, whole, size * 4u, size * size * 4u, 0u, texels,
                                   sizeof texels));
    CHECK(av_d3d_CopyResource(wire, good_texture, refused_texture));
    CHECK(av_d3d_CopyResource(wire, refused_texture, good_texture));
    const std::uint32_t views[2] = {refused_view, view_of_good};
    CHECK(av_d3d_SetShaderResources(wire, stage_pixel, 0u, 2u, views));
    CHECK(av_d3d_ClearRenderTargetView(wire, refused_target, Float4{{1.0f, 0.0f, 0.0f, 1.0f}}));
    CHECK(av_d3d_Draw(wire, 3u, 0u));

    std::uint32_t row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 1u;
    hresult = 0u;
    CHECK(av_d3d_ReadSubresource(wire, refused_texture, 0u, &hresult, &row_pitch, &depth_pitch, texels, sizeof texels,
                                 &read));
    CHECK(hresult != 0u);
    CHECK_EQ(read, std::uint64_t{0});

    CHECK(av_d3d_DestroyObject(wire, view_of_good));
    CHECK(av_d3d_DestroyObject(wire, refused_target));
    CHECK(av_d3d_DestroyObject(wire, refused_view));
    CHECK(av_d3d_DestroyObject(wire, refused_texture));

    hresult = 1u;
    CHECK(av_d3d_Finish11(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);

    static std::uint8_t pixels[size * size * 4u];
    CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(read, static_cast<std::uint64_t>(sizeof(pixels)));

    backend.shut_down();
}

namespace {

SamplerDesc linear_sampler()
{
    SamplerDesc desc = {};
    desc.filter = 0x15u;
    desc.address_u = 1u;
    desc.address_v = 1u;
    desc.address_w = 1u;
    desc.max_anisotropy = 1u;
    desc.comparison = 1u;
    desc.max_lod = 3.402823466e+38f;
    return desc;
}

void draw_with_sampler(av::D3dLoopback &wire, std::uint32_t sampler)
{
    CHECK(av_d3d_SetSamplers(wire, 4u, 0u, 1u, &sampler));
    CHECK(av_d3d_Draw(wire, 3u, 0u));
}

void open_sampling_session(av::D3dLoopback &wire, const SamplerDesc &desc)
{
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    make_triangle(wire);
    bind_triangle(wire);
    CHECK(av_d3d_CreateSampler(wire, 30u, desc));
    CHECK(av_d3d_CreateSampler(wire, 31u, desc));
    draw_with_sampler(wire, 30u);
}

}

TEST(d3d_backend_device, a_sampler_two_sessions_make_alike_lives_until_the_last_of_them_lets_it_go)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend       first(first_backend, rig.log);
    HeldBackend       second(second_backend, rig.log);
    av::SessionShares first_shares, second_shares;
    CHECK(first.backend().initialize(first_shares, rig.imports, device));
    CHECK(second.backend().initialize(second_shares, rig.imports, device));
    av::D3dLoopback first_wire(first.backend(), rig.imports);
    av::D3dLoopback second_wire(second.backend(), rig.imports);
    const SamplerDesc desc = linear_sampler();
    open_sampling_session(first_wire, desc);
    open_sampling_session(second_wire, desc);

    CHECK(av_d3d_DestroyObject(first_wire, 30u));
    CHECK(av_d3d_Draw(first_wire, 3u, 0u));
    draw_with_sampler(second_wire, 30u);
    draw_with_sampler(first_wire, 31u);
    std::uint32_t hresult = 1u, level = 0u, removed = 1u;
    CHECK(av_d3d_CreateDevice11(first_wire, 2u, 0u, 0u, &hresult, &level));
    bind_triangle(first_wire);
    draw_with_sampler(first_wire, 31u);
    CHECK(av_d3d_DestroyDevice11(first_wire, 2u));
    CHECK(av_d3d_SelectDevice11(first_wire, 1u));
    draw_with_sampler(second_wire, 31u);
    CHECK(av_d3d_DestroyObject(second_wire, 31u));
    first.backend().shut_down();
    draw_with_sampler(second_wire, 30u);
    CHECK(av_d3d_Finish11(second_wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(second_wire.refused(), 0u);
    second.backend().shut_down();
}

TEST(d3d_backend_device, a_sampler_bound_in_a_session_shut_down_first_outlives_it_in_the_session_still_drawing)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend       first(first_backend, rig.log);
    HeldBackend       second(second_backend, rig.log);
    av::SessionShares first_shares, second_shares;
    CHECK(first.backend().initialize(first_shares, rig.imports, device));
    CHECK(second.backend().initialize(second_shares, rig.imports, device));
    av::D3dLoopback first_wire(first.backend(), rig.imports);
    av::D3dLoopback second_wire(second.backend(), rig.imports);
    const SamplerDesc desc = linear_sampler();
    open_sampling_session(first_wire, desc);
    open_sampling_session(second_wire, desc);
    draw_with_sampler(first_wire, 31u);
    first.backend().shut_down();
    std::uint32_t removed = 1u;
    draw_with_sampler(second_wire, 30u);
    CHECK(av_d3d_DestroyObject(second_wire, 30u));
    draw_with_sampler(second_wire, 31u);
    CHECK(av_d3d_Finish11(second_wire, &removed));
    CHECK_EQ(removed, 0u);
    second.backend().shut_down();
}

namespace {

constexpr std::uint32_t shader_stages = 6u;
constexpr std::uint32_t sampler_slots = 16u;

void bind_everywhere(av::D3dLoopback &wire, std::uint32_t sampler)
{
    std::uint32_t ids[sampler_slots] = {};
    for (std::uint32_t slot = 0u; slot < sampler_slots; slot++) ids[slot] = sampler;
    for (std::uint32_t stage = 0u; stage < shader_stages; stage++)
        CHECK(av_d3d_SetSamplers(wire, stage, 0u, sampler_slots, ids));
}

}

TEST(d3d_backend_device, a_sampler_bound_in_every_slot_of_hundreds_of_devices_lives_while_any_of_them_holds_it)
{
    constexpr std::uint32_t devices = 720u;
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend       held(first_backend, rig.log);
    av::SessionShares shares;
    CHECK(held.backend().initialize(shares, rig.imports, device));
    av::D3dLoopback wire(held.backend(), rig.imports);
    open_sampling_session(wire, linear_sampler());
    std::uint32_t hresult = 1u, level = 0u, removed = 1u;
    for (std::uint32_t made = 2u; made < devices + 2u; made++) {
        CHECK(av_d3d_CreateDevice11(wire, made, 0u, 0u, &hresult, &level));
        CHECK_EQ(hresult, 0u);
        bind_everywhere(wire, 30u);
    }
    for (std::uint32_t made = 2u; made < devices + 2u; made++) {
        CHECK(av_d3d_SelectDevice11(wire, made));
        bind_everywhere(wire, 0u);
    }
    CHECK(av_d3d_SelectDevice11(wire, 1u));
    draw_with_sampler(wire, 30u);
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    held.backend().shut_down();
}

// A resolve averages what the samples hold and applies no transfer function to a format that has none.
TEST(d3d_backend_device, a_multisampled_target_resolves_to_the_colours_cleared_and_drawn_into_it)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    HeldBackend       held(first_backend, rig.log);
    av::SessionShares shares;
    CHECK(held.backend().initialize(shares, rig.imports, device));
    av::D3dLoopback wire(held.backend(), rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    constexpr std::uint32_t format_r8g8b8a8 = 28u;
    const Float4 quarter = {{0.25f, 0.5f, 0.25f, 1.0f}};
    make_triangle(wire);
    bind_triangle(wire);
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    for (std::uint32_t pass = 0u; pass < 6u; pass++) {
        const std::uint32_t samples = 2u << (pass % 3u);
        const bool drawn = pass >= 3u;
        const std::uint32_t multisampled = 40u + pass * 4u, resolved = multisampled + 2u;
        CHECK(av_d3d_CreateResource(wire, multisampled, texture_desc(format_r8g8b8a8, bind_render_target, samples), 0u, 0u, 0u));
        CHECK(av_d3d_CreateRenderTargetView(wire, multisampled + 1u, view_desc(multisampled, format_r8g8b8a8, 6u)));
        CHECK(av_d3d_CreateResource(wire, resolved, texture_desc(format_r8g8b8a8, bind_render_target), 0u, 0u, 0u));
        CHECK(av_d3d_ClearRenderTargetView(wire, multisampled + 1u, quarter));
        if (drawn) {
            const std::uint32_t targets[1] = {multisampled + 1u};
            CHECK(av_d3d_SetRenderTargets(wire, 1u, targets, 0u, 1u, 0u, nullptr));
            CHECK(av_d3d_Draw(wire, 3u, 0u));
        }
        CHECK(av_d3d_ResolveSubresource(wire, resolved, 0u, multisampled, 0u, format_r8g8b8a8));
        std::uint8_t  pixels[256] = {};
        std::uint32_t row_pitch = 0u, depth_pitch = 0u;
        std::uint64_t read = 0u;
        hresult = 1u;
        CHECK(av_d3d_ReadSubresourceRange(wire, resolved, 0u, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
        CHECK_EQ(hresult, 0u);
        const std::uint8_t *const near = pixels + 4u, *const far = pixels + 240u;
        CHECK(far[0] >= 63u && far[0] <= 65u && far[1] >= 127u && far[1] <= 129u && far[2] >= 63u && far[2] <= 65u);
        if (drawn) CHECK(near[0] >= 127u && near[0] <= 129u && near[1] == 0u && near[2] == 0u && near[3] == 255u);
        else CHECK(near[0] >= 63u && near[0] <= 65u && near[1] >= 127u && near[1] <= 129u);
    }
    CHECK_EQ(wire.refused(), 0u);
    held.backend().shut_down();
}
namespace {

constexpr std::uint64_t dedicated_bytes = std::uint64_t{96} << 20u;
constexpr std::uint32_t pooled_bytes = 1u << 20u;
constexpr D3D11_BUFFER_DESC dedicated_staging = {static_cast<UINT>(dedicated_bytes), D3D11_USAGE_STAGING, 0u,
                                                 D3D11_CPU_ACCESS_READ, 0u, 0u};
constexpr D3D11_BUFFER_DESC pooled_staging = {pooled_bytes, D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u, 0u};

struct WatchedDevice {
    WatchedDevice(av::LoaderHostApis &apis, std::uint32_t index) : runtime(), adapter(nullptr)
    {
        CHECK(runtime.open());
        std::uint8_t uuid[16] = {};
        apis.gpu_uuid(index, uuid);
        adapter = runtime.adapter_for(uuid);
        CHECK(adapter != nullptr);
    }
    ~WatchedDevice()
    {
        if (adapter != nullptr) adapter->Release();
    }
    ID3D11Device *make(ID3D11DeviceContext *&context) const
    {
        ID3D11Device *device = nullptr;
        std::uint32_t level = 0u;
        CHECK(adapter != nullptr && SUCCEEDED(runtime.create_device11(adapter, device, context, level)));
        return device;
    }
    av::D3dRuntime runtime;
    IDXGIAdapter1 *adapter;
};

}

TEST(d3d_backend_device, memory_is_given_back_to_the_budget_take_as_answered_whatever_the_gate_would_answer_later)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    if (chosen_device(apis, index) == nullptr) return;
    av::VramLedger *const    vram = apis.vram_ledger(index);
    av::HostRamLedger *const host = apis.host_ram_ledger();
    const av::VramGate      &gate = apis.vram_gate();
    const WatchedDevice      maker(apis, index);
    const av::LeaseRecord::Kind orders[2][2] = {{av::LeaseRecord::Kind::host, av::LeaseRecord::Kind::device},
                                                {av::LeaseRecord::Kind::device, av::LeaseRecord::Kind::host}};
    for (const av::LeaseRecord::Kind *order : orders) {
        const std::uint64_t leaked_at_start = gate.leaked();
        const std::uint64_t leaked_host_at_start = gate.leaked_host();
        const std::uint64_t vram_at_start = vram->used();
        const std::uint64_t host_at_start = host->used();
        av::WatchedGate watched(maker.runtime, gate);
        watched.answer(order[0]);
        ID3D11DeviceContext *context = nullptr;
        ID3D11Device *const  device = maker.make(context);
        if (device == nullptr) continue;
        ID3D11Buffer *large = nullptr;
        ID3D11Buffer *small[8] = {};
        const std::vector<av::WatchedGate::Take> made_with_device = watched.takes();
        CHECK(SUCCEEDED(device->CreateBuffer(&dedicated_staging, nullptr, &large)));
        for (ID3D11Buffer *&buffer : small) CHECK(SUCCEEDED(device->CreateBuffer(&pooled_staging, nullptr, &buffer)));
        const std::vector<av::WatchedGate::Take> takes = watched.takes();
        std::uint32_t large_takes = 0u, chunk_takes = 0u;
        for (std::size_t at = made_with_device.size(); at < takes.size(); at++) {
            const av::WatchedGate::Take &take = takes[at];
            CHECK(av::WatchedGate::system_pool(take.pool));
            CHECK(take.taken);
            CHECK_EQ(take.budget, static_cast<std::uint32_t>(order[0]));
            if (take.bytes >= dedicated_bytes) large_takes++;
            else chunk_takes++;
        }
        CHECK_EQ(large_takes, 1u);
        CHECK(chunk_takes >= 1u);
        watched.answer(order[1]);
        for (ID3D11Buffer *buffer : small)
            if (buffer != nullptr) buffer->Release();
        if (large != nullptr) large->Release();
        if (context != nullptr) context->Release();
        device->Release();
        CHECK(watched.taken(order[0]) >= dedicated_bytes);
        CHECK_EQ(watched.given(av::LeaseRecord::Kind::device), watched.taken(av::LeaseRecord::Kind::device));
        CHECK_EQ(watched.given(av::LeaseRecord::Kind::host), watched.taken(av::LeaseRecord::Kind::host));
        for (const av::WatchedGate::Give &give : watched.gives()) CHECK(give.budget < av::LeaseRecord::kinds);
        CHECK_EQ(gate.leaked(), leaked_at_start);
        CHECK_EQ(gate.leaked_host(), leaked_host_at_start);
        CHECK_EQ(vram->used(), vram_at_start);
        CHECK_EQ(host->used(), host_at_start);
    }
}

TEST(d3d_backend_device, a_device_under_a_gate_table_too_short_for_dxvk_opens_no_account_charges_nothing_and_dxvk_logs_one_error_with_both_sizes)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    if (chosen_device(apis, index) == nullptr) return;
    av::DxvkLog log("d3d11");
    if (!log.kept()) {
        std::fprintf(stderr, "DXVK_LOG_PATH is none, so DXVK keeps no log: nothing judged\n");
        return;
    }
    av::VramLedger *const    vram = apis.vram_ledger(index);
    av::HostRamLedger *const host = apis.host_ram_ledger();
    const av::VramGate      &gate = apis.vram_gate();
    const WatchedDevice      maker(apis, index);
    av::WatchedGate          watched(maker.runtime, gate);
    char                     too_short[256] = {};
    std::snprintf(too_short, sizeof too_short,
                  "err:   The embedder's memory gate table is %zu bytes, this DXVK needs %zu: no memory is charged to the "
                  "guest's video memory cap or the VM's host memory budget",
                  offsetof(AvVramGate, take_as), offsetof(AvVramGate, page_out));
    log.mark();
    const std::uint32_t  live_at_start = gate.live();
    ID3D11DeviceContext *context = nullptr;
    ID3D11Device        *device = maker.make(context);
    CHECK_EQ(gate.live(), live_at_start + 1u);
    if (context != nullptr) context->Release();
    if (device != nullptr) device->Release();
    CHECK_EQ(log.lines_with(too_short), 0u);
    watched.drop_take_as_and_give_to();
    const std::size_t   takes_at_start = watched.takes().size();
    const std::uint64_t charged_at_start = vram->used() + host->used();
    context = nullptr;
    device = maker.make(context);
    if (device != nullptr) {
        CHECK_EQ(gate.live(), live_at_start);
        ID3D11Buffer *buffer = nullptr;
        CHECK(SUCCEEDED(device->CreateBuffer(&dedicated_staging, nullptr, &buffer)));
        CHECK_EQ(vram->used() + host->used(), charged_at_start);
        CHECK_EQ(watched.takes().size(), takes_at_start);
        if (buffer != nullptr) buffer->Release();
        if (context != nullptr) context->Release();
        device->Release();
    }
    CHECK_EQ(log.lines_with(too_short), 1u);
    CHECK_EQ(gate.live(), live_at_start);
}

TEST(d3d_backend_device, a_take_the_gate_refuses_for_naming_no_budget_fails_the_create_charges_nothing_and_dxvk_warns_that_the_gate_names_no_budget)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t index = 0u;
    if (chosen_device(apis, index) == nullptr) return;
    av::DxvkLog log("d3d11");
    if (!log.kept()) {
        std::fprintf(stderr, "DXVK_LOG_PATH is none, so DXVK keeps no log: nothing judged\n");
        return;
    }
    av::VramLedger *const    vram = apis.vram_ledger(index);
    av::HostRamLedger *const host = apis.host_ram_ledger();
    const av::VramGate      &gate = apis.vram_gate();
    const WatchedDevice      maker(apis, index);
    av::WatchedGate          watched(maker.runtime, gate);
    ID3D11DeviceContext     *context = nullptr;
    ID3D11Device *const      device = maker.make(context);
    if (device == nullptr) return;
    log.mark();
    const std::size_t   takes_at_start = watched.takes().size();
    const std::uint64_t charged_at_start = vram->used() + host->used();
    watched.name_no_budget();
    ID3D11Buffer *buffer = nullptr;
    CHECK(FAILED(device->CreateBuffer(&dedicated_staging, nullptr, &buffer)));
    CHECK(buffer == nullptr);
    CHECK_EQ(vram->used() + host->used(), charged_at_start);
    const std::vector<av::WatchedGate::Take> takes = watched.takes();
    std::uint32_t                            allocations = 0u;
    for (std::size_t at = takes_at_start; at < takes.size(); at++) {
        const av::WatchedGate::Take &take = takes[at];
        if (!av::WatchedGate::system_pool(take.pool)) continue;
        CHECK(!take.taken);
        CHECK_EQ(take.budget, av::LeaseRecord::kinds);
        char warning[256] = {};
        std::snprintf(warning, sizeof warning,
                      "warn:  Allocation of %llu KiB from memory type %u refused: the embedder's memory gate names no "
                      "budget for it",
                      static_cast<unsigned long long>(take.bytes >> 10u), take.type);
        CHECK(log.lines_with(warning) >= 1u);
        bool asked_before = false;
        for (std::size_t before = takes_at_start; before < at; before++)
            asked_before = asked_before || (takes[before].type == take.type && takes[before].bytes == take.bytes);
        if (!asked_before) allocations++;
    }
    CHECK(allocations >= 1u);
    CHECK_EQ(log.lines_with("the embedder's memory gate names no budget for it"), allocations);
    CHECK_EQ(log.lines_with("refused: over the"), 0u);
    if (context != nullptr) context->Release();
    device->Release();
    CHECK_EQ(watched.given(av::LeaseRecord::Kind::device), watched.taken(av::LeaseRecord::Kind::device));
    CHECK_EQ(watched.given(av::LeaseRecord::Kind::host), watched.taken(av::LeaseRecord::Kind::host));
}

namespace {

struct MemoryCounts {
    MemoryCounts(const av::VramLedger &vram, const av::HostRamLedger &host, av::SessionLease &lease)
        : video(vram.used()),
          host_own(host.used() - (vram.shares_host_ram() ? vram.used() : 0u)),
          video_room(lease.idle(av::LeaseRecord::Kind::device)),
          host_room(lease.idle(av::LeaseRecord::Kind::host))
    {
    }
    bool operator==(const MemoryCounts &other) const = default;
    std::uint64_t video;
    std::uint64_t host_own;
    std::uint64_t video_room;
    std::uint64_t host_room;
};

MemoryCounts relieved_counts(av::D3dLoopback &wire, av::VramLedger &vram, av::HostRamLedger &host,
                             av::SessionLease &lease, const MemoryCounts *wanted)
{
    constexpr int patience = 200;
    av::VramAccount taker(vram);
    CHECK(!taker.take(UINT64_MAX / 2u));
    std::uint32_t removed = 1u;
    MemoryCounts  counts(vram, host, lease);
    for (int attempt = 0; attempt < patience; attempt++) {
        CHECK(av_d3d_Finish11(wire, &removed));
        const MemoryCounts now(vram, host, lease);
        if (wanted == nullptr ? now == counts && attempt > 0 : now == *wanted) return now;
        counts = now;
    }
    return counts;
}

void count_each_byte_once(const char *config)
{
    const DxvkConfigScope configured(config);
    av::ExecutorLogRig    rig;
    av::LoaderHostApis apis(rig.log);
    std::uint32_t      index = 0u;
    av::D3d11HostDevice *const device = chosen_device(apis, index);
    if (device == nullptr) return;
    av::VramLedger *const    vram = apis.vram_ledger(index);
    av::HostRamLedger *const host = apis.host_ram_ledger();
    HeldBackend       held(first_backend, rig.log);
    av::D3dBackend   &backend = held.backend();
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t   hresult = 1u, level = 0u, removed = 1u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK(av_d3d_Finish11(wire, &removed));

    constexpr std::uint32_t buffer_bytes = 128u << 20u;
    constexpr std::uint64_t slack = std::uint64_t{16} << 20u;
    constexpr std::uint32_t usage_dynamic = 2u;
    const std::uint64_t     initial[av::LeaseRecord::kinds] = {std::uint64_t{512} << 20u, 0u};
    av::LeaseRig            lease(vram, host, std::uint64_t{1} << 30u, initial);
    backend.lease_from(&lease.host());
    CHECK_EQ(lease.host().idle(av::LeaseRecord::Kind::device), initial[0]);
    struct Made {
        const char   *name;
        ResourceDesc  desc;
        bool          mapped;
    };
    Made made[3] = {{"constant buffer", {}, true}, {"dynamic vertex buffer", {}, true}, {"render target", {}, false}};
    made[0].desc.dimension = 1u;
    made[0].desc.width = buffer_bytes;
    made[0].desc.bind_flags = bind_constant;
    made[1].desc = made[0].desc;
    made[1].desc.usage = usage_dynamic;
    made[1].desc.bind_flags = bind_vertex;
    made[2].desc.dimension = 3u;
    made[2].desc.width = 4096u;
    made[2].desc.height = 8192u;
    made[2].desc.depth_or_array = 1u;
    made[2].desc.mip_levels = 1u;
    made[2].desc.format = format_b8g8r8a8;
    made[2].desc.sample_count = 1u;
    made[2].desc.bind_flags = bind_render_target;
    std::uint32_t id = 100u;
    for (const Made &one : made) {
        const std::uint64_t leased = av::ResourceFootprint(one.desc).leased(0u);
        CHECK_EQ(leased, std::uint64_t{buffer_bytes});
        const MemoryCounts  before = relieved_counts(wire, *vram, *host, lease.host(), nullptr);
        CHECK(av_d3d_CreateResource(wire, id, one.desc, 0u, 0u, 0u));
        CHECK(av_d3d_CreateResource(wire, id + 1u, one.desc, 0u, 0u, 0u));
        CHECK(av_d3d_Finish11(wire, &removed));
        CHECK_EQ(removed, 0u);
        const MemoryCounts  during(*vram, *host, lease.host());
        const bool          in_host_memory = during.host_own >= before.host_own + 2u * leased;
        std::fprintf(stderr,
                     "%s (DXVK_CONFIG \"%s\"): in %s memory; video %llu -> %llu, host %llu -> %llu, "
                     "video room %llu -> %llu\n",
                     one.name, config,
                     in_host_memory ? "host" : "video", static_cast<unsigned long long>(before.video),
                     static_cast<unsigned long long>(during.video), static_cast<unsigned long long>(before.host_own),
                     static_cast<unsigned long long>(during.host_own), static_cast<unsigned long long>(before.video_room),
                     static_cast<unsigned long long>(during.video_room));
        if (!one.mapped) CHECK(during.host_own <= before.host_own + slack);
        else if (std::getenv("AV_EXPECT_SINGLE_HEAP_GPU") != nullptr) CHECK(in_host_memory);
        CHECK_EQ(during.video_room + 2u * leased, before.video_room);
        CHECK_EQ(during.host_room, before.host_room);
        const std::uint64_t counted_before = before.video + before.host_own;
        const std::uint64_t counted_during = during.video + during.host_own;
        CHECK(counted_during <= counted_before + slack);
        CHECK(counted_during + slack >= counted_before);
        CHECK(av_d3d_DestroyObject(wire, id));
        CHECK(av_d3d_DestroyObject(wire, id + 1u));
        const MemoryCounts after = relieved_counts(wire, *vram, *host, lease.host(), &before);
        CHECK_EQ(after.video_room, before.video_room);
        CHECK_EQ(after.host_room, before.host_room);
        CHECK_EQ(after.video, before.video);
        CHECK_EQ(after.host_own, before.host_own);
        id += 2u;
    }
    backend.lease_from(nullptr);
    held.backend().shut_down();
}

}

TEST(d3d_backend_device, buffers_and_a_render_target_count_each_byte_once_across_the_reservations_and_both_ledgers_with_or_without_cached_dynamic_resources_and_give_every_count_back)
{
    count_each_byte_once("");
    count_each_byte_once("d3d11.cachedDynamicResources = cv");
}
