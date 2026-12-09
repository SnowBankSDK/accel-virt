#include "proto/d3d/dxgi_format.hpp"
#include "proto/d3d/resource_misc.hpp"
#include "executor/d3d/d3d_backend.hpp"
#include "executor/owned_fd.hpp"
#include "executor/opencl/opencl_backend.hpp"
#include "executor/sharing/d3d_shares.hpp"
#include "executor/sharing/host_shares.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/sharing/shared_image_shape.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "executor/shim/opencl_device.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "executor/sharing/shared_payload.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/d3d/d3d_dispatch_client.h"

#include <CL/cl.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/types.h>
#include <unistd.h>

namespace {

using namespace av::d3dproto;

constexpr std::uint32_t size = 64u;
constexpr std::uint32_t format_b8g8r8a8 = 87u;
constexpr std::uint32_t format_r8g8b8a8_srgb = 29u;
constexpr std::uint32_t bind_shader_resource = 0x8u;
constexpr std::uint32_t bind_render_target = 0x20u;
constexpr std::uint32_t misc_shared = av::ResourceMisc::shared_bit | av::ResourceMisc::rows_bit;
constexpr std::uint64_t key = 0x5100000000000041ull;
constexpr std::uint32_t domain = 1u;

cl_context guest_context(av::OpenClBackend &backend, const av::OpenClDevice &device)
{
    cl_device_id          named = static_cast<cl_device_id>(device.device());
    cl_context_properties props[] = {CL_CONTEXT_PLATFORM,
                                     reinterpret_cast<cl_context_properties>(device.platform()), 0};
    cl_int                made = CL_SUCCESS;
    cl_context const      context = backend.on_clCreateContext(props, 1u, &named, &made);
    if (context != nullptr) backend.made(av::clproto::HandleKind::context, context);
    return context;
}

bool images_over_buffers(cl_device_id device)
{
    std::size_t length = 0u;
    if (::clGetDeviceInfo(device, CL_DEVICE_EXTENSIONS, 0u, nullptr, &length) != CL_SUCCESS || length == 0u)
        return false;
    static char names[16384];
    if (length > sizeof names ||
        ::clGetDeviceInfo(device, CL_DEVICE_EXTENSIONS, length, names, nullptr) != CL_SUCCESS)
        return false;
    return std::strstr(names, "cl_khr_image2d_from_buffer") != nullptr;
}

// The guest reads whether a shared object opens as a cl_mem off cl_khr_external_memory in the executor's answer; a host
// whose OpenCL imports nothing (NVIDIA's makes no context against the executor's EGL context and takes no dma-buf) has
// the name struck and the open refused.
bool names_external_memory(av::OpenClBackend &backend, cl_device_id device)
{
    static char names[16384];
    if (backend.on_clGetDeviceInfo(device, CL_DEVICE_EXTENSIONS, sizeof names, names, nullptr) != CL_SUCCESS) return false;
    constexpr char wanted[] = "cl_khr_external_memory";
    for (const char *at = std::strstr(names, wanted); at != nullptr; at = std::strstr(at + 1, wanted)) {
        const char after = at[sizeof wanted - 1u];
        if ((at == names || at[-1] == ' ') && (after == '\0' || after == ' ')) return true;
    }
    return false;
}

std::uint32_t texture_pitch(av::HostShares &shares, av::D3d11HostDevice &device)
{
    IUnknown *const held = av::D3dShares(shares).resource(domain, key);
    ID3D11Texture2D *texture = nullptr;
    if (held == nullptr || FAILED(held->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&texture)))) {
        if (held != nullptr) held->Release();
        return 0u;
    }
    av::SharedImageShape shape;
    device.lock(nullptr);
    const bool laid_out = device.exportable_shape(texture, shape);
    device.unlock();
    texture->Release();
    held->Release();
    return laid_out ? shape.pitch() : 0u;
}

