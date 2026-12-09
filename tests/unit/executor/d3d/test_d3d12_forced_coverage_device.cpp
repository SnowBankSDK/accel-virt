#include "fixtures/d3d12/coverage_counting.hpp"
#include "fixtures/d3d12/forced_clip.hpp"
#include "fixtures/d3d12/forced_values.hpp"
#include "executor/d3d/d3d_backend.hpp"
#include "executor/host_memory_source.hpp"
#include "executor/owned_fd.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/d3d12_host_device.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "executor/source_memory.hpp"
#include "harness/executor/d3d12_answers.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/d3d12/d3d12_dispatch_client.h"
#include "proto/resources/host_memory_request.hpp"

#include <dirent.h>
#include <unistd.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

using namespace av::d3d12proto;

constexpr std::uint32_t size = 64u;
constexpr std::uint32_t row_pitch = size * 4u;
constexpr std::uint32_t value_row_pitch = size * 16u;
constexpr std::uint32_t format_r32g32b32a32_float = 2u, format_r32g32_float = 16u, format_r32_uint = 42u;
constexpr std::uint32_t heap_default = 1u, heap_upload = 2u, heap_readback = 3u;
constexpr std::uint32_t state_unordered = 0x8u, state_copy_dest = 0x400u, state_copy_source = 0x800u,
                        state_generic_read = 0xac3u;
constexpr std::uint32_t flag_unordered = 0x4u;
constexpr std::uint32_t descriptors_view = 0u;
constexpr std::uint32_t heap_shader_visible = 0x1u;
constexpr std::uint32_t dimension_buffer = 1u, dimension_texture2d = 3u;
constexpr std::uint32_t layout_row_major = 1u;
constexpr std::uint32_t uav_texture2d = 4u;
constexpr std::uint32_t parameter_table = 0u, range_uav = 1u, visibility_all = 0u;
constexpr std::uint32_t topology_triangle_list = 4u, topology_type_triangle = 3u;
constexpr std::uint32_t triangles = 24u;
constexpr std::uint32_t max_triangles = 128u;
constexpr std::int64_t  subpixels = 256;
constexpr float         unwritten = -1000.0f;
constexpr double        value_tolerance = 0.05;
constexpr std::uint32_t forced_counts[] = {2u, 4u, 8u, 16u};

constexpr std::size_t   region_bytes = 8u << 20u;
constexpr std::uint64_t heap_bytes = 128u * 1024u;
constexpr std::uint64_t scene_offset = 4096u;
constexpr std::uint64_t values_offset = 64u * 1024u;
constexpr std::uint64_t readback_address = 0x100000000ull;
constexpr std::uint64_t upload_address = 0x200000000ull;

enum Id : std::uint32_t {
    queue = 1, allocator, list, readback_heap, readback, upload_heap, vertices, coverage, values, view_heap, cpu_heap,
    root, first_pipeline
};

enum Kind : std::uint32_t { counting_kind = 0u, values_kind = 32u, clip_kind = 64u };

std::uint32_t pipeline_id(Kind kind, std::uint32_t samples)
{
    return std::uint32_t{first_pipeline} + std::uint32_t{kind} + samples;
}

struct Sample {
    int x, y;
};

constexpr Sample pattern2[2] = {{4, 4}, {-4, -4}};
constexpr Sample pattern4[4] = {{-2, -6}, {6, -2}, {-6, 2}, {2, 6}};
constexpr Sample pattern8[8] = {{1, -3}, {-1, 3}, {5, 1}, {-3, -5}, {-5, 5}, {-7, -1}, {3, 7}, {7, -7}};
constexpr Sample pattern16[16] = {{1, 1},   {-1, -3}, {-3, 2}, {4, -1}, {-5, -2}, {2, 5},  {5, 3}, {3, -5},
                                  {-2, 6},  {0, -7},  {-4, -6}, {-6, 4}, {-8, 0}, {7, -4}, {6, 7}, {-7, -8}};

const Sample *pattern(std::uint32_t samples)
{
    return samples == 2u ? pattern2 : samples == 4u ? pattern4 : samples == 8u ? pattern8 : pattern16;
}

struct Rig {
    std::uint64_t readback_memory = 0u;
    std::uint64_t upload_memory = 0u;
    float         positions[triangles * 6u] = {};
};

struct Readback {
    std::vector<std::uint32_t> counts;
    std::vector<float>         values;
};

// A device that rasterizes no forced sample count without attachments, so
// that every count goes through the coverage the pixel shader computes.
class WithheldSampleCounts {
public:
    WithheldSampleCounts()
    {
        const char *const before = std::getenv("AV_TEST_HOST_WITHOUT");
        had_ = before != nullptr;
        if (had_) std::snprintf(before_, sizeof(before_), "%s", before);
        char features[sizeof(before_) + 48u] = {};
        std::snprintf(features, sizeof(features), "%s%sframebufferNoAttachmentsSampleCounts", had_ ? before_ : "",
                      had_ ? "," : "");
        setenv("AV_TEST_HOST_WITHOUT", features, 1);
    }

