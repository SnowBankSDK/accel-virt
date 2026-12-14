#include "core/log/driver_log.hpp"
#include "executor/d3d/d3d9_lanes.hpp"
#include "executor/d3d/d3d9_slices.hpp"
#include "executor/d3d/slice_storages.hpp"
#include "executor/eventfd_wake.hpp"
#include "executor/host_memory_source.hpp"
#include "executor/import_table.hpp"
#include "executor/source_memory.hpp"
#include "executor/sharing/host_shares.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/d3d/d3d_backend.hpp"
#include "executor/shim/compositor_device.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/d3d9_host_device.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "executor/d3d/shared_surfaces.hpp"
#include "proto/resources/cross_adapter_layout.hpp"
#include "proto/resources/surface_point.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/executor/lease_rig.hpp"
#include "proto/d3d/buffer_slice_support.hpp"
#include "proto/d3d/resource_footprint.hpp"
#include "executor/shim/host_heap.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/resources/host_memory_request.hpp"
#include "harness/platform/mock_platform.hpp"
#include "proto/generated/d3d9/d3d9_dispatch_client.h"

#include <unistd.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace av {

struct D3dBackendProbe {
    static WatchedBlocks &blocks(D3dBackend &backend) { return backend.blocks_; }
    static D3d9Session   &d3d9(D3dBackend &backend) { return backend.d3d9_; }
};

struct D3d9SessionProbe {
    static IDirect3DDevice9 *device(const D3d9Session &session) { return session.device(); }
};

struct WatchedBlocksProbe {
    static void draw_from(WatchedBlocks &blocks, BlockSource &source) { blocks.blocks_ = &source; }
};

}

namespace {

using namespace av::d3d9proto;

constexpr std::uint32_t format_a8r8g8b8 = 21u;
constexpr std::uint32_t kind_render_target = 1u;
constexpr std::uint32_t clear_target = 0x1u;
constexpr std::uint32_t size = 64u;
constexpr std::uint32_t red = 0xffff0000u;
constexpr std::uint32_t blue = 0xff0000ffu;
constexpr std::uint32_t invalid_call = 0x8876086cu;
constexpr std::uint32_t more_data = 0x88760867u;

enum Id : std::uint32_t { device = 1, target, other_device, other_target };

bool host_devices(av::LoaderHostApis &apis, av::D3d11HostDevice *&device11, av::D3d9HostDevice *&device9)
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
        device9 = apis.d3d9_device(index);
        if (device11 != nullptr && device9 != nullptr) return true;
    }
    std::fprintf(stderr, "no GPU here runs DXVK's d3d9: nothing judged\n");
    return false;
}

std::uint32_t gpu_of(av::LoaderHostApis &apis, const av::D3d9HostDevice *device9)
{
    std::uint32_t index = 0u;
    while (index < apis.gpu_count() && apis.d3d9_device(index) != device9) index++;
    return index;
}

struct Pixels {
    std::uint32_t hresult = 1u, width = 0u, height = 0u, format = 0u, pitch = 0u;
    std::uint8_t  bytes[size * size * 4u] = {};
    std::uint64_t written = 0u;

    std::uint32_t at(std::uint32_t x, std::uint32_t y) const
    {
        std::uint32_t value = 0u;
        std::memcpy(&value, bytes + std::size_t{y} * pitch + std::size_t{x} * 4u, sizeof(value));
        return value;
    }
};

bool read(av::D3dLoopback &wire, std::uint32_t surface, Pixels &out)
{
    return av_d3d9_ReadSurface9(wire, surface, 0u, &out.hresult, &out.width, &out.height, &out.format, &out.pitch,
                                out.bytes, sizeof(out.bytes), &out.written);
}

}

TEST(d3d9_session_device, a_cleared_render_target_reads_back_as_cleared)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);

    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));
    const Rect right = {static_cast<std::int32_t>(size / 2u), 0, static_cast<std::int32_t>(size),
                        static_cast<std::int32_t>(size)};
    CHECK(av_d3d9_Clear9(wire, 1u, &right, clear_target, blue, 1.0f, 0u));

    Pixels pixels;
    CHECK(read(wire, target, pixels));
    CHECK_EQ(pixels.hresult, 0u);
    CHECK_EQ(pixels.width, size);
    CHECK_EQ(pixels.height, size);
    CHECK_EQ(pixels.format, format_a8r8g8b8);
    CHECK(pixels.pitch >= size * 4u);
    CHECK_EQ(pixels.written, std::uint64_t{pixels.pitch} * size);
    CHECK_EQ(pixels.at(0u, 0u), red);
    CHECK_EQ(pixels.at(size / 2u - 1u, size - 1u), red);
    CHECK_EQ(pixels.at(size / 2u, 0u), blue);
    CHECK_EQ(pixels.at(size - 1u, size - 1u), blue);
    Pixels short_of_room;
    CHECK(av_d3d9_ReadSurface9(wire, target, 0u, &short_of_room.hresult, &short_of_room.width, &short_of_room.height,
                               &short_of_room.format, &short_of_room.pitch, short_of_room.bytes,
                               std::uint64_t{pixels.pitch} * (size - 1u), &short_of_room.written));
    CHECK_EQ(short_of_room.hresult, more_data);
    CHECK_EQ(short_of_room.written, 0u);
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);
}

TEST(d3d9_session_device, another_devices_surface_is_refused_and_removes_the_device)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);

    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_CreateDevice9(wire, other_device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, other_target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));

    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK(hresult != 0u);

    CHECK(av_d3d9_SelectDevice9(wire, device));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));
    Pixels pixels;
    CHECK(read(wire, target, pixels));
    CHECK_EQ(pixels.hresult, 0u);
    CHECK_EQ(pixels.at(1u, 1u), red);
}

TEST(d3d9_session_device, a_surface_the_host_cannot_make_names_nothing)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);

    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, 0u, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_CreateSurface9(wire, target, 9u, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, 0x10000u, size, format_a8r8g8b8, 0u, 0u, 0u));
    Pixels pixels;
    CHECK(read(wire, target, pixels));
    CHECK_EQ(pixels.hresult, invalid_call);
    CHECK_EQ(pixels.written, 0u);
}

namespace {

constexpr std::uint32_t format_dxt1 = 0x31545844u;
constexpr std::uint32_t pool_default = 0u;
constexpr std::uint32_t pool_managed = 1u;
constexpr std::uint32_t usage_write_only = 0x8u;
constexpr std::uint32_t triangle_list = 4u;
constexpr std::uint32_t render_state_cull = 22u;
constexpr std::uint32_t cull_none = 1u;
constexpr std::uint32_t render_state_lighting = 137u;
constexpr std::uint32_t fvf_xyzrhw_diffuse = 0x004u | 0x040u;
constexpr std::uint32_t decl_float4 = 3u;
constexpr std::uint32_t decl_d3dcolor = 4u;
constexpr std::uint32_t usage_position = 0u;
constexpr std::uint32_t usage_color = 10u;
constexpr std::uint32_t green = 0xff00ff00u;
constexpr std::uint32_t black = 0xff000000u;

enum DrawId : std::uint32_t {
    draw_device = 10, draw_target, vertices, declaration, vertex_shader, pixel_shader, texture, dxt_texture,
    plain_surface, lockable_target, unlockable_target
};

constexpr std::uint32_t pass_through_vs[] = {0xfffe0200u, 0x0200001fu, 0x80000000u, 0x900f0000u, 0x0200001fu,
                                             0x8000000au, 0x900f0001u, 0x02000001u, 0xc00f0000u, 0x90e40000u,
                                             0x02000001u, 0xd00f0000u, 0x90e40001u, 0x0000ffffu};
constexpr std::uint32_t pass_through_ps[] = {0xffff0200u, 0x0200001fu, 0x80000000u, 0x900f0000u,
                                             0x02000001u, 0x800f0800u, 0x90e40000u, 0x0000ffffu};

struct ClipVertex {
    float         x, y, z, w;
    std::uint32_t color;
};

struct ScreenVertex {
    float         x, y, z, rhw;
    std::uint32_t color;
};

void make_target(av::D3dLoopback &wire)
{
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, draw_device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, draw_target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, draw_target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, black, 1.0f, 0u));
    const std::uint32_t states[] = {render_state_cull, cull_none, render_state_lighting, 0u};
    CHECK(av_d3d9_SetRenderStates9(wire, 4u, states));
}

void declare_screen_vertices(av::D3dLoopback &wire, std::uint32_t declared)
{
    constexpr std::uint32_t usage_positiont = 9u;
    const VertexElement elements[2] = {{0u, 0u, decl_float4, 0u, usage_positiont, 0u},
                                       {0u, 16u, decl_d3dcolor, 0u, usage_color, 0u}};
    CHECK(av_d3d9_CreateVertexDeclaration9(wire, declared, 2u, elements));
    CHECK(av_d3d9_SetVertexDeclaration9(wire, declared));
}

}

TEST(d3d9_session_device, a_shaded_triangle_lands_where_it_was_drawn)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    make_target(wire);

    const ClipVertex triangle[3] = {{-1.0f, 1.0f, 0.5f, 1.0f, green},
                                    {1.0f, -1.0f, 0.5f, 1.0f, green},
                                    {-1.0f, -1.0f, 0.5f, 1.0f, green}};
    CHECK(av_d3d9_CreateVertexBuffer9(wire, vertices, sizeof(triangle), usage_write_only, 0u, pool_default));
    CHECK(av_d3d9_WriteBuffer9(wire, vertices, 0u, 0u, reinterpret_cast<const std::uint8_t *>(triangle),
                               sizeof(triangle)));
    const VertexElement elements[2] = {{0u, 0u, decl_float4, 0u, usage_position, 0u},
                                       {0u, 16u, decl_d3dcolor, 0u, usage_color, 0u}};
    CHECK(av_d3d9_CreateVertexDeclaration9(wire, declaration, 2u, elements));
    CHECK(av_d3d9_CreateVertexShader9(wire, vertex_shader, reinterpret_cast<const std::uint8_t *>(pass_through_vs),
                                      sizeof(pass_through_vs)));
    CHECK(av_d3d9_CreatePixelShader9(wire, pixel_shader, reinterpret_cast<const std::uint8_t *>(pass_through_ps),
                                     sizeof(pass_through_ps)));
    CHECK(av_d3d9_SetVertexDeclaration9(wire, declaration));
    CHECK(av_d3d9_SetVertexShader9(wire, vertex_shader));
    CHECK(av_d3d9_SetPixelShader9(wire, pixel_shader));
    CHECK(av_d3d9_SetStreamSource9(wire, 0u, vertices, 0u, sizeof(ClipVertex)));
    CHECK(av_d3d9_DrawPrimitive9(wire, triangle_list, 0u, 1u));

    Pixels pixels;
    CHECK(read(wire, draw_target, pixels));
    CHECK_EQ(pixels.hresult, 0u);
    CHECK_EQ(pixels.at(2u, size - 3u), green);
    CHECK_EQ(pixels.at(size - 3u, 2u), black);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
}

TEST(d3d9_session_device, a_declaration_of_no_elements_is_made_on_the_host_and_set_and_destroyed_like_any_other)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    make_target(wire);
    CHECK(av_d3d9_CreateVertexDeclaration9(wire, declaration, 0u, nullptr));
    CHECK(av_d3d9_SetVertexDeclaration9(wire, declaration));
    CHECK(av_d3d9_SetVertexDeclaration9(wire, 0u));
    CHECK(av_d3d9_Destroy9(wire, declaration));
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);
}

TEST(d3d9_session_device, a_pretransformed_triangle_needs_no_shader)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    make_target(wire);

    const float               edge = static_cast<float>(size);
    const ScreenVertex triangle[3] = {{0.0f, 0.0f, 0.5f, 1.0f, green},
                                      {edge, edge, 0.5f, 1.0f, green},
                                      {0.0f, edge, 0.5f, 1.0f, green}};
    CHECK(av_d3d9_CreateVertexBuffer9(wire, vertices, sizeof(triangle), usage_write_only, fvf_xyzrhw_diffuse,
                                      pool_managed));
    CHECK(av_d3d9_WriteBuffer9(wire, vertices, 0u, 0u, reinterpret_cast<const std::uint8_t *>(triangle),
                               sizeof(triangle)));
    declare_screen_vertices(wire, declaration);
    CHECK(av_d3d9_SetStreamSource9(wire, 0u, vertices, 0u, sizeof(ScreenVertex)));
    CHECK(av_d3d9_DrawPrimitive9(wire, triangle_list, 0u, 1u));

    Pixels pixels;
    CHECK(read(wire, draw_target, pixels));
    CHECK_EQ(pixels.at(2u, size - 3u), green);
    CHECK_EQ(pixels.at(size - 3u, 2u), black);
    CHECK_EQ(wire.refused(), 0u);
}

