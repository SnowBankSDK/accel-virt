#include "executor/d3d/d3d_backend.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/shim/executor_context_work.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "fixtures/d3d/triangle_ps.hpp"
#include "fixtures/d3d/triangle_vs.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/d3d/d3d_dispatch_client.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {

using namespace av::d3dproto;

constexpr std::uint32_t format_b8g8r8a8 = 87u;
constexpr std::uint32_t bind_render_target = 0x20u;
constexpr std::uint32_t rtv_texture2d = 4u;
constexpr std::uint32_t bind_vertex = 0x1u;
constexpr std::uint32_t bind_constant = 0x4u;
constexpr std::uint32_t format_r32g32 = 16u;
constexpr std::uint32_t format_r32g32b32a32 = 2u;
constexpr std::uint32_t topology_triangles = 4u;
constexpr std::uint32_t stage_vertex = 0u, stage_pixel = 4u;
constexpr std::uint32_t query_occlusion_predicate = 5u;
constexpr std::uint32_t size = 16u;
constexpr std::uint32_t target = 1u, target_view = 2u, vertices = 3u, constants = 4u, vertex_shader = 5u,
                        pixel_shader = 6u, layout = 7u, predicate = 8u, canvas = 9u, canvas_view = 10u;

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

ID3D11Predicate *predication_of(ID3D11DeviceContext4 *context, BOOL &value)
{
    ID3D11Predicate *held = nullptr;
    value = FALSE;
    context->GetPredication(&held, &value);
    if (held != nullptr) held->Release();
    return held;
}

ID3D11Predicate *make_predicate(av::D3d11HostDevice &device)
{
    const D3D11_QUERY_DESC desc = {D3D11_QUERY_OCCLUSION_PREDICATE, 0u};
    ID3D11Predicate       *made = nullptr;
    CHECK(SUCCEEDED(device.device()->CreatePredicate(&desc, &made)));
    return made;
}

// A triangle drawn wholly outside the viewport's target passes no samples, so an occlusion predicate around its draw is
// false.
void aim_away(av::D3dLoopback &wire)
{
    const Vertex vertices_drawn[3] = {{-1.0f, -1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                      {-1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
                                      {0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f}};
    ResourceDesc buffer = {};
    buffer.dimension = 1u;
    buffer.width = sizeof(vertices_drawn);
    buffer.bind_flags = bind_vertex;
    CHECK(av_d3d_CreateResource(wire, vertices, buffer, 0u, 0u, 0u));
    CHECK(av_d3d_UpdateSubresource(wire, vertices, 0u, 0u, Box{}, 0u, 0u, 0u, vertices_drawn, sizeof(vertices_drawn)));
    const float tint[4] = {0.5f, 0.5f, 0.5f, 1.0f};
    buffer.width = sizeof(tint);
    buffer.bind_flags = bind_constant;
    CHECK(av_d3d_CreateResource(wire, constants, buffer, 0u, 0u, 0u));
    CHECK(av_d3d_UpdateSubresource(wire, constants, 0u, 0u, Box{}, 0u, 0u, 0u, tint, sizeof(tint)));
    CHECK(av_d3d_CreateShader(wire, vertex_shader, stage_vertex, triangle_vs::inputs_count, triangle_vs::inputs,
                              triangle_vs::outputs_count, triangle_vs::outputs, 0u, nullptr, 0u, nullptr, 0u, nullptr,
                              0xffffffffu, triangle_vs::tokens, sizeof(triangle_vs::tokens)));
    CHECK(av_d3d_CreateShader(wire, pixel_shader, stage_pixel, triangle_ps::inputs_count, triangle_ps::inputs,
                              triangle_ps::outputs_count, triangle_ps::outputs, 0u, nullptr, 0u, nullptr, 0u, nullptr,
                              0xffffffffu, triangle_ps::tokens, sizeof(triangle_ps::tokens)));
    const InputElement elements[2] = {{0u, 0u, format_r32g32, 0u, 0u, 0u}, {0u, 8u, format_r32g32b32a32, 0u, 0u, 1u}};
    CHECK(av_d3d_CreateInputLayout(wire, layout, 2u, elements));
    const std::uint32_t targets[1] = {canvas_view};
    CHECK(av_d3d_SetRenderTargets(wire, 1u, targets, 0u, 1u, 0u, nullptr));
    const Viewport away = {float(size) * 4.0f, 0.0f, float(size), float(size), 0.0f, 1.0f};
    CHECK(av_d3d_SetViewports(wire, 1u, &away));
    CHECK(av_d3d_SetInputLayout(wire, layout));
    const VertexBufferBinding binding = {vertices, sizeof(Vertex), 0u};
    CHECK(av_d3d_SetVertexBuffers(wire, 0u, 1u, &binding));
    CHECK(av_d3d_SetTopology(wire, topology_triangles));
    CHECK(av_d3d_SetShader(wire, stage_vertex, vertex_shader));
    CHECK(av_d3d_SetShader(wire, stage_pixel, pixel_shader));
    const ConstantBufferBinding bound = {constants, 0u, 0u};
    CHECK(av_d3d_SetConstantBuffers(wire, stage_pixel, 0u, 1u, &bound));
}

std::uint32_t read_texel(av::D3dLoopback &wire, std::uint32_t &hresult)
{
    static std::uint8_t pixels[size * size * 4u];
    std::uint32_t       row_pitch = 0u, depth_pitch = 0u;
    std::uint64_t       read = 0u;
    hresult = 1u;
    CHECK(av_d3d_ReadSubresource(wire, target, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels), &read));
    CHECK_EQ(read, std::uint64_t{size} * size * 4u);
    return static_cast<std::uint32_t>(pixels[0]) | static_cast<std::uint32_t>(pixels[1]) << 8u |
           static_cast<std::uint32_t>(pixels[2]) << 16u | static_cast<std::uint32_t>(pixels[3]) << 24u;
}

}