    ~WithheldSampleCounts()
    {
        if (had_) setenv("AV_TEST_HOST_WITHOUT", before_, 1);
        else unsetenv("AV_TEST_HOST_WITHOUT");
    }

    WithheldSampleCounts(const WithheldSampleCounts &) = delete;
    WithheldSampleCounts &operator=(const WithheldSampleCounts &) = delete;

private:
    bool had_ = false;
    char before_[200] = {};
};

// A shader cache directory of its own for the devices of one scope, so that
// what a device finds there is what an earlier device of the scope stored.
class PrivateShaderCache {
public:
    PrivateShaderCache()
    {
        const char *const before = std::getenv("VKD3D_SHADER_CACHE_PATH");
        had_ = before != nullptr;
        if (had_) std::snprintf(before_, sizeof(before_), "%s", before);
        const char *const temporary = std::getenv("TMPDIR");
        std::snprintf(directory_, sizeof(directory_), "%s/av-forced-coverage-XXXXXX",
                      temporary != nullptr ? temporary : "/tmp");
        made_ = mkdtemp(directory_) != nullptr;
        CHECK(made_);
        if (made_) setenv("VKD3D_SHADER_CACHE_PATH", directory_, 1);
    }

    ~PrivateShaderCache()
    {
        if (had_) setenv("VKD3D_SHADER_CACHE_PATH", before_, 1);
        else unsetenv("VKD3D_SHADER_CACHE_PATH");
        if (!made_) return;
        DIR *const listing = opendir(directory_);
        for (const dirent *entry = listing != nullptr ? readdir(listing) : nullptr; entry != nullptr;
             entry = readdir(listing)) {
            if (entry->d_type != DT_REG) continue;
            char path[sizeof(directory_) + 256u] = {};
            std::snprintf(path, sizeof(path), "%s/%s", directory_, entry->d_name);
            unlink(path);
        }
        if (listing != nullptr) closedir(listing);
        rmdir(directory_);
    }

    PrivateShaderCache(const PrivateShaderCache &) = delete;
    PrivateShaderCache &operator=(const PrivateShaderCache &) = delete;

    std::uint32_t files() const
    {
        std::uint32_t count = 0u;
        DIR *const    listing = made_ ? opendir(directory_) : nullptr;
        for (const dirent *entry = listing != nullptr ? readdir(listing) : nullptr; entry != nullptr;
             entry = readdir(listing))
            count += entry->d_type == DT_REG ? 1u : 0u;
        if (listing != nullptr) closedir(listing);
        return count;
    }

private:
    bool had_ = false;
    bool made_ = false;
    char before_[200] = {};
    char directory_[200] = {};
};

bool host_devices(av::LoaderHostApis &apis, av::D3d11HostDevice *&device11, av::D3d12HostDevice *&device12,
                  av::HostMemorySource *&source)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    apis.open();
    const char *const wanted = std::getenv("AV_TEST_HOST_GPU");
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++) {
        if (wanted != nullptr) {
            std::uint8_t candidate[16] = {};
            apis.gpu_uuid(index, candidate);
            char text[33] = {};
            for (std::uint32_t at = 0u; at < 16u; at++) std::snprintf(text + 2u * at, 3u, "%02x", candidate[at]);
            if (std::strcmp(text, wanted) != 0) continue;
        }
        device11 = apis.d3d11_device(index);
        device12 = apis.d3d12_device(index);
        source = apis.memory_source(index);
        if (source != nullptr) source->honour_guest_pat();
        if (device11 != nullptr && device12 != nullptr && source != nullptr) return true;
    }
    std::fprintf(stderr, "no GPU here runs vkd3d-proton: nothing judged\n");
    return false;
}

bool imports(av::D3d12HostDevice &device, av::D3dLoopback &wire)
{
    const av::HostMemoryRequest   memory_kind(av::HostMemoryRequest::Kind::readback, 0u);
    const std::uint64_t           memory = wire.open_memory(memory_kind, heap_bytes);
    const av::SourceMemory *const held = wire.source_memory(memory);
    av::OwnedFd                   shared;
    const bool                    exported = held != nullptr && held->share(shared);
    ID3D12Heap *const imported =
        exported ? device.import_dmabuf_heap(held->pointer(), shared.fd(), held->size()) : nullptr;
    wire.close_memory(memory);
    if (imported == nullptr) {
        std::fprintf(stderr, "this vkd3d-proton opens no heap over a dma-buf (tools/vkd3d-proton-patches): nothing judged\n");
        return false;
    }
    imported->Release();
    return true;
}

HeapProperties heap_of(std::uint32_t type) { return HeapProperties{type, 0u, 0u, 0u}; }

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