TEST(d3d9_session_device, a_vertex_format_code_is_refused_since_the_guest_sends_declarations)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    make_target(wire);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_SetFvf9(wire, fvf_xyzrhw_diffuse));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK(hresult != 0u);
}

TEST(d3d9_session_device, the_last_pixel_of_a_line_is_drawn_only_while_last_pixel_is_on)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    make_target(wire);

    constexpr std::uint32_t line_list = 2u;
    constexpr std::uint32_t line_strip = 3u;
    constexpr std::uint32_t render_state_last_pixel = 16u;
    const ScreenVertex lines[4] = {{10.0f, 10.0f, 0.5f, 1.0f, green},
                                   {30.0f, 10.0f, 0.5f, 1.0f, green},
                                   {10.0f, 20.0f, 0.5f, 1.0f, green},
                                   {30.0f, 20.0f, 0.5f, 1.0f, green}};
    CHECK(av_d3d9_CreateVertexBuffer9(wire, vertices, sizeof(lines), usage_write_only, fvf_xyzrhw_diffuse,
                                      pool_managed));
    CHECK(av_d3d9_WriteBuffer9(wire, vertices, 0u, 0u, reinterpret_cast<const std::uint8_t *>(lines), sizeof(lines)));
    declare_screen_vertices(wire, declaration);
    CHECK(av_d3d9_SetStreamSource9(wire, 0u, vertices, 0u, sizeof(ScreenVertex)));
    const std::uint32_t off[] = {render_state_last_pixel, 0u};
    CHECK(av_d3d9_SetRenderStates9(wire, 2u, off));
    CHECK(av_d3d9_DrawPrimitive9(wire, line_list, 0u, 2u));
    Pixels pixels;
    CHECK(read(wire, draw_target, pixels));
    CHECK_EQ(pixels.at(20u, 10u), green);
    CHECK_EQ(pixels.at(30u, 10u), black);
    CHECK_EQ(pixels.at(30u, 20u), black);
    const std::uint32_t on[] = {render_state_last_pixel, 1u};
    CHECK(av_d3d9_SetRenderStates9(wire, 2u, on));
    CHECK(av_d3d9_DrawPrimitive9(wire, line_list, 0u, 2u));
    CHECK(read(wire, draw_target, pixels));
    CHECK_EQ(pixels.at(30u, 10u), green);
    CHECK_EQ(pixels.at(30u, 20u), green);
    CHECK_EQ(pixels.at(31u, 10u), black);
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, black, 1.0f, 0u));
    CHECK(av_d3d9_DrawPrimitive9(wire, line_strip, 1u, 2u));
    CHECK(read(wire, draw_target, pixels));
    CHECK_EQ(pixels.at(30u, 20u), green);
    CHECK_EQ(wire.refused(), 0u);
}

TEST(d3d9_session_device, a_device_draws_line_ends_by_its_own_last_pixel_state_not_another_devices)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    make_target(wire);
    constexpr std::uint32_t line_list = 2u;
    constexpr std::uint32_t render_state_last_pixel = 16u;
    constexpr std::uint32_t other_vertices = 40u;
    constexpr std::uint32_t other_declaration = 41u;
    const std::uint32_t off[] = {render_state_last_pixel, 0u};
    CHECK(av_d3d9_SetRenderStates9(wire, 2u, off));

    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, other_device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_SelectDevice9(wire, other_device));
    CHECK(av_d3d9_CreateSurface9(wire, other_target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, other_target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, black, 1.0f, 0u));
    const std::uint32_t states[] = {render_state_cull, cull_none, render_state_lighting, 0u};
    CHECK(av_d3d9_SetRenderStates9(wire, 4u, states));
    const ScreenVertex line[2] = {{10.0f, 10.0f, 0.5f, 1.0f, green}, {30.0f, 10.0f, 0.5f, 1.0f, green}};
    CHECK(av_d3d9_CreateVertexBuffer9(wire, other_vertices, sizeof(line), usage_write_only, fvf_xyzrhw_diffuse,
                                      pool_managed));
    CHECK(av_d3d9_WriteBuffer9(wire, other_vertices, 0u, 0u, reinterpret_cast<const std::uint8_t *>(line),
                               sizeof(line)));
    declare_screen_vertices(wire, other_declaration);
    CHECK(av_d3d9_SetStreamSource9(wire, 0u, other_vertices, 0u, sizeof(ScreenVertex)));
    CHECK(av_d3d9_DrawPrimitive9(wire, line_list, 0u, 1u));
    Pixels pixels;
    CHECK(read(wire, other_target, pixels));
    CHECK_EQ(pixels.at(20u, 10u), green);
    CHECK_EQ(pixels.at(30u, 10u), green);

    CHECK(av_d3d9_SelectDevice9(wire, draw_device));
    CHECK(av_d3d9_CreateVertexBuffer9(wire, vertices, sizeof(line), usage_write_only, fvf_xyzrhw_diffuse,
                                      pool_managed));
    CHECK(av_d3d9_WriteBuffer9(wire, vertices, 0u, 0u, reinterpret_cast<const std::uint8_t *>(line), sizeof(line)));
    declare_screen_vertices(wire, declaration);
    CHECK(av_d3d9_SetStreamSource9(wire, 0u, vertices, 0u, sizeof(ScreenVertex)));
    CHECK(av_d3d9_DrawPrimitive9(wire, line_list, 0u, 1u));
    CHECK(read(wire, draw_target, pixels));
    CHECK_EQ(pixels.at(20u, 10u), green);
    CHECK_EQ(pixels.at(30u, 10u), black);
    CHECK_EQ(wire.refused(), 0u);
}

TEST(d3d9_session_device, a_texture_write_reads_back_where_it_was_written)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, draw_device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);

    CHECK(av_d3d9_CreateTexture9(wire, texture, 1u, 8u, 8u, 1u, 1u, 0u, format_a8r8g8b8, pool_managed));
    std::uint32_t zeros[64] = {};
    CHECK(av_d3d9_WriteTexture9(wire, texture, 0u, Box{0u, 0u, 0u, 8u, 8u, 1u}, 32u, 0u, 0u,
                                reinterpret_cast<const std::uint8_t *>(zeros), sizeof(zeros)));
    const std::uint32_t corner[4] = {red, blue, blue, red};
    CHECK(av_d3d9_WriteTexture9(wire, texture, 0u, Box{6u, 6u, 0u, 8u, 8u, 1u}, 8u, 0u, 0u,
                                reinterpret_cast<const std::uint8_t *>(corner), sizeof(corner)));
    Pixels pixels;
    CHECK(read(wire, texture, pixels));
    CHECK_EQ(pixels.hresult, 0u);
    CHECK_EQ(pixels.at(6u, 6u), red);
    CHECK_EQ(pixels.at(7u, 6u), blue);
    CHECK_EQ(pixels.at(6u, 7u), blue);
    CHECK_EQ(pixels.at(7u, 7u), red);
    CHECK_EQ(pixels.at(5u, 6u), 0u);

    CHECK(av_d3d9_CreateTexture9(wire, dxt_texture, 1u, 8u, 8u, 1u, 1u, 0u, format_dxt1, pool_managed));
    std::uint8_t blocks[32];
    for (std::uint32_t at = 0u; at < sizeof(blocks); at++) blocks[at] = static_cast<std::uint8_t>(at * 7u + 1u);
    CHECK(av_d3d9_WriteTexture9(wire, dxt_texture, 0u, Box{0u, 0u, 0u, 8u, 8u, 1u}, 16u, 0u, 0u, blocks,
                                sizeof(blocks)));
    Pixels compressed;
    CHECK(read(wire, dxt_texture, compressed));
    CHECK_EQ(compressed.hresult, 0u);
    CHECK_EQ(compressed.written, std::uint64_t{compressed.pitch} * 2u);
    CHECK(std::memcmp(compressed.bytes, blocks, 16u) == 0);
    CHECK(std::memcmp(compressed.bytes + compressed.pitch, blocks + 16u, 16u) == 0);

    CHECK(av_d3d9_WriteTexture9(wire, texture, 0u, Box{0u, 0u, 0u, 9u, 8u, 1u}, 36u, 0u, 0u,
                                reinterpret_cast<const std::uint8_t *>(zeros), sizeof(zeros)));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK(hresult != 0u);
}

TEST(d3d9_session_device, a_surface_write_reads_back_where_it_was_written)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, draw_device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);

    constexpr std::uint32_t kind_offscreen_plain = 3u;
    constexpr std::uint32_t lockable = 0x1u;
    CHECK(av_d3d9_CreateSurface9(wire, plain_surface, kind_offscreen_plain, 8u, 8u, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_CreateSurface9(wire, lockable_target, kind_render_target, 8u, 8u, format_a8r8g8b8, 0u, 0u,
                                 lockable));
    CHECK(av_d3d9_CreateSurface9(wire, unlockable_target, kind_render_target, 8u, 8u, format_a8r8g8b8, 0u, 0u, 0u));
    const std::uint32_t corner[4] = {red, blue, blue, red};
    for (const std::uint32_t surface : {plain_surface, lockable_target, unlockable_target}) {
        CHECK(av_d3d9_ColorFill9(wire, surface, 0u, Rect{0, 0, 0, 0}, black));
        CHECK(av_d3d9_WriteTexture9(wire, surface, 0u, Box{6u, 6u, 0u, 8u, 8u, 1u}, 8u, 0u, 0u,
                                    reinterpret_cast<const std::uint8_t *>(corner), sizeof(corner)));
        Pixels pixels;
        CHECK(read(wire, surface, pixels));
        CHECK_EQ(pixels.hresult, 0u);
        CHECK_EQ(pixels.at(6u, 6u), red);
        CHECK_EQ(pixels.at(7u, 6u), blue);
        CHECK_EQ(pixels.at(6u, 7u), blue);
        CHECK_EQ(pixels.at(7u, 7u), red);
        CHECK_EQ(pixels.at(5u, 6u), black);
        CHECK_EQ(pixels.at(0u, 0u), black);
    }
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);

    CHECK(av_d3d9_WriteTexture9(wire, plain_surface, 0u, Box{6u, 6u, 0u, 9u, 8u, 1u}, 12u, 0u, 0u,
                                reinterpret_cast<const std::uint8_t *>(corner), sizeof(corner)));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK(hresult != 0u);
}

TEST(d3d9_session_device, a_color_fill_reaches_the_host_only_inside_its_surface)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    constexpr std::uint32_t lockable = 0x1u;
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, draw_device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, lockable_target, kind_render_target, 8u, 8u, format_a8r8g8b8, 0u, 0u,
                                 lockable));
    CHECK(av_d3d9_ColorFill9(wire, lockable_target, 0u, Rect{0, 0, 0, 0}, black));
    CHECK(av_d3d9_ColorFill9(wire, lockable_target, 0u, Rect{6, 6, 8, 8}, red));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    Pixels pixels;
    CHECK(read(wire, lockable_target, pixels));
    CHECK_EQ(pixels.hresult, 0u);
    CHECK_EQ(pixels.at(0u, 0u), black);
    CHECK_EQ(pixels.at(5u, 5u), black);
    CHECK_EQ(pixels.at(6u, 6u), red);
    CHECK_EQ(pixels.at(7u, 7u), red);

    const Rect outside[] = {Rect{0, 0, 9, 8}, Rect{0, 0, 8, 9}, Rect{-1, 0, 8, 8},
                            Rect{-2147483647 - 1, 0, 2147483647, 2147483647}, Rect{0, 6, 4, 2}};
    std::uint32_t id = 200u;
    for (const Rect &rect : outside) {
        const std::uint32_t filler = id++;
        const std::uint32_t filled = id++;
        CHECK(av_d3d9_CreateDevice9(wire, filler, 0u, &hresult));
        CHECK_EQ(hresult, 0u);
        CHECK(av_d3d9_CreateSurface9(wire, filled, kind_render_target, 8u, 8u, format_a8r8g8b8, 0u, 0u, lockable));
        CHECK(av_d3d9_Finish9(wire, &hresult));
        CHECK_EQ(hresult, 0u);
        CHECK(av_d3d9_ColorFill9(wire, filled, 0u, rect, blue));
        CHECK(av_d3d9_Finish9(wire, &hresult));
        CHECK(hresult != 0u);
    }
    backend.shut_down();
}