TEST(executor_context_work_device, the_guests_predicate_is_lifted_for_the_executors_work_and_given_back_after_it)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    ID3D11Predicate *const      set = make_predicate(*device);
    ID3D11DeviceContext4 *const context = device->context();
    BOOL                        value = FALSE;
    context->SetPredication(set, TRUE);
    {
        av::ExecutorContextWork work;
        work.begin(context);
        CHECK(predication_of(context, value) == nullptr);
        work.begin(context);
        work.end();
        CHECK(predication_of(context, value) == nullptr);
        work.end();
        CHECK(predication_of(context, value) == set);
        CHECK_EQ(value, TRUE);
        work.end();
        CHECK(predication_of(context, value) == set);
        work.begin(context);
        CHECK(predication_of(context, value) == nullptr);
    }
    CHECK(predication_of(context, value) == set);
    CHECK_EQ(value, TRUE);

    context->SetPredication(nullptr, FALSE);
    av::ExecutorContextWork unpredicated;
    unpredicated.begin(context);
    CHECK(predication_of(context, value) == nullptr);
    unpredicated.end();
    CHECK(predication_of(context, value) == nullptr);
    unpredicated.begin(nullptr);
    unpredicated.end();
    set->Release();
}

TEST(executor_context_work_device, a_lock_for_the_executors_own_work_lifts_the_predicate_and_gives_it_back_to_its_state)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    std::uint32_t                 level = 0u;
    ID3DDeviceContextState *const first = device->make_state(level);
    ID3DDeviceContextState *const second = device->make_state(level);
    CHECK(first != nullptr && second != nullptr);
    ID3D11Predicate *const set = make_predicate(*device);
    BOOL                   value = FALSE;
    device->lock(first);
    device->context()->SetPredication(set, TRUE);
    device->unlock();

    device->lock(nullptr);
    CHECK(predication_of(device->context(), value) == nullptr);
    device->unlock();
    device->lock(first);
    CHECK(predication_of(device->context(), value) == set);
    CHECK_EQ(value, TRUE);
    device->unlock();

    device->lock(nullptr);
    device->select(second);
    CHECK(predication_of(device->context(), value) == nullptr);
    device->select(first);
    CHECK(predication_of(device->context(), value) == set);
    device->unlock();
    device->lock(nullptr);
    device->select(first);
    CHECK(predication_of(device->context(), value) == set);
    device->unlock();
    device->lock(first);
    CHECK(predication_of(device->context(), value) == set);
    device->begin_own_work();
    CHECK(predication_of(device->context(), value) == nullptr);
    device->end_own_work();
    CHECK(predication_of(device->context(), value) == set);
    device->context()->SetPredication(nullptr, FALSE);
    device->unlock();
    device->forget_state(first);
    device->forget_state(second);
    first->Release();
    second->Release();
    set->Release();
}

TEST(executor_context_work_device, a_read_back_under_a_guest_predicate_that_skips_reads_the_real_bytes_and_keeps_the_predicate)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t   hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    ResourceDesc texture = {};
    texture.dimension = 3u;
    texture.width = size;
    texture.height = size;
    texture.depth_or_array = 1u;
    texture.mip_levels = 1u;
    texture.format = format_b8g8r8a8;
    texture.sample_count = 1u;
    texture.bind_flags = bind_render_target;
    CHECK(av_d3d_CreateResource(wire, target, texture, 0u, 0u, 0u));
    ViewDesc view = {};
    view.resource = target;
    view.format = format_b8g8r8a8;
    view.dimension = rtv_texture2d;
    CHECK(av_d3d_CreateRenderTargetView(wire, target_view, view));
    CHECK(av_d3d_ClearRenderTargetView(wire, target_view, Float4{{0.0f, 0.0f, 1.0f, 1.0f}}));
    CHECK(av_d3d_CreateResource(wire, canvas, texture, 0u, 0u, 0u));
    view.resource = canvas;
    CHECK(av_d3d_CreateRenderTargetView(wire, canvas_view, view));

    aim_away(wire);
    CHECK(av_d3d_CreateQuery(wire, predicate, query_occlusion_predicate, 0u));
    CHECK(av_d3d_BeginQuery(wire, predicate));
    CHECK(av_d3d_Draw(wire, 3u, 0u));
    CHECK(av_d3d_EndQuery(wire, predicate));
    CHECK(av_d3d_SetPredication(wire, predicate, 0u));
    CHECK(av_d3d_ClearRenderTargetView(wire, target_view, Float4{{0.0f, 1.0f, 0.0f, 1.0f}}));
    CHECK_EQ(read_texel(wire, hresult), 0xff0000ffu);
    CHECK_EQ(hresult, 0u);
    CHECK(av_d3d_ClearRenderTargetView(wire, target_view, Float4{{0.0f, 1.0f, 0.0f, 1.0f}}));
    CHECK_EQ(read_texel(wire, hresult), 0xff0000ffu);
    CHECK(av_d3d_SetPredication(wire, 0u, 0u));
    CHECK(av_d3d_ClearRenderTargetView(wire, target_view, Float4{{0.0f, 1.0f, 0.0f, 1.0f}}));
    CHECK_EQ(read_texel(wire, hresult), 0xff00ff00u);
    CHECK_EQ(wire.refused(), 0u);
    std::uint32_t removed = 1u;
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);
    backend.shut_down();
}