void make_target(av::D3dLoopback &wire, std::uint32_t id, std::uint32_t format, std::uint32_t slot)
{
    ResourceDesc texture = {};
    texture.width = size;
    texture.height = size;
    texture.dimension = dimension_texture2d;
    texture.depth_or_array = 1u;
    texture.mip_levels = 1u;
    texture.format = format;
    texture.sample_count = 1u;
    texture.flags = flag_unordered;
    CHECK(av_d3d12_CreateCommittedResource12(wire, id, heap_of(heap_default), 0u, texture, state_unordered,
                                              ClearValue{}, 0u));
    ViewDesc view = {};
    view.resource = id;
    view.format = format;
    view.dimension = uav_texture2d;
    CHECK(av_d3d12_CreateUnorderedAccessView12(wire, DescriptorRef{view_heap, slot}, 1u, view));
    CHECK(av_d3d12_CreateUnorderedAccessView12(wire, DescriptorRef{cpu_heap, slot}, 1u, view));
}

void make_scene(av::D3dLoopback &wire, Rig &rig)
{
    std::uint32_t hresult = 1u;
    CHECK(av_d3d12_OpenDevice12(wire, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d12_CreateCommandQueue12(wire, queue, 0u, 0u, 0u));
    CHECK(av_d3d12_CreateCommandAllocator12(wire, allocator, 0u));
    CHECK(av_d3d12_CreateCommandList12(wire, list, allocator, 0u, 0u));
    rig.readback_memory = wire.open_memory(av::HostMemoryRequest(av::HostMemoryRequest::Kind::readback, 0u), heap_bytes);
    CHECK(rig.readback_memory != 0u);
    CHECK(av_d3d12_CreateHeap12(wire, readback_heap, heap_of(heap_readback), 0u, heap_bytes, 0u, rig.readback_memory, 0u));
    CHECK(av_d3d12_CreatePlacedResource12(wire, readback, readback_heap, 0u, buffer_of(heap_bytes), state_copy_dest,
                                           ClearValue{}, readback_address));
    rig.upload_memory = wire.open_memory(av::HostMemoryRequest(av::HostMemoryRequest::Kind::upload, 0u), heap_bytes);
    CHECK(rig.upload_memory != 0u);
    CHECK(av_d3d12_CreateHeap12(wire, upload_heap, heap_of(heap_upload), 0u, heap_bytes, 0u, rig.upload_memory, 0u));
    std::uint32_t seed = 12345u;
    const auto    next = [&seed]() {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>(seed >> 8u) / static_cast<float>(1u << 24u) * 2.2f - 1.1f;
    };
    for (float &value : rig.positions) value = next();
    std::memcpy(wire.memory(rig.upload_memory, 0u), rig.positions, sizeof rig.positions);
    CHECK(av_d3d12_CreatePlacedResource12(wire, vertices, upload_heap, 0u, buffer_of(heap_bytes), state_generic_read,
                                           ClearValue{}, upload_address));

    CHECK(av_d3d12_CreateDescriptorHeap12(wire, view_heap, descriptors_view, 2u, heap_shader_visible));
    CHECK(av_d3d12_CreateDescriptorHeap12(wire, cpu_heap, descriptors_view, 2u, 0u));
    make_target(wire, coverage, format_r32_uint, 0u);
    make_target(wire, values, format_r32g32b32a32_float, 1u);
    const DescriptorRange range = {range_uav, 2u, 0u, 0u, 0u, 0u};
    const RootParameter   table = {parameter_table, visibility_all, 0u, 0u, 0u, 0u, 1u, 0u};
    CHECK(av_d3d12_CreateRootSignature12(wire, root, 1u, 1u, &table, 1u, &range, 0u, nullptr));
}

bool make_pipeline(av::D3dLoopback &wire, std::uint32_t id, std::uint32_t samples, Kind kind)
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
    state.rasterizer.forced_sample_count = samples;
    state.depth_stencil.depth_func = 8u;
    state.topology_type = topology_type_triangle;
    state.sample_count = 1u;
    if (kind == counting_kind) {
        const InputElement position = {0u, 0u, format_r32g32_float, 0u, 0u, 0u};
        return av_d3d12_CreateGraphicsPipeline12(wire, id, root, state, 1u, &position, 0u, nullptr, 0u, nullptr, 0u,
                                                 nullptr, 0xFFFFFFFFu, coverage_counting::vertex,
                                                 coverage_counting::vertex_bytes, nullptr, 0u, nullptr, 0u, nullptr, 0u,
                                                 coverage_counting::pixel, coverage_counting::pixel_bytes, nullptr, 0u,
                                                 nullptr, 0u, nullptr, 0u);
    }
    const InputElement elements[2] = {{0u, 0u, format_r32g32b32a32_float, 0u, 0u, 0u},
                                      {0u, 16u, format_r32g32_float, 0u, 0u, 1u}};
    const bool clip = kind == clip_kind;
    return av_d3d12_CreateGraphicsPipeline12(
        wire, id, root, state, 2u, elements, 0u, nullptr, 0u, nullptr, 0u, nullptr, 0xFFFFFFFFu,
        clip ? forced_clip::vertex : forced_values::vertex, clip ? forced_clip::vertex_bytes : forced_values::vertex_bytes,
        nullptr, 0u, nullptr, 0u, nullptr, 0u, clip ? forced_clip::pixel : forced_values::pixel,
        clip ? forced_clip::pixel_bytes : forced_values::pixel_bytes, nullptr, 0u, nullptr, 0u, nullptr, 0u);
}