TEST(d3d9_session_device, a_lockable_depth_surface_reads_back_the_depth_it_was_cleared_to)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    constexpr std::uint32_t kind_depth_stencil = 2u;
    constexpr std::uint32_t format_d32f_lockable = 82u;
    constexpr std::uint32_t clear_zbuffer = 0x2u;
    constexpr std::uint32_t quarter = 0x3E800000u;
    constexpr std::uint32_t depth = other_target + 1u;
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_CreateSurface9(wire, depth, kind_depth_stencil, size, size, format_d32f_lockable, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
    CHECK(av_d3d9_SetDepthStencil9(wire, depth, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_zbuffer, 0u, 0.25f, 0u));

    Pixels pixels;
    CHECK(read(wire, depth, pixels));
    CHECK_EQ(pixels.hresult, 0u);
    CHECK_EQ(pixels.format, format_d32f_lockable);
    CHECK(pixels.pitch >= size * 4u);
    CHECK_EQ(pixels.written, std::uint64_t{pixels.pitch} * size);
    CHECK_EQ(pixels.at(0u, 0u), quarter);
    CHECK_EQ(pixels.at(size - 1u, size - 1u), quarter);
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
}

TEST(d3d9_session_device, a_multisampled_render_target_reads_back_resolved)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    constexpr std::uint32_t four_samples = 4u;
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, size, size, format_a8r8g8b8, four_samples, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));
    const Rect right = {static_cast<std::int32_t>(size / 2u), 0, static_cast<std::int32_t>(size),
                        static_cast<std::int32_t>(size)};
    CHECK(av_d3d9_Clear9(wire, 1u, &right, clear_target, blue, 1.0f, 0u));

    Pixels pixels;
    CHECK(read(wire, target, pixels));
    CHECK_EQ(pixels.hresult, 0u);
    CHECK_EQ(pixels.width, size);
    CHECK_EQ(pixels.height, size);
    CHECK_EQ(pixels.written, std::uint64_t{pixels.pitch} * size);
    CHECK_EQ(pixels.at(0u, 0u), red);
    CHECK_EQ(pixels.at(size / 2u - 1u, size - 1u), red);
    CHECK_EQ(pixels.at(size / 2u, 0u), blue);
    CHECK_EQ(pixels.at(size - 1u, size - 1u), blue);
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
}

TEST(d3d9_session_device, a_present_point_stages_the_frame_the_commands_before_it_drew)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    constexpr std::uint64_t key = 0x9150u;
    constexpr std::uint32_t format_r5g6b5 = 23u;
    av::HostHeap            surfaces_heap;
    av::SharedSurfaces      surfaces(surfaces_heap);
    av::D3dBackend          backend(rig.log);
    av::HostShares *shares = nullptr;
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++)
        if (apis.d3d11_device(index) == device11) shares = apis.shares(index);
    CHECK(shares != nullptr);
    if (shares == nullptr) return;
    av::SessionShares session;
    session.bind(*shares, 1u, backend);
    CHECK(backend.initialize(session, rig.imports, device11, nullptr, &surfaces, device9));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t   hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));
    const Rect right = {static_cast<std::int32_t>(size / 2u), 0, static_cast<std::int32_t>(size),
                        static_cast<std::int32_t>(size)};
    CHECK(av_d3d9_Clear9(wire, 1u, &right, clear_target, blue, 1.0f, 0u));
    CHECK(av_d3d9_PresentPoint9(wire, target, 0u, key, 1u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, green, 1.0f, 0u));

    AvFrameView view = {};
    CHECK(surfaces.map(av::SurfacePoint(key, 1u), 1000u, view));
    CHECK_EQ(view.width, size);
    CHECK_EQ(view.height, size);
    CHECK(view.row_pitch >= size * 4u);
    std::uint32_t west = 0u, east = 0u;
    std::memcpy(&west, view.pixels + (size / 2u) * view.row_pitch, sizeof west);
    std::memcpy(&east, view.pixels + (size / 2u) * view.row_pitch + (size - 1u) * 4u, sizeof east);
    CHECK_EQ(west, red);
    CHECK_EQ(east, blue);
    surfaces.unmap(av::SurfacePoint(key, 1u));
    CHECK(!surfaces.map(av::SurfacePoint(key, 1u), 0u, view));

    constexpr std::uint32_t four_samples = 4u;
    constexpr std::uint32_t sampled = 77u;
    CHECK(av_d3d9_CreateSurface9(wire, sampled, kind_render_target, size, size, format_a8r8g8b8, four_samples, 0u,
                                 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, sampled, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, blue, 1.0f, 0u));
    CHECK(av_d3d9_PresentPoint9(wire, sampled, 0u, key, 4u));
    CHECK(surfaces.map(av::SurfacePoint(key, 4u), 1000u, view));
    std::uint32_t resolved = 0u;
    std::memcpy(&resolved, view.pixels + (size / 2u) * view.row_pitch + (size / 2u) * 4u, sizeof resolved);
    CHECK_EQ(resolved, blue);
    surfaces.unmap(av::SurfacePoint(key, 4u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));

    CHECK(av_d3d9_PresentPoint9(wire, target, 0u, key, 0u));
    CHECK(av_d3d9_PresentPoint9(wire, target, 0u, 0u, 2u));
    CHECK(av_d3d9_CreateSurface9(wire, other_target, kind_render_target, size, size, format_r5g6b5, 0u, 0u, 0u));
    CHECK(av_d3d9_PresentPoint9(wire, other_target, 0u, key, 3u));
    CHECK(!surfaces.map(av::SurfacePoint(key, 3u), 0u, view));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(surfaces.invariants_hold());
    backend.shut_down();
    shares->release(1u, key);
    device11->retire_shares();
}

TEST(d3d9_session_device, a_present_point_of_nothing_is_refused)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::HostHeap       surfaces_heap;
    av::SharedSurfaces surfaces(surfaces_heap);
    av::D3dBackend     backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, &surfaces, device9));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t   hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK(av_d3d9_PresentPoint9(wire, target, 0u, 0x9151u, 1u));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK(hresult != 0u);
    CHECK_EQ(wire.refused(), 0u);
}


TEST(d3d9_session_device, a_flipped_primary_is_shared_under_its_key_as_it_was_drawn)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::HostShares *const shares = apis.shares(gpu_of(apis, device9));
    constexpr std::uint64_t key = 0x9160u, other_key = 0x9161u;
    constexpr std::uint32_t domain = 1u, format_r5g6b5 = 23u;
    av::HostHeap       surfaces_heap;
    av::SharedSurfaces surfaces(surfaces_heap);
    av::D3dBackend     backend(rig.log);
    av::SessionShares  session;
    session.bind(*shares, domain, backend);
    CHECK(backend.initialize(session, rig.imports, device11, nullptr, &surfaces, device9));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t   hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));
    CHECK(av_d3d9_PresentPoint9(wire, target, 0u, key, 0u));
    CHECK(av_d3d9_Finish9(wire, &hresult));

    std::uint32_t shown[size * size] = {};
    constexpr std::uint32_t most_flips = 4u;
    const auto flips_until = [&](std::uint32_t colour) {
        for (std::uint32_t flip = 0u; flip < most_flips; flip++) {
            CHECK(av_d3d9_PresentPoint9(wire, target, 0u, key, 0u));
            CHECK(av_d3d9_Finish9(wire, &hresult));
            if (device11->read_image(domain, key, shown, size * 4u, size, size) &&
                (shown[size * size / 2u] & 0x00ffffffu) == (colour & 0x00ffffffu))
                return true;
        }
        return false;
    };
    CHECK(flips_until(red));
    CHECK_EQ(shown[0] & 0x00ffffffu, red & 0x00ffffffu);
    CHECK_EQ(shown[size * size - 1u] & 0x00ffffffu, red & 0x00ffffffu);
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, blue, 1.0f, 0u));
    CHECK(flips_until(blue));

    CHECK(av_d3d9_CreateSurface9(wire, other_target, kind_render_target, size, size, format_r5g6b5, 0u, 0u, 0u));
    CHECK(av_d3d9_PresentPoint9(wire, other_target, 0u, other_key, 0u));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK(!device11->read_image(domain, other_key, shown, size * 4u, size, size));
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
    shares->release(domain, 0u);
}

TEST(d3d9_session_device, a_shared_surface_refused_for_a_taken_id_publishes_no_key_and_leaves_the_id_presented_as_itself)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::HostShares *const shares = apis.shares(gpu_of(apis, device9));
    constexpr std::uint64_t key = 0x9168u;
    constexpr std::uint32_t domain = 1u, kind_surface = 1u;
    av::HostHeap       surfaces_heap;
    av::SharedSurfaces surfaces(surfaces_heap);
    av::D3dBackend     backend(rig.log);
    av::SessionShares  session;
    session.bind(*shares, domain, backend);
    CHECK(backend.initialize(session, rig.imports, device11, nullptr, &surfaces, device9));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t   hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK(av_d3d9_SelectDevice9(wire, other_device));
    CHECK(av_d3d9_CreateDevice9(wire, other_device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));

    CHECK(av_d3d9_SelectDevice9(wire, device));
    CHECK(av_d3d9_CreateSharedSurface9(wire, target, kind_surface, size, size, format_a8r8g8b8, key));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK(hresult != 0u);
    std::uint32_t shown[size * size] = {};
    CHECK(!device11->read_image(domain, key, shown, size * 4u, size, size));

    CHECK(av_d3d9_SelectDevice9(wire, other_device));
    bool flipped = false;
    constexpr std::uint32_t most_flips = 4u;
    for (std::uint32_t flip = 0u; flip < most_flips && !flipped; flip++) {
        CHECK(av_d3d9_PresentPoint9(wire, target, 0u, key, 0u));
        CHECK(av_d3d9_Finish9(wire, &hresult));
        flipped = device11->read_image(domain, key, shown, size * 4u, size, size) &&
                  (shown[size * size / 2u] & 0x00ffffffu) == (red & 0x00ffffffu);
    }
    CHECK(flipped);
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
    shares->release(domain, 0u);
}