void opened_by_opencl(std::uint32_t dxgi)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    apis.open();
    std::uint32_t gpu = apis.gpu_count();
    for (std::uint32_t index = 0u; index < apis.gpu_count() && gpu == apis.gpu_count(); index++)
        if (apis.d3d11_device(index) != nullptr && apis.gl_display(index) != nullptr &&
            apis.opencl_device(index) != nullptr)
            gpu = index;
    if (gpu == apis.gpu_count()) {
        std::fprintf(stderr, "no GPU here runs DXVK, OpenGL and OpenCL: nothing judged\n");
        return;
    }
    av::HostShares *const shares = apis.shares(gpu);
    av::D3dBackend        direct3d(rig.log);
    av::SessionShares     d3d_session;
    d3d_session.bind(*shares, domain, direct3d);
    CHECK(direct3d.initialize(d3d_session, rig.imports, apis.d3d11_device(gpu)));
    av::D3dLoopback wire(direct3d, rig.imports);
    std::uint32_t   hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    ResourceDesc shared = {};
    shared.dimension = 3u;
    shared.width = size;
    shared.height = size;
    shared.depth_or_array = 1u;
    shared.mip_levels = 1u;
    shared.format = dxgi;
    shared.sample_count = 1u;
    shared.bind_flags = bind_shader_resource | bind_render_target;
    shared.misc_flags = misc_shared;
    for (std::uint32_t earlier = 0u; earlier < 40u; earlier++) {
        ResourceDesc other = shared;
        other.width = 32u;
        other.height = 32u;
        other.mip_levels = 6u;
        other.depth_or_array = 3u;
        other.misc_flags = 0u;
        other.format = 28u;
        other.bind_flags = bind_shader_resource;
        CHECK(av_d3d_CreateResource(wire, 500u + earlier, other, 0u, 0u, 0u));
        CHECK(av_d3d_DestroyObject(wire, 500u + earlier));
    }
    CHECK(av_d3d_CreateResource(wire, 1u, shared, key, 0u, 0u));
    static std::uint8_t pattern[size * size * 4u];
    for (std::uint32_t at = 0u; at < size * size; at++) {
        pattern[at * 4u] = static_cast<std::uint8_t>(at % size);
        pattern[at * 4u + 1u] = static_cast<std::uint8_t>(at / size);
        pattern[at * 4u + 2u] = static_cast<std::uint8_t>(at * 7u);
        pattern[at * 4u + 3u] = 0xffu;
    }
    const Box whole = {0u, 0u, 0u, size, size, 1u};
    CHECK(av_d3d_UpdateSubresource(wire, 1u, 0u, 1u, whole, size * 4u, 0u, 0u, pattern, sizeof pattern));
    CHECK(av_d3d_Finish11(wire, &hresult));
    static std::uint8_t acquired[size * size * 4u];
    std::uint32_t       acquired_pitch = 0u, acquired_depth = 0u;
    std::uint64_t       acquired_bytes = 0u;
    CHECK(av_d3d_ReadSubresource(wire, 1u, 0u, &hresult, &acquired_pitch, &acquired_depth, acquired, sizeof acquired,
                                 &acquired_bytes));
    CHECK_EQ(hresult, 0u);
    av::SharedPayload descriptor;
    CHECK(direct3d.export_object(AV_SHARED_MEMORY, 1u, descriptor));
    const off_t bytes = descriptor.held() ? lseek(descriptor.dma_buf(), 0, SEEK_END) : 0;
    descriptor.drop();
    CHECK(bytes > 0);
    CHECK(d3d_session.publish(key, AV_SHARED_MEMORY, static_cast<std::uint64_t>(bytes), 1u) == av::Status::ok);

    av::OpenClBackend opencl(rig.log.opencl());
    av::ImportTable cl_imports(rig.heap);
    CHECK(opencl.initialize(apis.opencl_device(gpu), apis.gl_display(gpu), nullptr, cl_imports));
    cl_context const context = guest_context(opencl, *apis.opencl_device(gpu));
    CHECK(context != nullptr);
    av::SessionShares cl_session;
    cl_session.bind(*shares, domain, opencl);
    cl_device_id const device = static_cast<cl_device_id>(apis.opencl_device(gpu)->device());
    const bool         imports = names_external_memory(opencl, device);
    std::uint64_t      handle = 0u;
    const av::Status   opened = cl_session.open(key, AV_SHARED_MEMORY, static_cast<std::uint64_t>(bytes), 0u, handle);
    if (!imports) {
        CHECK_STATUS(opened, av::Status::not_supported);
        CHECK_EQ(handle, 0u);
        std::fprintf(stderr, "this host's OpenCL imports no shared object: the open is refused\n");
    } else {
        CHECK_STATUS(opened, av::Status::ok);
        cl_mem const       image = reinterpret_cast<cl_mem>(handle);
        const bool         as_image = images_over_buffers(device) && av::DxgiFormat(dxgi).cl_image_on_host();
        cl_mem_object_type type = 0u;
        CHECK_EQ(::clGetMemObjectInfo(image, CL_MEM_TYPE, sizeof type, &type, nullptr), CL_SUCCESS);
        CHECK_EQ(type, static_cast<cl_mem_object_type>(as_image ? CL_MEM_OBJECT_IMAGE2D : CL_MEM_OBJECT_BUFFER));

        cl_int                 made = CL_SUCCESS;
        cl_command_queue const queue = ::clCreateCommandQueueWithProperties(context, device, nullptr, &made);
        CHECK_EQ(made, CL_SUCCESS);
        static std::uint8_t read[size * size * 4u];
        const std::size_t   origin[3] = {0u, 0u, 0u};
        if (as_image) {
            cl_image_format format = {};
            CHECK_EQ(::clGetImageInfo(image, CL_IMAGE_FORMAT, sizeof format, &format, nullptr), CL_SUCCESS);
            CHECK_EQ(format.image_channel_order, static_cast<cl_channel_order>(av::DxgiFormat(shared.format).cl_order()));
            const std::size_t region[3] = {size, size, 1u};
            CHECK_EQ(::clEnqueueReadImage(queue, image, CL_TRUE, origin, region, size * 4u, 0u, read, 0u, nullptr,
                                          nullptr),
                     CL_SUCCESS);
        } else {
            const std::uint32_t pitch = texture_pitch(*shares, *apis.d3d11_device(gpu));
            CHECK(pitch >= size * 4u);
            const std::size_t region[3] = {size * 4u, size, 1u};
            CHECK_EQ(::clEnqueueReadBufferRect(queue, image, CL_TRUE, origin, origin, region, pitch, 0u, size * 4u, 0u,
                                               read, 0u, nullptr, nullptr),
                     CL_SUCCESS);
        }
        CHECK(std::memcmp(read, pattern, sizeof read) == 0);
        ::clReleaseCommandQueue(queue);
        cl_session.close(key, handle);
    }
    cl_session.end();
    opencl.shut_down();
    d3d_session.end();
    direct3d.shut_down();
    shares->release(domain, 0u);
}
}

TEST(d3d_cl_interop_device, a_shared_texture_opened_by_opencl_is_the_image_direct3d_wrote)
{ opened_by_opencl(format_b8g8r8a8); }

TEST(d3d_cl_interop_device, an_srgb_texture_opened_by_opencl_is_its_bytes_never_an_image)
{ CHECK(!av::DxgiFormat(format_r8g8b8a8_srgb).cl_image_on_host());
  opened_by_opencl(format_r8g8b8a8_srgb); }