void copy_out(av::D3dLoopback &wire, std::uint32_t resource, std::uint32_t format, std::uint64_t offset,
              std::uint32_t pitch)
{
    const Barrier to_copy = {0u, 0u, resource, 0xffffffffu, state_unordered, state_copy_source, 0u, 0u};
    CHECK(av_d3d12_ResourceBarrier12(wire, list, 1u, &to_copy));
    CopyLocation into = {};
    into.offset = offset;
    into.resource = readback;
    into.type = 1u;
    into.format = format;
    into.width = size;
    into.height = size;
    into.depth = 1u;
    into.row_pitch = pitch;
    CopyLocation from = {};
    from.resource = resource;
    CHECK(av_d3d12_CopyTextureRegion12(wire, list, into, 0u, 0u, 0u, from, 0u, Box{}));
    const Barrier back = {0u, 0u, resource, 0xffffffffu, state_copy_source, state_unordered, 0u, 0u};
    CHECK(av_d3d12_ResourceBarrier12(wire, list, 1u, &back));
}

bool draw(av::D3dLoopback &wire, Rig &rig, std::uint32_t pipeline, const VertexBufferView &buffer,
          std::uint32_t vertex_count, Readback &out)
{
    const std::uint32_t heaps[1] = {view_heap};
    CHECK(av_d3d12_SetDescriptorHeaps12(wire, list, 1u, heaps));
    CHECK(av_d3d12_ClearUnorderedAccessViewUint12(wire, list, DescriptorRef{view_heap, 0u}, DescriptorRef{cpu_heap, 0u},
                                                   coverage, Uint4{{0u, 0u, 0u, 0u}}, 0u, nullptr));
    CHECK(av_d3d12_ClearUnorderedAccessViewFloat12(wire, list, DescriptorRef{view_heap, 1u}, DescriptorRef{cpu_heap, 1u},
                                                    values, Float4{{unwritten, unwritten, unwritten, unwritten}}, 0u,
                                                    nullptr));
    const Barrier settle[2] = {{2u, 0u, coverage, 0u, 0u, 0u, 0u, 0u}, {2u, 0u, values, 0u, 0u, 0u, 0u, 0u}};
    CHECK(av_d3d12_ResourceBarrier12(wire, list, 2u, settle));
    CHECK(av_d3d12_SetRootSignature12(wire, list, 0u, root));
    CHECK(av_d3d12_SetPipelineState12(wire, list, pipeline));
    CHECK(av_d3d12_SetRootDescriptorTable12(wire, list, 0u, 0u, DescriptorRef{view_heap, 0u}));
    CHECK(av_d3d12_SetTopology12(wire, list, topology_triangle_list));
    CHECK(av_d3d12_SetVertexBuffers12(wire, list, 0u, 1u, &buffer));
    const Viewport viewport = {0.0f, 0.0f, float(size), float(size), 0.0f, 1.0f};
    CHECK(av_d3d12_SetViewports12(wire, list, 1u, &viewport));
    const Rect scissor = {0, 0, int(size), int(size)};
    CHECK(av_d3d12_SetScissorRects12(wire, list, 1u, &scissor));
    CHECK(av_d3d12_SetRenderTargets12(wire, list, 0u, nullptr, 0u, DescriptorRef{}));
    CHECK(av_d3d12_DrawInstanced12(wire, list, vertex_count, 1u, 0u, 0u));
    copy_out(wire, coverage, format_r32_uint, 0u, row_pitch);
    copy_out(wire, values, format_r32g32b32a32_float, values_offset, value_row_pitch);
    CHECK(av_d3d12_CloseCommandList12(wire, list));
    const std::uint32_t lists[1] = {list};
    CHECK(av_d3d12_ExecuteCommandLists12(wire, queue, 1u, lists));
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK(av_d3d12_ResetCommandAllocator12(wire, allocator));
    CHECK(av_d3d12_ResetCommandList12(wire, list, allocator, 0u));
    out.counts.assign(size * size, 0u);
    out.values.assign(4u * size * size, 0.0f);
    for (std::uint32_t y = 0u; y < size; y++) {
        std::memcpy(&out.counts[y * size], wire.memory(rig.readback_memory, std::uint64_t{y} * row_pitch), row_pitch);
        std::memcpy(&out.values[4u * y * size],
                    wire.memory(rig.readback_memory, values_offset + std::uint64_t{y} * value_row_pitch),
                    value_row_pitch);
    }
    return removed == 0u;
}

bool draw_counts(av::D3dLoopback &wire, Rig &rig, std::uint32_t pipeline, std::vector<std::uint32_t> &counts)
{
    const VertexBufferView buffer = {upload_address, static_cast<std::uint32_t>(sizeof rig.positions), 8u};
    Readback               out;
    const bool             drawn = draw(wire, rig, pipeline, buffer, triangles * 3u, out);
    counts = out.counts;
    return drawn;
}