TEST(d3d9_session_device,
     a_shared_render_target_is_the_image_direct3d_11_and_a_second_direct3d_9_device_read_with_no_present_point)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::HostShares *const shares = apis.shares(gpu_of(apis, device9));
    constexpr std::uint64_t key = 0x9170u, texture_key = 0x9171u, nobodys_key = 0x9172u;
    constexpr std::uint32_t domain = 1u, kind_surface = 1u, kind_texture = 2u;
    constexpr std::uint32_t opened = 30u, copy = 31u, shared_texture = 32u, never_opened = 33u;
    av::HostHeap       surfaces_heap;
    av::SharedSurfaces surfaces(surfaces_heap);
    av::D3dBackend     backend(rig.log);
    av::SessionShares  session;
    session.bind(*shares, domain, backend);
    CHECK(backend.initialize(session, rig.imports, device11, nullptr, &surfaces, device9));
    av::D3dLoopback wire(backend, rig.imports);
    const Rect all = {0, 0, static_cast<std::int32_t>(size), static_cast<std::int32_t>(size)};
    const Rect right = {static_cast<std::int32_t>(size / 2u), 0, static_cast<std::int32_t>(size),
                        static_cast<std::int32_t>(size)};
    std::uint32_t seen[size * size] = {};
    const auto through_d3d11 = [&](std::uint64_t name, std::uint32_t left, std::uint32_t far_right) {
        return device11->read_image(domain, name, seen, size * 4u, size, size) &&
               (seen[size * (size / 2u)] & 0x00ffffffu) == (left & 0x00ffffffu) &&
               (seen[size * (size / 2u) + size - 1u] & 0x00ffffffu) == (far_right & 0x00ffffffu);
    };

    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSharedSurface9(wire, target, kind_surface, size, size, format_a8r8g8b8, key));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, green, 1.0f, 0u));
    CHECK(av_d3d9_PresentPoint9(wire, target, 0u, key, 0u));
    bool presented = false;
    for (int waited = 0; waited < 200 && !presented; waited++) {
        presented = through_d3d11(key, green, green);
        if (!presented) usleep(10000);
    }
    CHECK(presented);
    Pixels drawn;
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));
    CHECK(av_d3d9_Clear9(wire, 1u, &right, clear_target, blue, 1.0f, 0u));
    CHECK(read(wire, target, drawn));
    CHECK_EQ(drawn.hresult, 0u);
    CHECK_EQ(drawn.at(1u, size / 2u), red);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(through_d3d11(key, red, blue));

    CHECK(av_d3d9_SelectDevice9(wire, other_device));
    hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, other_device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    hresult = 1u;
    CHECK(av_d3d9_OpenSharedSurface9(wire, opened, key, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, copy, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_StretchRect9(wire, opened, 0u, all, copy, 0u, all, 0u));
    Pixels copied;
    CHECK(read(wire, copy, copied));
    CHECK_EQ(copied.hresult, 0u);
    CHECK_EQ(copied.at(1u, size / 2u), red);
    CHECK_EQ(copied.at(size - 2u, size / 2u), blue);

    CHECK(av_d3d9_SelectDevice9(wire, device));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, green, 1.0f, 0u));
    CHECK(read(wire, target, drawn));
    CHECK_EQ(drawn.at(1u, size / 2u), green);
    CHECK(through_d3d11(key, green, green));
    CHECK(av_d3d9_PresentPoint9(wire, target, 0u, key, 0u));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(through_d3d11(key, green, green));
    CHECK(av_d3d9_SelectDevice9(wire, other_device));
    CHECK(av_d3d9_StretchRect9(wire, opened, 0u, all, copy, 0u, all, 0u));
    CHECK(read(wire, copy, copied));
    CHECK_EQ(copied.at(1u, size / 2u), green);
    CHECK_EQ(copied.at(size - 2u, size / 2u), green);
    hresult = 0u;
    CHECK(av_d3d9_OpenSharedSurface9(wire, never_opened, nobodys_key, &hresult));
    CHECK(hresult != 0u);

    CHECK(av_d3d9_SelectDevice9(wire, device));
    CHECK(av_d3d9_CreateSharedSurface9(wire, shared_texture, kind_texture, size, size, format_a8r8g8b8, texture_key));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, shared_texture, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, blue, 1.0f, 0u));
    CHECK(read(wire, shared_texture, drawn));
    CHECK_EQ(drawn.at(1u, size / 2u), blue);
    CHECK(through_d3d11(texture_key, blue, blue));
    CHECK(through_d3d11(key, green, green));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
    shares->release(domain, 0u);
}

TEST(d3d9_session_device, a_flip_with_no_compositor_crosses_through_the_cpu)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::CompositorDevice *const compositor = device11->compositor();
    device11->use_compositor(nullptr);
    av::HostShares *const shares = apis.shares(gpu_of(apis, device9));
    constexpr std::uint64_t key = 0x9170u;
    constexpr std::uint32_t domain = 1u;
    {
        av::HostHeap       surfaces_heap;
        av::SharedSurfaces surfaces(surfaces_heap);
        av::D3dBackend     backend(rig.log);
        av::SessionShares  session;
        session.bind(*shares, domain, backend);
        CHECK(backend.initialize(session, rig.imports, device11, nullptr, &surfaces, device9));
        av::D3dLoopback wire(backend, rig.imports);
        std::uint32_t   hresult = 1u;
        CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
        CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
        CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
        CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, blue, 1.0f, 0u));
        std::uint32_t shown[size * size] = {};
        bool          arrived = false;
        for (std::uint32_t flip = 0u; flip < 4u && !arrived; flip++) {
            CHECK(av_d3d9_PresentPoint9(wire, target, 0u, key, 0u));
            CHECK(av_d3d9_Finish9(wire, &hresult));
            arrived = device11->read_image(domain, key, shown, size * 4u, size, size) &&
                      (shown[size * size / 2u] & 0x00ffffffu) == (blue & 0x00ffffffu);
        }
        CHECK(arrived);
        backend.shut_down();
    }
    shares->release(domain, 0u);
    device11->use_compositor(compositor);
}

TEST(d3d9_session_device, each_flipping_device_has_a_lane_of_its_own_and_gives_it_back)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::HostShares *const shares = apis.shares(gpu_of(apis, device9));
    constexpr std::uint32_t domain = 1u, devices = 8u;
    av::MockPlatform platform;
    {
        av::HostHeap       surfaces_heap;
        av::SharedSurfaces surfaces(surfaces_heap);
        av::D3dBackend     backend(rig.log);
        av::WatchedBlocksProbe::draw_from(av::D3dBackendProbe::blocks(backend), platform);
        av::SessionShares session;
        session.bind(*shares, domain, backend);
        CHECK(backend.initialize(session, rig.imports, device11, nullptr, &surfaces, device9));
        av::D3dLoopback wire(backend, rig.imports);
        std::uint32_t   hresult = 1u;
        std::uint32_t   shown[size * size] = {};
        const auto      shows = [&](std::uint32_t made, std::uint32_t drawn, std::uint64_t key, bool starved) {
            CHECK(av_d3d9_CreateDevice9(wire, made, 0u, &hresult));
            CHECK_EQ(hresult, 0u);
            CHECK(av_d3d9_CreateSurface9(wire, drawn, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
            CHECK(av_d3d9_SetRenderTarget9(wire, 0u, drawn, 0u));
            CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, blue, 1.0f, 0u));
            if (starved) platform.fail_allocation_at(1u);
            bool arrived = false;
            for (std::uint32_t flip = 0u; flip < 4u && !arrived; flip++) {
                CHECK(av_d3d9_PresentPoint9(wire, drawn, 0u, key, 0u));
                CHECK(av_d3d9_Finish9(wire, &hresult));
                arrived = device11->read_image(domain, key, shown, size * 4u, size, size) &&
                          (shown[size * size / 2u] & 0x00ffffffu) == (blue & 0x00ffffffu);
            }
            platform.fail_allocation_at(0u);
            return arrived;
        };
        CHECK(shows(1u, 2u, 0x9180u, true));
        CHECK(av_d3d9_Destroy9(wire, 2u));
        CHECK(av_d3d9_Destroy9(wire, 1u));
        CHECK(shows(1u, 2u, 0x9181u, true));
        CHECK(av_d3d9_Destroy9(wire, 2u));
        CHECK(av_d3d9_Destroy9(wire, 1u));
        for (std::uint32_t index = 0u; index < devices; index++)
            CHECK(shows(10u + 2u * index, 11u + 2u * index, 0x9190u + index, false));
        CHECK_EQ(wire.refused(), 0u);
        CHECK(backend.invariants_hold());
        backend.shut_down();
    }
    shares->release(domain, 0u);
}

namespace {

constexpr std::uint32_t slice_bytes = 256u;
constexpr std::uint32_t slice_usage = 0x208u;

bool slice_host(av::LoaderHostApis &apis, av::D3d11HostDevice *&device11, av::D3d9HostDevice *&device9,
                av::HostMemorySource *&source)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    apis.open();
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++) {
        device11 = apis.d3d11_device(index);
        device9 = apis.d3d9_device(index);
        source = apis.memory_source(index);
        if (device11 == nullptr || device9 == nullptr || source == nullptr) continue;
        source->honour_guest_pat();
        CHECK(source->mappable_types() != 0u);
        return true;
    }
    std::fprintf(stderr, "no GPU here runs DXVK's d3d9 with memory to share: nothing judged\n");
    return false;
}

bool buffer_holds(IDirect3DVertexBuffer9 *buffer, const std::uint8_t *expected)
{
    void *mapped = nullptr;
    if (FAILED(buffer->Lock(0u, 0u, &mapped, D3DLOCK_READONLY))) return false;
    const bool same = std::memcmp(mapped, expected, slice_bytes) == 0;
    buffer->Unlock();
    return same;
}

void fill_buffer(IDirect3DVertexBuffer9 *buffer, std::uint8_t byte)
{
    void *mapped = nullptr;
    CHECK(SUCCEEDED(buffer->Lock(0u, 0u, &mapped, D3DLOCK_DISCARD)));
    std::memset(mapped, byte, slice_bytes);
    buffer->Unlock();
}

}

namespace {

bool lent_copies_done(av::D3dBackend &backend)
{
    const av::D3d9Session &session = av::D3dBackendProbe::d3d9(backend);
    for (std::uint32_t tries = 0u; tries < 2000u && session.lent_reached() < session.lent_issued(); tries++) usleep(1000u);
    return session.lent_reached() >= session.lent_issued();
}

}

TEST(d3d9_session_device, a_copy_into_lent_memory_lands_in_the_memory_imported_now_where_a_retired_one_was)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice  *device11 = nullptr;
    av::D3d9HostDevice   *device9 = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!slice_host(apis, device11, device9, source)) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports, source, 16u << 20u, 8u << 20u);
    const av::HostMemoryRequest upload(av::HostMemoryRequest::Kind::upload, 0u);
    constexpr std::uint32_t edge = 8u;
    constexpr std::uint32_t pitch = edge * 4u;
    constexpr std::uint64_t small_bytes = 4096u;
    constexpr std::uint64_t large_bytes = std::uint64_t{1} << 20u;
    const Rect whole = {0, 0, static_cast<std::int32_t>(edge), static_cast<std::int32_t>(edge)};
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, edge, edge, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_ColorFill9(wire, target, 0u, Rect{0, 0, 0, 0}, red));
    const std::uint64_t small = wire.open_memory(upload, small_bytes);
    CHECK(small != 0u);
    CHECK(av_d3d9_CopyToLent9(wire, target, 0u, whole, small, pitch, 0u, 0u));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(lent_copies_done(backend));
    std::uint32_t texel = 0u;
    if (wire.memory(small, 0u) != nullptr) std::memcpy(&texel, wire.memory(small, 0u), sizeof(texel));
    CHECK_EQ(texel, red);
    wire.close_memory(small);

    // The next import takes the slot, so its address and handle, of the memory just retired.
    const std::uint64_t large = wire.open_memory(upload, large_bytes);
    CHECK_EQ(large, small);
    CHECK(av_d3d9_ColorFill9(wire, target, 0u, Rect{0, 0, 0, 0}, blue));
    CHECK(av_d3d9_CopyToLent9(wire, target, 0u, whole, large, pitch, 0u, edge));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(lent_copies_done(backend));
    texel = 0u;
    if (wire.memory(large, pitch * edge) != nullptr) std::memcpy(&texel, wire.memory(large, pitch * edge), sizeof(texel));
    CHECK_EQ(texel, blue);
    CHECK_EQ(wire.refused(), 0u);
    wire.close_memory(large);
    backend.shut_down();
}

