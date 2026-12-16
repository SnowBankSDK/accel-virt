#include "core/support/object_storage.hpp"
#include "executor/d3d/d3d_backend.hpp"
#include "executor/d3d/format_caps_rows.hpp"
#include "executor/shim/d3d11_capabilities.hpp"
#include "executor/host_memory_source.hpp"
#include "executor/import_table.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/d3d/d3d_dispatch_client.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace av::d3dproto;

namespace {

constexpr std::uint64_t region_bytes = std::uint64_t{1} << 20u;
constexpr std::uint64_t lent_bytes = region_bytes / 2u;
constexpr std::uint32_t usage_default = 0u, usage_staging = 3u;
constexpr std::uint32_t bind_shader_resource = 0x8u;
constexpr std::uint32_t cpu_read_write = 0x30000u;
constexpr std::uint32_t texture_2d = 3u, buffer = 1u;
constexpr std::uint32_t width = 13u, height = 7u;

bool staging_host(av::LoaderHostApis &apis, av::D3d11HostDevice *&device, av::HostMemorySource *&source)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    apis.open();
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++) {
        device = apis.d3d11_device(index);
        source = apis.memory_source(index);
        if (device != nullptr && source != nullptr) return true;
    }
    std::fprintf(stderr, "no GPU DXVK runs on here: nothing judged\n");
    return false;
}

av::ObjectStorage<av::D3dBackend> backend_storage;

class StagingSession {
public:
    StagingSession(av::ExecutorLogRig &rig, av::D3d11HostDevice &device, av::HostMemorySource &source)
        : made_(backend_storage.construct(rig.log)),
          wire_(backend_storage.object(), rig.imports, &source, region_bytes, lent_bytes)
    {
        CHECK(backend_storage.object().initialize(unshared_, rig.imports, &device));
        std::uint32_t hresult = 1u, level = 0u;
        CHECK(av_d3d_CreateDevice11(wire_, 1u, 0u, 0u, &hresult, &level));
        CHECK_EQ(hresult, 0u);
    }
    ~StagingSession() { backend_storage.object().shut_down(); }
    StagingSession(const StagingSession &) = delete;
    StagingSession &operator=(const StagingSession &) = delete;

    av::D3dLoopback &wire() { return wire_; }

private:
    class Made {
    public:
        explicit Made(av::Status status) { CHECK_STATUS(status, av::Status::ok); }
        ~Made() { backend_storage.destroy(); }
        Made(const Made &) = delete;
        Made &operator=(const Made &) = delete;
    };

    Made              made_;
    av::SessionShares unshared_;
    av::D3dLoopback   wire_;
};

ResourceDesc texture_desc(std::uint32_t format, std::uint32_t usage)
{
    ResourceDesc desc = {};
    desc.dimension = texture_2d;
    desc.width = width;
    desc.height = height;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.format = format;
    desc.sample_count = 1u;
    desc.usage = usage;
    desc.bind_flags = usage == usage_staging ? 0u : bind_shader_resource;
    desc.cpu_access = usage == usage_staging ? cpu_read_write : 0u;
    return desc;
}