struct Expected {
    std::vector<std::uint32_t> counts;
    std::vector<bool>          ambiguous;
};

Expected expect(const Rig &rig, std::uint32_t samples)
{
    constexpr double edge_slack = 1.0 / 256.0;
    Expected       expected;
    expected.counts.assign(size * size, 0u);
    expected.ambiguous.assign(size * size, false);
    const Sample *const offsets = pattern(samples);
    for (std::uint32_t triangle = 0u; triangle < triangles; triangle++) {
        double x[3], y[3];
        for (std::uint32_t vertex = 0u; vertex < 3u; vertex++) {
            x[vertex] = (double(rig.positions[triangle * 6u + vertex * 2u]) + 1.0) * 0.5 * size;
            y[vertex] = (1.0 - double(rig.positions[triangle * 6u + vertex * 2u + 1u])) * 0.5 * size;
        }
        const double area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
        if (std::fabs(area) < 1e-9) continue;
        for (std::uint32_t py = 0u; py < size; py++)
            for (std::uint32_t px = 0u; px < size; px++) {
                std::uint32_t covered = 0u;
                bool          close = false;
                for (std::uint32_t s = 0u; s < samples; s++) {
                    const double sx = px + 0.5 + offsets[s].x / 16.0, sy = py + 0.5 + offsets[s].y / 16.0;
                    bool         inside = true;
                    for (std::uint32_t edge = 0u; edge < 3u; edge++) {
                        const std::uint32_t a = edge, b = (edge + 1u) % 3u;
                        const double        dx = x[b] - x[a], dy = y[b] - y[a];
                        const double        value = (dx * (sy - y[a]) - dy * (sx - x[a])) * (area > 0.0 ? 1.0 : -1.0);
                        if (std::fabs(value) <= edge_slack * std::sqrt(dx * dx + dy * dy)) close = true;
                        if (value < 0.0) inside = false;
                    }
                    covered += inside ? 1u : 0u;
                }
                expected.counts[py * size + px] += covered;
                if (close) expected.ambiguous[py * size + px] = true;
            }
    }
    return expected;
}

void judge(av::D3dLoopback &wire, Rig &rig, std::uint32_t samples)
{
    const std::uint32_t pipeline = pipeline_id(counting_kind, samples);
    CHECK(make_pipeline(wire, pipeline, samples, counting_kind));
    std::vector<std::uint32_t> counts;
    CHECK(draw_counts(wire, rig, pipeline, counts));
    const Expected expected = expect(rig, samples);
    std::uint32_t  wrong = 0u, edges = 0u, total = 0u;
    for (std::uint32_t at = 0u; at < size * size; at++) {
        total += expected.counts[at];
        if (counts[at] == expected.counts[at]) continue;
        if (expected.ambiguous[at]) edges++;
        else wrong++;
    }
    std::fprintf(stderr, "forced %u samples: %u samples covered, %u pixels differ on an edge, %u elsewhere\n", samples,
                 total, edges, wrong);
    CHECK(total > size * size);
    CHECK_EQ(wrong, 0u);
    CHECK(edges <= size);
}

// A vertex in pixels, with the two values its shaders pass on and its clip w.
struct Vertex {
    double x, y;
    double a, b;
    double w;
};

struct Triangle {
    Vertex v[3];
};

struct WireVertex {
    float x, y, z, w;
    float a, b;
};

// Direct3D's rasterization of one triangle at 8 subpixel bits: the snapped
// vertices' edges, then each clip distance, which is linear in screen space
// once divided by w, at each sample. The pixel shader computes coverage from
// barycentrics in floating point, which decides a sample within its rounding
// of an edge either way, so a sample is covered here when it lies at least
// margin pixels inside every edge and plane: a positive margin gives the
// samples that must be covered, a negative one those that may be.
class ReferenceTriangle {
public:
    ReferenceTriangle(const Triangle &triangle, std::uint32_t samples, bool clips)
        : samples_(samples), clips_(clips), valid_(false)
    {
        for (std::uint32_t i = 0u; i < 3u; i++) {
            x_[i] = static_cast<std::int64_t>(std::nearbyint(triangle.v[i].x * double(subpixels)));
            y_[i] = static_cast<std::int64_t>(std::nearbyint(triangle.v[i].y * double(subpixels)));
            clip_[0][i] = triangle.v[i].a / triangle.v[i].w;
            clip_[1][i] = triangle.v[i].b / triangle.v[i].w;
        }
        const std::int64_t area = (x_[1] - x_[0]) * (y_[2] - y_[0]) - (y_[1] - y_[0]) * (x_[2] - x_[0]);
        if (area == 0) return;
        if (area < 0) swap(1u, 2u);
        valid_ = true;
    }