TEST(d3d9_session_device, a_copy_into_lent_memory_reads_the_level_and_face_it_names_and_never_a_depth_surface)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice  *device11 = nullptr;
    av::D3d9HostDevice   *device9 = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!slice_host(apis, device11, device9, source)) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports, source, 16u << 20u, 8u << 20u);
    const av::HostMemoryRequest upload(av::HostMemoryRequest::Kind::upload, 0u);
    constexpr std::uint32_t edge = 8u;
    constexpr std::uint32_t pitch = edge * 4u;
    constexpr std::uint32_t usage_render_target = 0x1u;
    constexpr std::uint32_t flat = 1u;
    constexpr std::uint32_t cubic = 2u;
    constexpr std::uint32_t kind_depth_stencil = 2u;
    constexpr std::uint32_t format_d24s8 = 75u;
    constexpr std::uint32_t faces = 6u;
    constexpr std::uint32_t shown_face = 2u;
    enum : std::uint32_t { levelled = 50u, cube, depth };
    const Rect whole = {0, 0, static_cast<std::int32_t>(edge), static_cast<std::int32_t>(edge)};
    const Rect second_level = {0, 0, static_cast<std::int32_t>(edge / 2u), static_cast<std::int32_t>(edge / 2u)};
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateTexture9(wire, levelled, flat, edge, edge, 1u, 2u, usage_render_target, format_a8r8g8b8, 0u));
    CHECK(av_d3d9_ColorFill9(wire, levelled, 0u, Rect{0, 0, 0, 0}, red));
    CHECK(av_d3d9_ColorFill9(wire, levelled, 1u, Rect{0, 0, 0, 0}, blue));
    CHECK(av_d3d9_CreateTexture9(wire, cube, cubic, edge, edge, 1u, 1u, usage_render_target, format_a8r8g8b8, 0u));
    for (std::uint32_t face = 0u; face < faces; face++)
        CHECK(av_d3d9_ColorFill9(wire, cube, face, Rect{0, 0, 0, 0}, face == shown_face ? blue : red));
    const std::uint64_t lent = wire.open_memory(upload, 4096u);
    CHECK(lent != 0u);
    CHECK(av_d3d9_CopyToLent9(wire, levelled, 1u, second_level, lent, pitch, 0u, 0u));
    CHECK(av_d3d9_CopyToLent9(wire, cube, shown_face, whole, lent, pitch, 0u, edge / 2u));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(lent_copies_done(backend));
    std::uint32_t level_texel = 0u, face_texel = 0u;
    if (wire.memory(lent, 0u) != nullptr) std::memcpy(&level_texel, wire.memory(lent, 0u), sizeof(level_texel));
    if (wire.memory(lent, pitch * (edge / 2u)) != nullptr)
        std::memcpy(&face_texel, wire.memory(lent, pitch * (edge / 2u)), sizeof(face_texel));
    CHECK_EQ(level_texel, blue);
    CHECK_EQ(face_texel, blue);
    CHECK_EQ(wire.refused(), 0u);

    CHECK(av_d3d9_CreateSurface9(wire, depth, kind_depth_stencil, edge, edge, format_d24s8, 0u, 0u, 0u));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    const std::uint64_t issued = av::D3dBackendProbe::d3d9(backend).lent_issued();
    CHECK(av_d3d9_CopyToLent9(wire, depth, 0u, whole, lent, pitch, 0u, 0u));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK(hresult != 0u);
    CHECK_EQ(av::D3dBackendProbe::d3d9(backend).lent_issued(), issued);
    wire.close_memory(lent);
    backend.shut_down();
}

TEST(d3d9_session_device, a_render_target_is_copied_into_lent_memory_row_by_row_and_a_copy_that_does_not_fit_is_refused)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice  *device11 = nullptr;
    av::D3d9HostDevice   *device9 = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!slice_host(apis, device11, device9, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports, source, 16u << 20u, 8u << 20u);
    constexpr std::uint32_t pitch = size * 4u + 32u;
    const std::uint64_t memory = wire.open_memory(av::HostMemoryRequest(av::HostMemoryRequest::Kind::readback, 0u),
                                                  std::size_t{pitch} * size);
    av::SourceMemory *const store = rig.imports.named(memory);
    CHECK(store != nullptr);
    std::memset(store->pointer(), 0x5a, store->size());

    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));
    const Rect right = {static_cast<std::int32_t>(size / 2u), 0, static_cast<std::int32_t>(size),
                        static_cast<std::int32_t>(size)};
    CHECK(av_d3d9_Clear9(wire, 1u, &right, clear_target, blue, 1.0f, 0u));
    const Rect all = {0, 0, static_cast<std::int32_t>(size), static_cast<std::int32_t>(size)};
    CHECK(av_d3d9_CopyToLent9(wire, target, 0u, all, memory, pitch, 0u, 0u));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);
    for (int waited = 0; waited < 2000; waited++) {
        std::uint32_t last = 0u;
        std::memcpy(&last, store->pointer() + std::size_t{size - 1u} * pitch + (size / 2u) * 4u, sizeof(last));
        if (last == blue) break;
        usleep(1000);
    }
    for (std::uint32_t y = 0u; y < size; y += 9u) {
        const std::uint8_t *const row = store->pointer() + std::size_t{y} * pitch;
        std::uint32_t left = 0u, edge = 0u;
        std::memcpy(&left, row, sizeof(left));
        std::memcpy(&edge, row + (size / 2u) * 4u, sizeof(edge));
        CHECK_EQ(left, red);
        CHECK_EQ(edge, blue);
        CHECK_EQ(row[size * 4u], 0x5au);
    }
    CHECK(av_d3d9_CopyToLent9(wire, target, 0u, all, memory, size * 4u - 4u, 0u, 0u));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK(hresult != 0u);
    wire.close_memory(memory);
    backend.shut_down();
}

TEST(d3d9_session_device,
     a_flip_model_swap_chain_across_adapters_draws_into_lent_rows_and_the_device_that_opens_them_reads_them_in_place)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice  *device11 = nullptr;
    av::D3d9HostDevice   *device9 = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!slice_host(apis, device11, device9, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports, source, 16u << 20u, 8u << 20u);
    enum : std::uint32_t {
        display_device = 20,
        display_target,
        render_device,
        shared_surface,
        shared_texture,
        opened_surface,
        opened_texture,
        refused_surface
    };
    constexpr std::uint32_t format_x8r8g8b8 = 22u;
    constexpr std::uint32_t kind_lent_surface = 1u;
    constexpr std::uint32_t kind_lent_texture = 2u;
    constexpr std::uint32_t wide = 60u;
    constexpr std::uint8_t  untouched = 0x5au;
    const av::CrossAdapterLayout across(wide, size, format_a8r8g8b8, 4u);
    CHECK(across.valid());
    const std::uint32_t pitch = across.pitch();
    CHECK(pitch > wide * 4u);
    const av::HostMemoryRequest lend(av::HostMemoryRequest::Kind::readback, 0u);
    const std::uint64_t surface_memory = wire.open_memory(lend, across.bytes());
    const std::uint64_t texture_memory = wire.open_memory(lend, across.bytes());
    av::SourceMemory *const surface_rows = rig.imports.named(surface_memory);
    av::SourceMemory *const texture_rows = rig.imports.named(texture_memory);
    CHECK(surface_rows != nullptr && texture_rows != nullptr);
    std::memset(surface_rows->pointer(), untouched, surface_rows->size());
    std::memset(texture_rows->pointer(), untouched, texture_rows->size());
    const auto texel = [pitch](const av::SourceMemory *rows, std::uint32_t x, std::uint32_t y) {
        std::uint32_t value = 0u;
        std::memcpy(&value, rows->pointer() + std::size_t{y} * pitch + std::size_t{x} * 4u, sizeof(value));
        return value;
    };
    const auto holds = [&texel, pitch](const av::SourceMemory *rows, std::uint32_t left, std::uint32_t right) {
        for (std::uint32_t y = 0u; y < size; y += 7u) {
            if (texel(rows, 0u, y) != left || texel(rows, wide / 2u - 1u, y) != left ||
                texel(rows, wide / 2u, y) != right || texel(rows, wide - 1u, y) != right)
                return false;
            if (rows->pointer()[std::size_t{y} * pitch + wide * 4u] != untouched) return false;
        }
        return true;
    };
    const Rect all = {0, 0, static_cast<std::int32_t>(wide), static_cast<std::int32_t>(size)};
    const Rect right_half = {static_cast<std::int32_t>(wide / 2u), 0, static_cast<std::int32_t>(wide),
                             static_cast<std::int32_t>(size)};

    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, display_device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, display_target, kind_render_target, wide, size, format_x8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SelectDevice9(wire, render_device));
    hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, render_device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateLentSurface9(wire, shared_surface, kind_lent_surface, wide, size, format_a8r8g8b8,
                                     surface_memory, pitch));
    CHECK(av_d3d9_CreateLentSurface9(wire, shared_texture, kind_lent_texture, wide, size, format_a8r8g8b8,
                                     texture_memory, pitch));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK_EQ(surface_rows->pointer()[0], untouched);
    CHECK_EQ(texture_rows->pointer()[0], untouched);

    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, shared_texture, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));
    CHECK(av_d3d9_Clear9(wire, 1u, &right_half, clear_target, blue, 1.0f, 0u));
    CHECK(av_d3d9_StretchRect9(wire, shared_texture, 0u, all, shared_surface, 0u, all, 0u));
    Pixels drawn;
    CHECK(read(wire, shared_surface, drawn));
    CHECK_EQ(drawn.hresult, 0u);
    CHECK_EQ(drawn.at(1u, size / 2u), red);
    CHECK_EQ(drawn.at(wide - 2u, size / 2u), blue);
    CHECK(holds(texture_rows, red, blue));
    CHECK(holds(surface_rows, red, blue));

    CHECK(av_d3d9_SelectDevice9(wire, display_device));
    CHECK(av_d3d9_CreateLentSurface9(wire, opened_surface, kind_lent_surface, wide, size, format_a8r8g8b8,
                                     surface_memory, pitch));
    CHECK(av_d3d9_CreateLentSurface9(wire, opened_texture, kind_lent_texture, wide, size, format_a8r8g8b8,
                                     texture_memory, pitch));
    CHECK(av_d3d9_StretchRect9(wire, opened_surface, 0u, all, display_target, 0u, all, 0u));
    Pixels shown;
    CHECK(read(wire, display_target, shown));
    CHECK_EQ(shown.hresult, 0u);
    CHECK_EQ(shown.at(1u, size / 2u), red);
    CHECK_EQ(shown.at(wide - 2u, size / 2u), blue);
    CHECK(holds(surface_rows, red, blue));
    CHECK(holds(texture_rows, red, blue));

    CHECK(av_d3d9_SelectDevice9(wire, render_device));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, green, 1.0f, 0u));
    CHECK(av_d3d9_Clear9(wire, 1u, &right_half, clear_target, red, 1.0f, 0u));
    CHECK(read(wire, shared_texture, drawn));
    CHECK_EQ(drawn.hresult, 0u);
    CHECK_EQ(drawn.at(1u, size / 2u), green);
    CHECK(holds(texture_rows, green, red));
    CHECK(holds(surface_rows, red, blue));
    CHECK(av_d3d9_SelectDevice9(wire, display_device));
    CHECK(av_d3d9_StretchRect9(wire, opened_texture, 0u, all, display_target, 0u, all, 0u));
    CHECK(read(wire, display_target, shown));
    CHECK_EQ(shown.at(1u, size / 2u), green);
    CHECK_EQ(shown.at(wide - 2u, size / 2u), red);
    CHECK_EQ(wire.refused(), 0u);

    CHECK(av_d3d9_Destroy9(wire, opened_surface));
    CHECK(av_d3d9_Destroy9(wire, opened_texture));
    CHECK(av_d3d9_Destroy9(wire, display_target));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_SelectDevice9(wire, render_device));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, shared_surface, 0u));
    CHECK(av_d3d9_Destroy9(wire, shared_texture));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, blue, 1.0f, 0u));
    CHECK(read(wire, shared_surface, drawn));
    CHECK_EQ(drawn.hresult, 0u);
    CHECK_EQ(drawn.at(1u, size / 2u), blue);
    CHECK(holds(texture_rows, green, red));
    CHECK(holds(surface_rows, blue, blue));

    CHECK(av_d3d9_CreateLentSurface9(wire, refused_surface, kind_lent_surface, wide, size, format_a8r8g8b8,
                                     surface_memory, wide * 4u - 4u));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK(hresult != 0u);
    wire.close_memory(surface_memory);
    wire.close_memory(texture_memory);
    backend.shut_down();
}