// What a guest does to read a texture, and to fill one: write a staging texture, copy it to a default one, copy that
// to a second staging texture and read it. Every byte the format carries must come back.
void round_trips(av::D3dLoopback &wire, std::uint32_t format, std::uint32_t texel_bytes, std::uint32_t first_id)
{
    const std::uint32_t written = first_id, held = first_id + 1u, read_from = first_id + 2u;
    CHECK(av_d3d_CreateResource(wire, written, texture_desc(format, usage_staging), 0u, 0u, 0u));
    CHECK(av_d3d_CreateResource(wire, held, texture_desc(format, usage_default), 0u, 0u, 0u));
    CHECK(av_d3d_CreateResource(wire, read_from, texture_desc(format, usage_staging), 0u, 0u, 0u));
    static std::uint8_t sent[width * height * 16u], back[sizeof sent];
    const std::uint32_t row = width * texel_bytes, bytes = row * height;
    for (std::uint32_t at = 0u; at < bytes; at++) sent[at] = static_cast<std::uint8_t>(17u + at * 7u + format);
    const Box whole = {};
    CHECK(av_d3d_UpdateSubresource(wire, written, 0u, 0u, whole, row, bytes, 0u, sent, bytes));
    std::uint32_t hresult = 1u, row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    std::memset(back, 0, sizeof back);
    CHECK(av_d3d_ReadSubresource(wire, written, 0u, &hresult, &row_pitch, &depth_pitch, back, bytes, &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(read, std::uint64_t{bytes});
    CHECK(std::memcmp(sent, back, bytes) == 0);
    CHECK(av_d3d_CopyResource(wire, held, written));
    CHECK(av_d3d_CopyResource(wire, read_from, held));
    hresult = 1u;
    std::memset(back, 0, sizeof back);
    CHECK(av_d3d_ReadSubresource(wire, read_from, 0u, &hresult, &row_pitch, &depth_pitch, back, bytes, &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(read, std::uint64_t{bytes});
    CHECK(std::memcmp(sent, back, bytes) == 0);
}

}

TEST(d3d_staging_device, a_staging_texture_carries_every_byte_to_a_default_texture_and_back)
{
    av::ExecutorLogRig    rig;
    av::LoaderHostApis    apis(rig.log);
    av::D3d11HostDevice  *device = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!staging_host(apis, device, source)) return;
    StagingSession session(rig, *device, *source);
    constexpr std::uint32_t rgba8_unorm = 28u, rgba32_float = 2u, r16_uint = 57u;
    round_trips(session.wire(), rgba8_unorm, 4u, 10u);
    round_trips(session.wire(), rgba32_float, 16u, 20u);
    round_trips(session.wire(), r16_uint, 2u, 30u);
    CHECK_EQ(session.wire().refused(), 0u);
}

TEST(d3d_staging_device, a_staging_texture_of_a_96_bit_format_carries_every_byte_to_a_default_texture_and_back)
{
    av::ExecutorLogRig    rig;
    av::LoaderHostApis    apis(rig.log);
    av::D3d11HostDevice  *device = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!staging_host(apis, device, source)) return;
    StagingSession session(rig, *device, *source);
    constexpr std::uint32_t rgb32_float = 6u, rgb32_uint = 7u, rgb32_sint = 8u;
    round_trips(session.wire(), rgb32_uint, 12u, 10u);
    round_trips(session.wire(), rgb32_sint, 12u, 20u);
    round_trips(session.wire(), rgb32_float, 12u, 30u);
    CHECK_EQ(session.wire().refused(), 0u);
}

TEST(d3d_staging_device, a_staging_buffer_carries_every_byte_to_a_default_buffer_and_back)
{
    av::ExecutorLogRig    rig;
    av::LoaderHostApis    apis(rig.log);
    av::D3d11HostDevice  *device = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!staging_host(apis, device, source)) return;
    StagingSession   session(rig, *device, *source);
    av::D3dLoopback &wire = session.wire();
    constexpr std::uint32_t bytes = 4096u;
    ResourceDesc staging = {};
    staging.dimension = buffer;
    staging.width = bytes;
    staging.usage = usage_staging;
    staging.cpu_access = cpu_read_write;
    ResourceDesc held = staging;
    held.usage = usage_default;
    held.cpu_access = 0u;
    CHECK(av_d3d_CreateResource(wire, 10u, staging, 0u, 0u, 0u));
    CHECK(av_d3d_CreateResource(wire, 11u, held, 0u, 0u, 0u));
    CHECK(av_d3d_CreateResource(wire, 12u, staging, 0u, 0u, 0u));
    static std::uint8_t sent[bytes], back[bytes];
    for (std::uint32_t at = 0u; at < bytes; at++) sent[at] = static_cast<std::uint8_t>(at * 13u + 5u);
    const Box whole = {};
    CHECK(av_d3d_UpdateSubresource(wire, 10u, 0u, 0u, whole, bytes, bytes, 0u, sent, bytes));
    CHECK(av_d3d_CopyResource(wire, 11u, 10u));
    CHECK(av_d3d_CopyResource(wire, 12u, 11u));
    std::uint32_t hresult = 1u, row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t read = 0u;
    CHECK(av_d3d_ReadSubresource(wire, 12u, 0u, &hresult, &row_pitch, &depth_pitch, back, bytes, &read));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(read, std::uint64_t{bytes});
    CHECK(std::memcmp(sent, back, bytes) == 0);
    CHECK_EQ(wire.refused(), 0u);
}