    std::uint32_t coverage(std::uint32_t px, std::uint32_t py, double margin) const
    {
        if (!valid_) return 0u;
        std::uint32_t       mask = 0u;
        const Sample *const offsets = pattern(samples_);
        for (std::uint32_t s = 0u; s < samples_; s++) {
            const std::int64_t sx = std::int64_t(px) * subpixels + subpixels / 2 + offsets[s].x * (subpixels / 16);
            const std::int64_t sy = std::int64_t(py) * subpixels + subpixels / 2 + offsets[s].y * (subpixels / 16);
            if (covers(sx, sy, margin)) mask |= 1u << s;
        }
        return mask;
    }

private:
    void swap(std::uint32_t a, std::uint32_t b)
    {
        std::int64_t t = x_[a];
        x_[a] = x_[b];
        x_[b] = t;
        t = y_[a];
        y_[a] = y_[b];
        y_[b] = t;
        for (double(&plane)[3] : clip_) {
            const double d = plane[a];
            plane[a] = plane[b];
            plane[b] = d;
        }
    }

    bool covers(std::int64_t sx, std::int64_t sy, double margin) const
    {
        double edge[3];
        for (std::uint32_t e = 0u; e < 3u; e++) {
            const std::uint32_t b = (e + 1u) % 3u;
            const std::int64_t  dx = x_[b] - x_[e];
            const std::int64_t  dy = y_[b] - y_[e];
            edge[e] = double(dx * (sy - y_[e]) - dy * (sx - x_[e]));
            if (edge[e] < margin * double(subpixels) * std::sqrt(double(dx * dx + dy * dy))) return false;
        }
        if (!clips_) return true;
        const double total = edge[0] + edge[1] + edge[2];
        for (const double(&plane)[3] : clip_) {
            const double d = (edge[1] * plane[0] + edge[2] * plane[1] + edge[0] * plane[2]) / total;
            if (d < margin) return false;
        }
        return true;
    }

    std::uint32_t samples_;
    bool          clips_;
    bool          valid_;
    std::int64_t  x_[3];
    std::int64_t  y_[3];
    double        clip_[2][3];
};

// Where the pixel center lies against a triangle, extrapolated outside it.
class Barycentrics {
public:
    Barycentrics(const Triangle &triangle, std::uint32_t px, std::uint32_t py) : triangle_(triangle)
    {
        const double  cx = double(px) + 0.5, cy = double(py) + 0.5;
        const Vertex &a = triangle.v[0], &b = triangle.v[1], &c = triangle.v[2];
        const double  area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        weight_[0] = ((b.x - cx) * (c.y - cy) - (b.y - cy) * (c.x - cx)) / area;
        weight_[1] = ((c.x - cx) * (a.y - cy) - (c.y - cy) * (a.x - cx)) / area;
        weight_[2] = 1.0 - weight_[0] - weight_[1];
    }

    double screen(double Vertex::*input) const
    {
        double sum = 0.0;
        for (std::uint32_t i = 0u; i < 3u; i++) sum += weight_[i] * (triangle_.v[i].*input);
        return sum;
    }

    double perspective(double Vertex::*input) const
    {
        double sum = 0.0, over_w = 0.0;
        for (std::uint32_t i = 0u; i < 3u; i++) {
            sum += weight_[i] * (triangle_.v[i].*input) / triangle_.v[i].w;
            over_w += weight_[i] / triangle_.v[i].w;
        }
        return sum / over_w;
    }

private:
    const Triangle &triangle_;
    double          weight_[3];
};

class Scene {
public:
    void add(const Vertex &a, const Vertex &b, const Vertex &c)
    {
        CHECK(count_ < max_triangles);
        if (count_ < max_triangles) triangles_[count_++] = Triangle{{a, b, c}};
    }

    static Vertex point(double x, double y) { return Vertex{x, y, 1.0, 1.0, 1.0}; }

    std::uint32_t   count() const { return count_; }
    const Triangle &triangle(std::uint32_t index) const { return triangles_[index]; }

    VertexBufferView upload(av::D3dLoopback &wire, const Rig &rig) const
    {
        std::uint8_t *const into = wire.memory(rig.upload_memory, scene_offset);
        for (std::uint32_t t = 0u; t < count_; t++) {
            for (std::uint32_t i = 0u; i < 3u; i++) {
                const Vertex    &v = triangles_[t].v[i];
                const float      x = float(v.x / 32.0 - 1.0), y = float(1.0 - v.y / 32.0), w = float(v.w);
                const WireVertex vertex = {x * w, y * w, 0.0f, w, float(v.a), float(v.b)};
                std::memcpy(into + sizeof(WireVertex) * (3u * t + i), &vertex, sizeof vertex);
            }
        }
        return VertexBufferView{upload_address + scene_offset,
                                static_cast<std::uint32_t>(sizeof(WireVertex) * 3u * count_), sizeof(WireVertex)};
    }

private:
    Triangle      triangles_[max_triangles] = {};
    std::uint32_t count_ = 0u;
};