TEST(d3d9_session_device, a_buffer_on_a_slice_it_cannot_be_drawn_from_in_place_is_copied_into_before_each_draw)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice  *device11 = nullptr;
    av::D3d9HostDevice   *device9 = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!slice_host(apis, device11, device9, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports, source, 16u << 20u, 8u << 20u);
    const std::uint64_t memory = wire.open_memory(av::HostMemoryRequest(av::HostMemoryRequest::Kind::upload, 0u),
                                                  4096u);
    av::SourceMemory *const store = rig.imports.named(memory);
    CHECK(store != nullptr);
    for (std::uint32_t at = 0u; at < slice_bytes; at++) store->pointer()[at] = static_cast<std::uint8_t>(at * 3u + 1u);

    IDirect3DDevice9 *device = nullptr;
    CHECK_EQ(device9->make_device(device), 0);
    IDirect3DVertexBuffer9 *buffer = nullptr;
    CHECK(SUCCEEDED(device->CreateVertexBuffer(slice_bytes, slice_usage, 0u, D3DPOOL_DEFAULT, &buffer, nullptr)));
    {
        av::MockPlatform   platform;
        av::DriverLog      lines(rig.sink, "slices: ");
        av::SliceStorages  storages(platform, lines);
        av::EventfdWake    wake;
        av::D3d9Lanes      lanes(platform, wake, lines);
        av::D3d9Slices     slices(platform, storages, lanes, lines);
        CHECK(!slices.supported());
        slices.initialize(device9, &rig.imports);
        CHECK(slices.supported());
        CHECK(slices.bind(device, 3u, buffer, memory, 0u, slice_bytes));
        CHECK(slices.stream_bound(device, 0u, 3u));
        fill_buffer(buffer, 0xEEu);
        slices.copy_in_use(device);
        CHECK(buffer_holds(buffer, store->pointer()));
        for (std::uint32_t at = 0u; at < slice_bytes; at++) store->pointer()[at] = static_cast<std::uint8_t>(at + 9u);
        slices.copy_in_use(device);
        CHECK(slices.invariants_hold());
        CHECK(slices.detach(3u, buffer));
        CHECK(buffer_holds(buffer, store->pointer()));
        slices.forget_device(device);
        slices.reclaim();
        CHECK(slices.invariants_hold());
        slices.shut_down();
        CHECK(!slices.supported());
    }
    buffer->Release();
    device->Release();
    wire.close_memory(memory);
    backend.shut_down();
}

TEST(d3d9_session_device, a_device_that_can_draw_from_a_slice_in_place_is_probed_allowed_and_leaves_it_with_the_buffers_bytes)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice  *device11 = nullptr;
    av::D3d9HostDevice   *device9 = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!slice_host(apis, device11, device9, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports, source, 16u << 20u, 8u << 20u);
    const std::uint64_t memory = wire.open_memory(av::HostMemoryRequest(av::HostMemoryRequest::Kind::upload, 0u),
                                                  4096u);
    av::SourceMemory *const store = rig.imports.named(memory);
    CHECK(store != nullptr);
    if (store == nullptr) {
        backend.shut_down();
        return;
    }
    for (std::uint32_t at = 0u; at < slice_bytes; at++) store->pointer()[at] = static_cast<std::uint8_t>(at * 5u + 2u);

    IDirect3DDevice9 *device = nullptr;
    CHECK_EQ(device9->make_device(device), 0);
    IDirect3DVertexBuffer9 *buffer = nullptr;
    CHECK(SUCCEEDED(device->CreateVertexBuffer(slice_bytes, slice_usage, 0u, D3DPOOL_DEFAULT, &buffer, nullptr)));
    {
        av::MockPlatform   platform;
        av::DriverLog      lines(rig.sink, "slices: ");
        av::SliceStorages  storages(platform, lines);
        av::EventfdWake    wake;
        av::D3d9Lanes      lanes(platform, wake, lines);
        av::D3d9Slices     slices(platform, storages, lanes, lines);
        slices.initialize(device9, &rig.imports);
        if (slices.probe(device)) {
            av::D3d9Lane *const lane = lanes.find(device);
            CHECK(lane != nullptr);
            CHECK(lane->allowed());
            CHECK(lane->connected());
            CHECK(lane->bindable(buffer));
            CHECK(!lane->bindable(nullptr));
            CHECK(slices.bind(device, 3u, buffer, memory, 0u, slice_bytes));
            CHECK(slices.invariants_hold());
            CHECK(lanes.invariants_hold());
            lanes.touch(device);
            CHECK(lane->touched());
            lanes.mark_touched();
            CHECK(!lane->touched());
            CHECK(lanes.marked() >= 1u || lanes.marking_failed());
            CHECK(slices.detach(3u, buffer));
            CHECK(buffer_holds(buffer, store->pointer()));
        } else {
            std::fprintf(stderr, "this DXVK binds no buffer to imported storage: the in-place path is not judged\n");
        }
        slices.forget_device(device);
        slices.shut_down();
    }
    buffer->Release();
    device->Release();
    wire.close_memory(memory);
    backend.shut_down();
}

TEST(d3d9_session_device, a_buffer_copied_from_a_slice_whose_memory_the_guest_released_is_never_copied_from_it_again)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice  *device11 = nullptr;
    av::D3d9HostDevice   *device9 = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!slice_host(apis, device11, device9, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports, source, 16u << 20u, 8u << 20u);
    const std::uint64_t memory = wire.open_memory(av::HostMemoryRequest(av::HostMemoryRequest::Kind::upload, 0u),
                                                  4096u);
    CHECK(memory != 0u);
    constexpr std::uint32_t vertices = 30u;
    constexpr std::uint32_t stride = 20u;
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateVertexBuffer9(wire, vertices, slice_bytes, slice_usage, fvf_xyzrhw_diffuse, pool_default));
    declare_screen_vertices(wire, declaration);
    CHECK(av_d3d9_BindBufferSlice9(wire, vertices, memory, 0u, slice_bytes));
    CHECK(av_d3d9_SetStreamSource9(wire, 0u, vertices, 0u, stride));
    CHECK(av_d3d9_DrawPrimitive9(wire, triangle_list, 0u, 1u));
    wire.close_memory(memory);
    CHECK(av_d3d9_DrawPrimitive9(wire, triangle_list, 0u, 1u));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);
    backend.shut_down();
}

TEST(d3d9_session_device, a_buffer_destroyed_while_its_device_still_streams_from_it_no_longer_draws_from_its_slice)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice  *device11 = nullptr;
    av::D3d9HostDevice   *device9 = nullptr;
    av::HostMemorySource *source = nullptr;
    if (!slice_host(apis, device11, device9, source)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports, source, 16u << 20u, 8u << 20u);
    const std::uint64_t memory = wire.open_memory(av::HostMemoryRequest(av::HostMemoryRequest::Kind::upload, 0u),
                                                  4096u);
    const av::SourceMemory *const store = rig.imports.named(memory);
    CHECK(store != nullptr);
    constexpr std::uint32_t vertices = 30u;
    constexpr std::uint32_t stride = 20u;
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    std::uint32_t supported = 0u;
    CHECK(av_d3d9_QueryDeviceSlices9(wire, &supported));
    if (supported != static_cast<std::uint32_t>(av::BufferSliceSupport::direct3d9)) {
        std::fprintf(stderr, "this DXVK binds no buffer to imported storage: the in-place path is not judged\n");
        wire.close_memory(memory);
        backend.shut_down();
        return;
    }
    IDirect3DDevice9 *const host = av::D3d9SessionProbe::device(av::D3dBackendProbe::d3d9(backend));
    CHECK(host != nullptr);
    const auto streams_from_slice = [host, store]() {
        IDirect3DVertexBuffer9 *bound = nullptr;
        UINT                    offset = 0u;
        UINT                    step = 0u;
        if (FAILED(host->GetStreamSource(0u, &bound, &offset, &step)) || bound == nullptr) return false;
        void      *mapped = nullptr;
        const bool locked = SUCCEEDED(bound->Lock(0u, 0u, &mapped, D3DLOCK_NOOVERWRITE)) && mapped != nullptr;
        const auto *const at = static_cast<const std::uint8_t *>(mapped);
        const bool inside = locked && at >= store->pointer() && at < store->pointer() + store->size();
        if (locked) bound->Unlock();
        bound->Release();
        return inside;
    };
    CHECK(av_d3d9_CreateVertexBuffer9(wire, vertices, slice_bytes, slice_usage, fvf_xyzrhw_diffuse, pool_default));
    CHECK(av_d3d9_BindBufferSlice9(wire, vertices, memory, 0u, slice_bytes));
    CHECK(av_d3d9_SetStreamSource9(wire, 0u, vertices, 0u, stride));
    CHECK(streams_from_slice());
    CHECK(av_d3d9_Destroy9(wire, vertices));
    CHECK(!streams_from_slice());
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);
    wire.close_memory(memory);
    backend.shut_down();
}