TEST(d3d_staging_device, every_mip_and_layer_of_a_96_bit_texture_the_host_reports_mips_for_reads_back_what_was_written)
{
    av::ExecutorLogRig    rig;
    av::LoaderHostApis    apis(rig.log);
    av::D3d11HostDevice  *device = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!staging_host(apis, device, source)) return;
    StagingSession   session(rig, *device, *source);
    av::D3dLoopback &wire = session.wire();
    constexpr std::uint32_t rgb32_uint = 7u, mips = 4u, layers = 3u, edge = 16u, texel = 12u;
    // What the guest is told of the format is what the host answers here. A device that has the format with linear
    // tiling only makes no mipped array of it, and must not have said it does.
    constexpr std::uint32_t supports_mip = 0x1000u;
    static FormatCaps rows[256];
    const std::uint64_t given = device->capabilities().formats().give(reinterpret_cast<std::uint8_t *>(rows), sizeof rows);
    CHECK(given >= (rgb32_uint + 1u) * sizeof(FormatCaps));
    if ((rows[rgb32_uint].support & supports_mip) == 0u) {
        std::fprintf(stderr, "this GPU reports no mips for R32G32B32_UINT: its mipped arrays are not judged\n");
        return;
    }
    ResourceDesc desc = texture_desc(rgb32_uint, usage_default);
    desc.width = edge;
    desc.height = edge;
    desc.mip_levels = mips;
    desc.depth_or_array = layers;
    CHECK(av_d3d_CreateResource(wire, 10u, desc, 0u, 0u, 0u));
    static std::uint8_t sent[edge * edge * texel], back[sizeof sent];
    const Box whole = {};
    for (std::uint32_t layer = 0u; layer < layers; layer++)
        for (std::uint32_t mip = 0u; mip < mips; mip++) {
            const std::uint32_t side = edge >> mip, row = side * texel, bytes = row * side, index = layer * mips + mip;
            for (std::uint32_t at = 0u; at < bytes; at++) sent[at] = static_cast<std::uint8_t>(at * 3u + index * 29u + 1u);
            CHECK(av_d3d_UpdateSubresource(wire, 10u, index, 0u, whole, row, bytes, 0u, sent, bytes));
        }
    for (std::uint32_t layer = 0u; layer < layers; layer++)
        for (std::uint32_t mip = 0u; mip < mips; mip++) {
            const std::uint32_t side = edge >> mip, row = side * texel, bytes = row * side, index = layer * mips + mip;
            for (std::uint32_t at = 0u; at < bytes; at++) sent[at] = static_cast<std::uint8_t>(at * 3u + index * 29u + 1u);
            std::uint32_t hresult = 1u, row_pitch = 0u, depth_pitch = 0u;
            std::uint64_t read = 0u;
            std::memset(back, 0, sizeof back);
            CHECK(av_d3d_ReadSubresource(wire, 10u, index, &hresult, &row_pitch, &depth_pitch, back, bytes, &read));
            CHECK_EQ(hresult, 0u);
            CHECK_EQ(read, std::uint64_t{bytes});
            CHECK(std::memcmp(sent, back, bytes) == 0);
        }
    CHECK_EQ(wire.refused(), 0u);
}

// The host maps a staging resource where it lies, so a read of one subresource, or of some of its bytes, must start at
// that subresource and those bytes.
TEST(d3d_staging_device, a_range_of_one_subresource_of_a_staging_texture_reads_the_bytes_at_that_range)
{
    av::ExecutorLogRig    rig;
    av::LoaderHostApis    apis(rig.log);
    av::D3d11HostDevice  *device = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!staging_host(apis, device, source)) return;
    StagingSession   session(rig, *device, *source);
    av::D3dLoopback &wire = session.wire();
    constexpr std::uint32_t rgba8_unorm = 28u, texture_3d = 4u, edge = 16u, mips = 2u, texel = 4u;
    ResourceDesc layered = texture_desc(rgba8_unorm, usage_staging);
    layered.width = edge;
    layered.height = edge;
    layered.mip_levels = mips;
    layered.depth_or_array = 2u;
    ResourceDesc volume = layered;
    volume.dimension = texture_3d;
    volume.mip_levels = 1u;
    volume.depth_or_array = 3u;
    CHECK(av_d3d_CreateResource(wire, 10u, layered, 0u, 0u, 0u));
    CHECK(av_d3d_CreateResource(wire, 11u, volume, 0u, 0u, 0u));
    static std::uint8_t sent[edge * edge * texel * 3u], back[sizeof sent];
    const Box whole = {};
    const auto judge = [&](std::uint32_t id, std::uint32_t index, std::uint32_t side, std::uint32_t slices) {
        const std::uint32_t row = side * texel, slice = row * side, bytes = slice * slices;
        for (std::uint32_t at = 0u; at < bytes; at++) sent[at] = static_cast<std::uint8_t>(at * 5u + at / 251u + index * 31u);
        CHECK(av_d3d_UpdateSubresource(wire, id, index, 0u, whole, row, slice, 0u, sent, bytes));
        const std::uint32_t from = bytes / 2u + 6u, wanted = row + 9u;
        std::uint32_t hresult = 1u, row_pitch = 0u, depth_pitch = 0u;
        std::uint64_t read = 0u;
        std::memset(back, 0, sizeof back);
        CHECK(av_d3d_ReadSubresourceRange(wire, id, index, from, &hresult, &row_pitch, &depth_pitch, back, wanted, &read));
        CHECK_EQ(hresult, 0u);
        CHECK_EQ(read, std::uint64_t{wanted});
        CHECK(std::memcmp(sent + from, back, wanted) == 0);
    };
    for (std::uint32_t index = 0u; index < 4u; index++) judge(10u, index, edge >> (index % mips), 1u);
    judge(11u, 0u, edge, 3u);
    CHECK_EQ(wire.refused(), 0u);
}