Scene varyings()
{
    Scene      scene;
    const auto at = [](double x, double y, double a, double b, double w) { return Vertex{x, y, a, b, w}; };
    scene.add(at(4.0, 4.0, 0.0, 7.0, 1.0), at(30.0, 6.5, 20.0, 13.0, 4.0), at(8.25, 28.0, 10.0, 21.0, 2.0));
    scene.add(at(34.0, 4.0, 5.0, 3.0, 1.0), at(35.0, 5.5, 15.0, 5.0, 1.0), at(60.0, 30.0, 25.0, 4.0, 4.0));
    scene.add(at(36.5, 36.0, 2.0, 9.0, 2.0), at(60.0, 40.25, 12.0, 8.0, 1.0), at(40.0, 60.0, 30.0, 6.0, 4.0));
    scene.add(at(10.25, 40.25, 1.0, 11.0, 1.0), at(10.875, 42.375, 2.0, 14.0, 1.5), at(12.125, 40.5, 3.0, 12.0, 1.25));
    return scene;
}

// Two clip planes cross each triangle, one of them within a pixel of a
// vertex, at the w of each vertex.
Scene clipped()
{
    Scene         scene;
    std::uint32_t index = 0u;
    const auto    at = [&index](double x, double y) {
        const double w = double(1u << (index++ % 3u));
        return Vertex{x, y, (x - 20.0 - 1.0 / 32.0) * w, (40.0 + 1.0 / 64.0 - 0.5 * x - y) * w, w};
    };
    scene.add(at(2.0, 3.0), at(61.0, 9.0), at(30.0, 60.0));
    scene.add(at(5.0, 50.0), at(55.0, 62.0), at(40.0, 35.0));
    scene.add(at(22.0, 20.0), at(20.0 + 1.0 / 64.0, 34.0), at(19.5, 21.0));
    return scene;
}

// Slivers whose plane turns edge-on within a pixel of them: past its short
// edge the plane is behind the eye, yet D3D covers samples up to the edge.
Scene horizon()
{
    Scene scene;
    for (std::uint32_t i = 0u; i < 6u; i++) {
        const double x = 4.0 + 10.0 * i + double(i) / 64.0;
        scene.add(Vertex{x, 2.0, 1.0, 1.0, 1.0}, Vertex{x + 7.0, 61.0, 1.0, 1.0, 2.0},
                  Vertex{x + 3.0 / 32.0 + double(i) / 16.0, 2.0 + double(i) / 8.0, 1.0, 1.0, 8.0});
    }
    return scene;
}

void expect_varyings(const Triangle &triangle, const Barycentrics &at, double *want)
{
    want[0] = at.perspective(&Vertex::a);
    want[1] = at.screen(&Vertex::a);
    want[2] = triangle.v[0].b;
    want[3] = 1.0;
}

void expect_clip_values(const Triangle &, const Barycentrics &at, double *want)
{
    want[0] = at.perspective(&Vertex::a);
    want[1] = at.perspective(&Vertex::b);
    want[2] = 0.0;
    want[3] = 1.0;
}

void expect_written(const Triangle &, const Barycentrics &, double *) {}

// Each pixel counts the samples of the pattern every triangle covers in it.
// A pixel no triangle covers a sample of runs no pixel shader and keeps its
// clear value; one only a single triangle covers holds what that triangle's
// inputs are at the pixel center, extrapolated where the center is outside it.
template <typename Expect>
void judge_scene(const char *what, av::D3dLoopback &wire, Rig &rig, const Scene &scene, Kind kind,
                 std::uint32_t samples, Expect expect)
{
    constexpr double    edge_slack = 1.0 / 256.0;
    const std::uint32_t pipeline = pipeline_id(kind, samples);
    CHECK(make_pipeline(wire, pipeline, samples, kind));
    Readback out;
    CHECK(draw(wire, rig, pipeline, scene.upload(wire, rig), 3u * scene.count(), out));
    const bool    clips = kind == clip_kind;
    std::uint32_t wrong_counts = 0u, wrong_values = 0u, total = 0u, written = 0u, judged_values = 0u;
    for (std::uint32_t py = 0u; py < size; py++) {
        for (std::uint32_t px = 0u; px < size; px++) {
            std::uint32_t least = 0u, most = 0u, covering = 0u, touching = 0u, last = 0u;
            for (std::uint32_t t = 0u; t < scene.count(); t++) {
                const ReferenceTriangle reference(scene.triangle(t), samples, clips);
                const std::uint32_t     inside = reference.coverage(px, py, edge_slack);
                const std::uint32_t     near = reference.coverage(px, py, -edge_slack);
                least += std::uint32_t(__builtin_popcount(inside));
                most += std::uint32_t(__builtin_popcount(near));
                touching += near != 0u ? 1u : 0u;
                if (inside == 0u) continue;
                covering++;
                last = t;
            }
            const std::uint32_t at = py * size + px;
            total += least;
            if ((out.counts[at] < least || out.counts[at] > most) && wrong_counts++ < 4u)
                std::fprintf(stderr, "%s at %u samples: pixel (%u, %u) counts %u samples, D3D %u to %u\n", what,
                             samples, px, py, out.counts[at], least, most);
            const float *const pixel = &out.values[4u * at];
            written += pixel[3] != unwritten ? 1u : 0u;
            double want[4] = {unwritten, unwritten, unwritten, unwritten};
            if (touching == 1u && covering == 1u) expect(scene.triangle(last), Barycentrics(scene.triangle(last), px, py), want);
            const bool judged = touching == 0u || (touching == 1u && covering == 1u && want[3] != unwritten);
            if (!judged) continue;
            judged_values++;
            bool matches = true;
            for (std::uint32_t i = 0u; i < 4u; i++) matches = matches && std::fabs(pixel[i] - want[i]) <= value_tolerance;
            if (!matches && wrong_values++ < 4u)
                std::fprintf(stderr, "%s at %u samples: pixel (%u, %u) is (%g, %g, %g, %g), D3D's (%g, %g, %g, %g)\n",
                             what, samples, px, py, pixel[0], pixel[1], pixel[2], pixel[3], want[0], want[1], want[2],
                             want[3]);
        }
    }
    std::fprintf(stderr,
                 "%s at %u samples: %u samples covered, %u pixels written, %u judged, %u counts and %u values differ\n",
                 what, samples, total, written, judged_values, wrong_counts, wrong_values);
    CHECK(total > 0u);
    CHECK_EQ(wrong_counts, 0u);
    CHECK_EQ(wrong_values, 0u);
}