namespace {

constexpr std::uint32_t fvf_xyzrhw_diffuse_tex1 = 0x004u | 0x040u | 0x100u;
constexpr std::uint32_t fvf_xyzrhw_diffuse_tex2 = 0x004u | 0x040u | 0x200u;
constexpr std::uint32_t render_state_wrap0 = 128u;
constexpr std::uint32_t sampler_address_u = 1u;
constexpr std::uint32_t sampler_address_v = 2u;
constexpr std::uint32_t sampler_mag_filter = 5u;
constexpr std::uint32_t sampler_min_filter = 6u;
constexpr std::uint32_t texf_point = 1u;
constexpr std::uint32_t texf_linear = 2u;
constexpr std::uint32_t triangle_strip = 5u;
constexpr std::uint32_t ring_offset = 256u;
constexpr std::uint32_t taddress_wrap = 1u;
constexpr std::uint32_t stage_texcoord_index = 11u;
constexpr std::uint32_t wrap_coord_0 = 1u;
constexpr std::uint32_t wrap_coord_1 = 2u;
constexpr std::uint32_t texels = 8u;
constexpr std::uint32_t decl_float2 = 1u;
constexpr std::uint32_t usage_texcoord = 5u;
constexpr std::uint32_t usage_positiont = 9u;

constexpr std::uint32_t runtime_texture_ps_t0[] = {
    0xffff0200u, 0x0002fffeu, 0x54584554u, 0x00464624u, 0x0200001fu, 0x80000000u, 0x900f0000u, 0x0200001fu,
    0x80000000u, 0xb00f0000u, 0x0200001fu, 0x90000000u, 0xa00f0800u, 0x03000042u, 0x802f0001u, 0xb0e40000u,
    0xa0e40800u, 0x03000005u, 0x80370005u, 0x80e40001u, 0x90e40000u, 0x02000001u, 0x80380005u, 0x80e40001u,
    0x02000001u, 0x802f0001u, 0x80e40005u, 0x02000001u, 0x802f0800u, 0x80e40001u, 0x0000ffffu};
constexpr std::uint32_t texture_ps_t1[] = {
    0xffff0200u, 0x0200001fu, 0x80000000u, 0x900f0000u, 0x0200001fu, 0x80000000u, 0xb00f0001u, 0x0200001fu,
    0x90000000u, 0xa00f0800u, 0x03000042u, 0x802f0001u, 0xb0e40001u, 0xa0e40800u, 0x03000005u, 0x80370005u,
    0x80e40001u, 0x90e40000u, 0x02000001u, 0x80380005u, 0x80e40001u, 0x02000001u, 0x802f0800u, 0x80e40005u,
    0x0000ffffu};
constexpr std::uint32_t texcoord_vs[] = {
    0xfffe0200u, 0x0200001fu, 0x80000000u, 0x900f0000u, 0x0200001fu, 0x8000000au, 0x900f0001u, 0x0200001fu,
    0x80000005u, 0x900f0002u, 0x0200001fu, 0x80010005u, 0x900f0003u, 0x02000001u, 0xc00f0000u, 0x90e40000u,
    0x02000001u, 0xd00f0000u, 0x90e40001u, 0x02000001u, 0xe00f0000u, 0x90e40002u, 0x02000001u, 0xe00f0001u,
    0x90e40003u, 0x0000ffffu};

struct WrapVertex {
    float         x, y, z, rhw;
    std::uint32_t color;
    float         u0, v0, u1, v1;
};

std::uint32_t texel_color(std::uint32_t index) { return 0xff000000u | (index * 32u + 16u) << 16 | (255u - index * 32u) << 8 | index * 8u; }

struct WrapDraw {
    bool          along_u;
    bool          second_set;
    std::uint32_t wrap_state;
    std::uint32_t wrap_value;
    bool          expect_wrapped;
};

enum class WrapPath : std::uint8_t { list_point, strip_linear_at_offset, runtime_pixel_shader, vertex_and_pixel_shader };

void draw_wrapped(av::D3dLoopback &wire, const WrapDraw &draw, WrapPath path)
{
    const bool          strip = path != WrapPath::list_point;
    const bool          runtime_shader = path == WrapPath::runtime_pixel_shader;
    const bool          programmable_vs = path == WrapPath::vertex_and_pixel_shader;
    const std::uint32_t filter = strip ? texf_linear : texf_point;
    CHECK(av_d3d9_CreateTexture9(wire, texture, 1u, texels, texels, 1u, 1u, 0u, format_a8r8g8b8, pool_managed));
    std::uint32_t image[texels * texels];
    for (std::uint32_t y = 0u; y < texels; y++)
        for (std::uint32_t x = 0u; x < texels; x++) image[y * texels + x] = texel_color(draw.along_u ? x : y);
    CHECK(av_d3d9_WriteTexture9(wire, texture, 0u, Box{0u, 0u, 0u, texels, texels, 1u}, texels * 4u, 0u, 0u,
                                reinterpret_cast<const std::uint8_t *>(image), sizeof(image)));
    CHECK(av_d3d9_SetTexture9(wire, 0u, texture));
    const std::uint32_t samplers[] = {0u, sampler_min_filter, filter, 0u, sampler_mag_filter, filter,
                                      0u, sampler_address_u, taddress_wrap, 0u, sampler_address_v, taddress_wrap};
    CHECK(av_d3d9_SetSamplerStates9(wire, 12u, samplers));
    if (draw.second_set && !programmable_vs) {
        const std::uint32_t stage[] = {0u, stage_texcoord_index, 1u};
        CHECK(av_d3d9_SetTextureStageStates9(wire, 3u, stage));
    }
    const std::uint32_t states[] = {draw.wrap_state, draw.wrap_value};
    CHECK(av_d3d9_SetRenderStates9(wire, 2u, states));

    const float edge = static_cast<float>(size);
    const float a = draw.along_u ? 0.9f : 0.5f, b = draw.along_u ? 0.1f : 0.5f;
    const float va = draw.along_u ? 0.5f : 0.9f, vb = draw.along_u ? 0.5f : 0.1f;
    const float z = draw.second_set ? 0.0f : 1.0f;
    const float half = edge / 2.0f;
    const auto  vertex = [&](float x, float y, float u, float v) {
        if (programmable_vs) return WrapVertex{x / half - 1.0f, 1.0f - y / half, 0.5f, 1.0f, 0xffffffffu, u * z, v * z, u, v};
        return WrapVertex{x, y, 0.5f, 1.0f, 0xffffffffu, u * z, v * z, u, v};
    };
    const WrapVertex quad[6] = {vertex(0.0f, 0.0f, a, va),  vertex(edge, 0.0f, b, va),  vertex(0.0f, edge, a, vb),
                                vertex(edge, 0.0f, b, va), vertex(edge, edge, b, vb), vertex(0.0f, edge, a, vb)};
    const WrapVertex band[4] = {vertex(0.0f, 0.0f, a, va), vertex(edge, 0.0f, b, va), vertex(0.0f, edge, a, vb),
                                vertex(edge, edge, b, vb)};
    const std::uint32_t offset = strip ? ring_offset : 0u;
    const std::uint32_t bytes = strip ? static_cast<std::uint32_t>(sizeof(band)) : static_cast<std::uint32_t>(sizeof(quad));
    CHECK(av_d3d9_CreateVertexBuffer9(wire, vertices, offset + bytes, usage_write_only,
                                      draw.second_set ? fvf_xyzrhw_diffuse_tex2 : fvf_xyzrhw_diffuse_tex1,
                                      pool_managed));
    CHECK(av_d3d9_WriteBuffer9(wire, vertices, offset, 0u,
                               reinterpret_cast<const std::uint8_t *>(strip ? static_cast<const void *>(band)
                                                                            : static_cast<const void *>(quad)),
                               bytes));
    const VertexElement elements[4] = {{0u, 0u, decl_float4, 0u, programmable_vs ? usage_position : usage_positiont, 0u},
                                       {0u, 16u, decl_d3dcolor, 0u, usage_color, 0u},
                                       {0u, 20u, decl_float2, 0u, usage_texcoord, 0u},
                                       {0u, 28u, decl_float2, 0u, usage_texcoord, 1u}};
    CHECK(av_d3d9_CreateVertexDeclaration9(wire, declaration, draw.second_set || programmable_vs || runtime_shader ? 4u : 3u,
                                           elements));
    CHECK(av_d3d9_SetVertexDeclaration9(wire, declaration));
    if (runtime_shader || programmable_vs) {
        const bool          reads_t1 = programmable_vs && draw.second_set;
        const std::uint32_t *const code = reads_t1 ? texture_ps_t1 : runtime_texture_ps_t0;
        const std::uint64_t code_size = reads_t1 ? sizeof(texture_ps_t1) : sizeof(runtime_texture_ps_t0);
        CHECK(av_d3d9_CreatePixelShader9(wire, pixel_shader, reinterpret_cast<const std::uint8_t *>(code), code_size));
        CHECK(av_d3d9_SetPixelShader9(wire, pixel_shader));
        if (programmable_vs) {
            CHECK(av_d3d9_CreateVertexShader9(wire, vertex_shader, reinterpret_cast<const std::uint8_t *>(texcoord_vs),
                                              sizeof(texcoord_vs)));
            CHECK(av_d3d9_SetVertexShader9(wire, vertex_shader));
        }
    }
    CHECK(av_d3d9_SetStreamSource9(wire, 0u, vertices, offset, sizeof(WrapVertex)));
    CHECK(av_d3d9_DrawPrimitive9(wire, strip ? triangle_strip : triangle_list, 0u, 2u));
}

std::uint32_t red_of(std::uint32_t color) { return (color >> 16) & 0xffu; }

std::uint32_t filtered_red(float coordinate)
{
    const float    texel = coordinate * static_cast<float>(texels) - 0.5f;
    const float    lower = std::floor(texel);
    const float    weight = texel - lower;
    const auto     wrap = [](float index) {
        const auto whole = static_cast<std::int32_t>(index);
        return static_cast<std::uint32_t>(((whole % static_cast<std::int32_t>(texels)) + static_cast<std::int32_t>(texels)) %
                                          static_cast<std::int32_t>(texels));
    };
    const float low = static_cast<float>(red_of(texel_color(wrap(lower))));
    const float high = static_cast<float>(red_of(texel_color(wrap(lower + 1.0f))));
    return static_cast<std::uint32_t>(low + (high - low) * weight + 0.5f);
}

float interpolated(float from, float to, std::uint32_t pixel, bool wrapped)
{
    const float span = wrapped && std::fabs(to - from) > 0.5f ? to - from + (to < from ? 1.0f : -1.0f) : to - from;
    return from + span * (static_cast<float>(pixel) + 0.5f) / static_cast<float>(size);
}

std::uint32_t wrapped_texel(const Pixels &pixels, bool along_u, std::uint32_t along)
{
    return along_u ? pixels.at(along, size / 2u) : pixels.at(size / 2u, along);
}

void check_wrap(const WrapDraw &draw, WrapPath path = WrapPath::list_point, const char *withheld = nullptr)
{
    if (withheld != nullptr) setenv("AV_TEST_HOST_WITHOUT", withheld, 1);
    struct Restore {
        ~Restore() { unsetenv("AV_TEST_HOST_WITHOUT"); }
    } restore;
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice    *device11 = nullptr;
    av::D3d9HostDevice     *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    make_target(wire);
    draw_wrapped(wire, draw, path);

    Pixels pixels;
    CHECK(read(wire, draw_target, pixels));
    CHECK_EQ(pixels.hresult, 0u);
    const bool wrapped = draw.expect_wrapped;
    if (path == WrapPath::list_point) {
        CHECK_EQ(wrapped_texel(pixels, draw.along_u, 10u), texel_color(wrapped ? 7u : 6u));
        CHECK_EQ(wrapped_texel(pixels, draw.along_u, 54u), texel_color(wrapped ? 0u : 1u));
    } else {
        for (const std::uint32_t along : {10u, 54u}) {
            const std::uint32_t found = red_of(wrapped_texel(pixels, draw.along_u, along));
            const std::uint32_t expected = filtered_red(interpolated(0.9f, 0.1f, along, wrapped));
            CHECK(found + 4u >= expected && found <= expected + 4u);
            if (found + 4u < expected || found > expected + 4u)
                std::fprintf(stderr, "at %u red %u, expected %u\n", along, found, expected);
        }
    }
    CHECK_EQ(wire.refused(), 0u);
}

}

TEST(d3d9_session_device, a_wrapped_coordinate_takes_the_short_way_round_the_texture)
{
    check_wrap({true, false, render_state_wrap0, wrap_coord_0, true});
}

TEST(d3d9_session_device, a_wrapped_second_coordinate_takes_the_short_way_round_the_texture)
{
    check_wrap({false, false, render_state_wrap0, wrap_coord_1, true});
}

TEST(d3d9_session_device, a_wrap_of_another_set_leaves_the_interpolation_alone)
{
    check_wrap({true, false, render_state_wrap0 + 3u, wrap_coord_0, false});
}

TEST(d3d9_session_device, a_wrap_names_the_texture_coordinate_set_not_the_stage)
{
    check_wrap({true, true, render_state_wrap0 + 1u, wrap_coord_0, true});
}

TEST(d3d9_session_device, without_a_wrap_the_coordinate_runs_straight_across)
{
    check_wrap({true, false, render_state_wrap0, 0u, false});
}

TEST(d3d9_session_device, a_wrapped_coordinate_of_a_filtered_strip_drawn_from_a_ring_offset_takes_the_short_way_round)
{
    check_wrap({true, false, render_state_wrap0, wrap_coord_0, true}, WrapPath::strip_linear_at_offset);
    check_wrap({false, false, render_state_wrap0, wrap_coord_1, true}, WrapPath::strip_linear_at_offset);
    check_wrap({true, true, render_state_wrap0 + 1u, wrap_coord_0, true}, WrapPath::strip_linear_at_offset);
    check_wrap({true, false, render_state_wrap0, 0u, false}, WrapPath::strip_linear_at_offset);
}

TEST(d3d9_session_device, a_wrapped_coordinate_read_by_the_runtimes_texturing_pixel_shader_takes_the_short_way_round)
{
    for (const char *const withheld : {static_cast<const char *>(nullptr), "fragmentShaderBarycentric"}) {
        check_wrap({true, false, render_state_wrap0, wrap_coord_0, true}, WrapPath::runtime_pixel_shader, withheld);
        check_wrap({false, false, render_state_wrap0, wrap_coord_1, true}, WrapPath::runtime_pixel_shader, withheld);
        check_wrap({true, true, render_state_wrap0 + 1u, wrap_coord_0, true}, WrapPath::runtime_pixel_shader, withheld);
        check_wrap({true, false, render_state_wrap0 + 3u, wrap_coord_0, false}, WrapPath::runtime_pixel_shader, withheld);
        check_wrap({true, false, render_state_wrap0, 0u, false}, WrapPath::runtime_pixel_shader, withheld);
    }
}

TEST(d3d9_session_device, a_wrapped_coordinate_a_vertex_shader_writes_takes_the_short_way_round_in_the_pixel_shader)
{
    for (const char *const withheld : {static_cast<const char *>(nullptr), "fragmentShaderBarycentric"}) {
        check_wrap({true, false, render_state_wrap0, wrap_coord_0, true}, WrapPath::vertex_and_pixel_shader, withheld);
        check_wrap({true, true, render_state_wrap0 + 1u, wrap_coord_0, true}, WrapPath::vertex_and_pixel_shader, withheld);
        check_wrap({true, false, render_state_wrap0, 0u, false}, WrapPath::vertex_and_pixel_shader, withheld);
    }
}