template <typename Judge>
void on_the_gpu(Judge judge_on)
{
    av::ExecutorLogRig    rig_log;
    av::LoaderHostApis    apis(rig_log.log);
    av::D3d11HostDevice  *device11 = nullptr;
    av::D3d12HostDevice  *device12 = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!host_devices(apis, device11, device12, source)) return;
    av::D3dBackend    backend(rig_log.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig_log.imports, device11, device12));
    av::D3dLoopback wire(backend, rig_log.imports, source, region_bytes, region_bytes);
    if (!imports(*device12, wire)) {
        backend.shut_down();
        return;
    }
    Rig rig;
    make_scene(wire, rig);
    judge_on(wire, rig);
    std::uint32_t removed = 1u;
    CHECK(av_d3d12_Finish12(wire, &removed));
    CHECK_EQ(removed, 0u);
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
}

}

TEST(d3d12_forced_coverage_device, uav_only_rendering_counts_the_standard_pattern_of_every_forced_sample_count)
{
    on_the_gpu([](av::D3dLoopback &wire, Rig &rig) {
        for (const std::uint32_t samples : {4u, 8u, 16u}) judge(wire, rig, samples);
    });
}

TEST(d3d12_forced_coverage_device, a_device_that_rasterizes_no_forced_count_computes_the_pattern_of_each)
{
    const WithheldSampleCounts withheld;
    on_the_gpu([](av::D3dLoopback &wire, Rig &rig) {
        for (const std::uint32_t samples : forced_counts) judge(wire, rig, samples);
    });
}

TEST(d3d12_forced_coverage_device, inputs_hold_their_perspective_screen_and_flat_values_at_the_pixel_center)
{
    const WithheldSampleCounts withheld;
    const Scene                scene = varyings();
    on_the_gpu([&scene](av::D3dLoopback &wire, Rig &rig) {
        for (const std::uint32_t samples : forced_counts)
            judge_scene("varyings", wire, rig, scene, values_kind, samples, expect_varyings);
    });
}

TEST(d3d12_forced_coverage_device, clip_distances_clip_each_sample_of_the_pattern_and_reach_the_pixel_shader)
{
    const WithheldSampleCounts withheld;
    const Scene                scene = clipped();
    on_the_gpu([&scene](av::D3dLoopback &wire, Rig &rig) {
        for (const std::uint32_t samples : forced_counts)
            judge_scene("clipped", wire, rig, scene, clip_kind, samples, expect_clip_values);
    });
}

TEST(d3d12_forced_coverage_device, a_triangle_whose_plane_turns_edge_on_beside_it_still_covers_the_pattern)
{
    const WithheldSampleCounts withheld;
    const Scene                scene = horizon();
    on_the_gpu([&scene](av::D3dLoopback &wire, Rig &rig) {
        for (const std::uint32_t samples : forced_counts)
            judge_scene("horizon", wire, rig, scene, values_kind, samples, expect_written);
    });
}

TEST(d3d12_forced_coverage_device, a_pipeline_cached_where_the_pattern_is_computed_is_not_reused_where_it_is_rasterized)
{
    const PrivateShaderCache cache;
    {
        const WithheldSampleCounts withheld;
        on_the_gpu([](av::D3dLoopback &wire, Rig &rig) { judge(wire, rig, 4u); });
    }
    CHECK(cache.files() > 0u);
    on_the_gpu([](av::D3dLoopback &wire, Rig &rig) { judge(wire, rig, 4u); });
}