TEST(d3d9_session_device, a_host_without_fragment_shader_barycentrics_wraps_the_coordinate_the_same_way)
{
    const char *const without = "fragmentShaderBarycentric";
    check_wrap({true, false, render_state_wrap0, wrap_coord_0, true}, WrapPath::list_point, without);
    check_wrap({false, false, render_state_wrap0, wrap_coord_1, true}, WrapPath::list_point, without);
    check_wrap({true, false, render_state_wrap0 + 3u, wrap_coord_0, false}, WrapPath::list_point, without);
    check_wrap({true, true, render_state_wrap0 + 1u, wrap_coord_0, true}, WrapPath::list_point, without);
    check_wrap({true, false, render_state_wrap0, 0u, false}, WrapPath::list_point, without);
    check_wrap({true, false, render_state_wrap0, wrap_coord_0, true}, WrapPath::strip_linear_at_offset, without);
    check_wrap({false, false, render_state_wrap0, wrap_coord_1, true}, WrapPath::strip_linear_at_offset, without);
}


TEST(d3d9_session_device, a_device_made_from_the_initial_lease_alone_draws)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    const std::uint32_t index = gpu_of(apis, device9);
    if (apis.vram_ledger(index) == nullptr) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    const std::uint64_t target_bytes =
        av::ResourceFootprint(format_a8r8g8b8, size, size, 1u, 1u, 1u, 0u).bytes();
    av::LeaseRig lease(apis.vram_ledger(index), apis.host_ram_ledger(),
                       av::ResourceFootprint::direct3d9_device_bytes + target_bytes,
                       av::LeaseRecord::direct3d_initial_bytes);
    backend.lease_from(&lease.host());
    const std::uint64_t before = lease.in_use();
    CHECK_EQ(lease.room(), target_bytes);
    CHECK(lease.admit(av::ResourceFootprint::direct3d9_device_bytes));
    CHECK_EQ(lease.guest().extensions(), 0u);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    std::fprintf(stderr, "d3d9 lease: the device took %llu bytes of video memory\n",
                 static_cast<unsigned long long>(lease.in_use() - before));
    CHECK(lease.admit(target_bytes));
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));
    Pixels pixels;
    CHECK(read(wire, target, pixels));
    CHECK_EQ(pixels.hresult, 0u);
    CHECK_EQ(pixels.at(size / 2u, size / 2u), red);
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK(av_d3d9_Destroy9(wire, target));
    lease.credit(target_bytes);
    CHECK(av_d3d9_Destroy9(wire, device));
    lease.credit(av::ResourceFootprint::direct3d9_device_bytes);
    CHECK_EQ(lease.guest().left(av::LeaseRecord::Kind::device), lease.host().idle(av::LeaseRecord::Kind::device));
    backend.shut_down();
}

TEST(d3d9_session_device, textures_past_the_leased_room_are_refused_up_front_and_the_device_keeps_drawing)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    const std::uint32_t index = gpu_of(apis, device9);
    if (apis.vram_ledger(index) == nullptr) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    constexpr std::uint64_t room = std::uint64_t{96} << 20u;
    av::LeaseRig lease(apis.vram_ledger(index), apis.host_ram_ledger(), room);
    backend.lease_from(&lease.host());
    std::uint32_t hresult = 1u;
    CHECK(lease.admit(av::ResourceFootprint::direct3d9_device_bytes));
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    const std::uint64_t target_bytes =
        av::ResourceFootprint(format_a8r8g8b8, size, size, 1u, 1u, 1u, 0u).bytes();
    CHECK(lease.admit(target_bytes));
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));

    constexpr std::uint32_t edge = 1024u;
    constexpr std::uint32_t usage_render_target = 0x1u;
    const std::uint64_t each = av::ResourceFootprint(format_a8r8g8b8, edge, edge, 1u, 1u, 1u, 0u).bytes();
    CHECK_EQ(each, std::uint64_t{4} << 20u);
    CHECK_EQ(av::ResourceFootprint(format_a8r8g8b8, edge, edge, 1u, 1u, 0u, 0u).bytes(),
             std::uint64_t{86} << 16u);
    CHECK_EQ(av::ResourceFootprint(100u, 0u).bytes(), std::uint64_t{64} << 10u);
    const std::uint64_t before = lease.in_use();
    constexpr std::uint32_t first = 100u;
    std::uint32_t made = 0u, refused = 0u;
    while (refused < 4u && made < 64u) {
        if (!lease.admit(each)) {
            refused++;
            continue;
        }
        CHECK(av_d3d9_CreateTexture9(wire, first + made, 1u, edge, edge, 1u, 1u, usage_render_target, format_a8r8g8b8, 0u));
        made++;
    }
    CHECK_EQ(refused, 4u);
    CHECK(made >= 8u);
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    std::fprintf(stderr, "d3d9 lease: %u textures, %llu bytes estimated, %llu bytes the host runtime took\n", made,
                 static_cast<unsigned long long>(each * made),
                 static_cast<unsigned long long>(lease.in_use() - before));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));
    Pixels pixels;
    CHECK(read(wire, target, pixels));
    CHECK_EQ(pixels.hresult, 0u);
    CHECK_EQ(pixels.at(size / 2u, size / 2u), red);

    const std::uint32_t freed = made / 2u;
    for (std::uint32_t at = 0u; at < freed; at++) {
        CHECK(av_d3d9_Destroy9(wire, first + at));
        lease.credit(each);
    }
    for (std::uint32_t at = 0u; at < freed; at++) {
        CHECK(lease.admit(each));
        CHECK(av_d3d9_CreateTexture9(wire, first + made + at, 1u, edge, edge, 1u, 1u, usage_render_target,
                                     format_a8r8g8b8, 0u));
    }
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, blue, 1.0f, 0u));
    Pixels again;
    CHECK(read(wire, target, again));
    CHECK_EQ(again.hresult, 0u);
    CHECK_EQ(again.at(size / 2u, size / 2u), blue);
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK_EQ(wire.refused(), 0u);
    CHECK_EQ(lease.guest().left(av::LeaseRecord::Kind::device), lease.host().idle(av::LeaseRecord::Kind::device));
    backend.shut_down();
}

TEST(d3d9_session_device, a_device_the_host_has_no_room_for_is_refused_and_the_session_runs_on)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    const std::uint32_t index = gpu_of(apis, device9);
    if (apis.vram_ledger(index) == nullptr) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 0u;
    const std::uint32_t accounts = apis.vram_gate().live();
    {
        av::LeaseRig lease(apis.vram_ledger(index), apis.host_ram_ledger(), 0u);
        backend.lease_from(&lease.host());
        CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
        CHECK(hresult != 0u);
        backend.lease_from(nullptr);
    }
    CHECK_EQ(apis.vram_gate().live(), accounts);
    hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, other_device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(wire, other_target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, other_target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, blue, 1.0f, 0u));
    Pixels pixels;
    CHECK(read(wire, other_target, pixels));
    CHECK_EQ(pixels.at(size / 2u, size / 2u), blue);
    backend.shut_down();
}

TEST(d3d9_session_device, a_device_whose_command_thread_fails_is_lost_and_faults_its_session_alone)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    av::D3dBackend    failing(rig.log);
    av::D3dBackend    bystander(rig.log);
    av::SessionShares unshared_a, unshared_b;
    CHECK(failing.initialize(unshared_a, rig.imports, device11, nullptr, nullptr, device9));
    CHECK(bystander.initialize(unshared_b, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback failing_wire(failing, rig.imports);
    av::D3dLoopback bystander_wire(bystander, rig.imports);
    std::uint32_t hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(bystander_wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(bystander_wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    setenv("AV_TEST_HOST_FAIL_CS_CHUNK", "2", 1);
    hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(failing_wire, device, 0u, &hresult));
    unsetenv("AV_TEST_HOST_FAIL_CS_CHUNK");
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d9_CreateSurface9(failing_wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    Pixels synced;
    static_cast<void>(read(failing_wire, target, synced));
    CHECK_EQ(rig.sink.holding("a device's host Direct3D 9 device was lost; the session is faulted"), 1u);
    CHECK(failing.lost());

    CHECK(av_d3d9_SetRenderTarget9(bystander_wire, 0u, target, 0u));
    CHECK(av_d3d9_Clear9(bystander_wire, 0u, nullptr, clear_target, blue, 1.0f, 0u));
    Pixels pixels;
    CHECK(read(bystander_wire, target, pixels));
    CHECK_EQ(pixels.hresult, 0u);
    CHECK_EQ(pixels.at(size / 2u, size / 2u), blue);
    CHECK(!bystander.lost());
    failing.shut_down();
    bystander.shut_down();
}

TEST(d3d9_session_device, a_second_device_whose_create_extends_the_lease_leaves_the_first_drawing)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *device11 = nullptr;
    av::D3d9HostDevice  *device9 = nullptr;
    if (!host_devices(apis, device11, device9)) return;
    const std::uint32_t index = gpu_of(apis, device9);
    if (apis.vram_ledger(index) == nullptr) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device11, nullptr, nullptr, device9));
    av::D3dLoopback wire(backend, rig.imports);
    const std::uint64_t target_bytes = av::ResourceFootprint(format_a8r8g8b8, size, size, 1u, 1u, 1u, 0u).bytes();
    constexpr std::uint64_t room = std::uint64_t{96} << 20u;
    av::LeaseRig lease(apis.vram_ledger(index), apis.host_ram_ledger(), room, av::LeaseRecord::direct3d_initial_bytes);
    backend.lease_from(&lease.host());

    std::uint32_t hresult = 1u;
    CHECK(lease.admit(av::ResourceFootprint::direct3d9_device_bytes));
    CHECK(av_d3d9_CreateDevice9(wire, device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(lease.admit(target_bytes));
    CHECK(av_d3d9_CreateSurface9(wire, target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));

    const std::uint64_t extended = lease.guest().extensions();
    CHECK(av_d3d9_SelectDevice9(wire, other_device));
    CHECK(lease.admit(av::ResourceFootprint::direct3d9_device_bytes));
    CHECK(lease.guest().extensions() > extended);
    hresult = 1u;
    CHECK(av_d3d9_CreateDevice9(wire, other_device, 0u, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(lease.admit(target_bytes));
    CHECK(av_d3d9_CreateSurface9(wire, other_target, kind_render_target, size, size, format_a8r8g8b8, 0u, 0u, 0u));
    CHECK(av_d3d9_SetRenderTarget9(wire, 0u, other_target, 0u));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, blue, 1.0f, 0u));
    Pixels other;
    CHECK(read(wire, other_target, other));
    CHECK_EQ(other.hresult, 0u);
    CHECK_EQ(other.at(size / 2u, size / 2u), blue);

    CHECK(av_d3d9_SelectDevice9(wire, device));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    Pixels first;
    CHECK(read(wire, target, first));
    CHECK_EQ(first.hresult, 0u);
    CHECK_EQ(first.at(size / 2u, size / 2u), red);
    const Rect corner = {0, 0, 4, 4};
    CHECK(av_d3d9_Clear9(wire, 1u, &corner, clear_target, blue, 1.0f, 0u));
    CHECK(read(wire, target, first));
    CHECK_EQ(first.at(1u, 1u), blue);
    CHECK_EQ(first.at(size / 2u, size / 2u), red);
    CHECK_EQ(wire.refused(), 0u);

    constexpr std::uint32_t never_made = 43u;
    CHECK(av_d3d9_SelectDevice9(wire, never_made));
    CHECK(av_d3d9_Clear9(wire, 0u, nullptr, clear_target, red, 1.0f, 0u));
    CHECK(av_d3d9_SelectDevice9(wire, other_device));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    CHECK(read(wire, other_target, other));
    CHECK_EQ(other.at(size / 2u, size / 2u), blue);
    CHECK_EQ(rig.sink.holding("SelectDevice9 refused; device 43 is removed"), 1u);
    CHECK_EQ(rig.sink.holding("device 1 is removed"), 0u);

    CHECK(av_d3d9_Destroy9(wire, other_target));
    lease.credit(target_bytes);
    CHECK(av_d3d9_Destroy9(wire, other_device));
    lease.credit(av::ResourceFootprint::direct3d9_device_bytes);
    CHECK(av_d3d9_SelectDevice9(wire, device));
    CHECK(av_d3d9_Finish9(wire, &hresult));
    CHECK_EQ(hresult, 0u);
    backend.shut_down();
}
