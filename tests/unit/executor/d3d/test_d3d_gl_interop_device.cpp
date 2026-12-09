#include "proto/d3d/resource_misc.hpp"
#include "executor/sharing/host_shares.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/d3d/d3d_backend.hpp"
#include "executor/owned_fd.hpp"
#include "executor/opengl/opengl_backend.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/dxvk_vulkan_device.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "executor/shim/vulkan_device_table.hpp"
#include "proto/vulkan/exportable_image_info.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/executor/host_gl_answers.hpp"
#include "executor/sharing/shared_image_shape.hpp"
#include "executor/sharing/shared_payload.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/d3d/d3d_dispatch_client.h"
#include "proto/generated/opengl/gl_protocol_ids.h"
#include "proto/wire/wire_arena.hpp"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/types.h>
#include <unistd.h>

namespace av {
struct OpenGlBackendProbe {
    static const glproto::RealGl &gl(OpenGlBackend &backend)
    {
        CHECK(backend.context_.make_current());
        return backend.gl_;
    }
};

}

namespace {

using namespace av::d3dproto;

constexpr std::uint32_t size = 64u;
constexpr std::uint32_t format_r8g8b8a8 = 28u;
constexpr std::uint32_t drm_format_abgr8888 = 0x34324241u;
constexpr std::uint32_t bind_shader_resource = 0x8u;
constexpr std::uint32_t bind_render_target = 0x20u;
constexpr std::uint32_t misc_rows = av::ResourceMisc::shared_bit | av::ResourceMisc::rows_bit;
constexpr std::uint32_t misc_laid_out_by_the_host = av::ResourceMisc::shared_bit;
constexpr std::uint64_t key = 0x5100000000000031ull;
constexpr std::uint64_t drm_format_mod_linear = 0u;
constexpr std::uint32_t most_tilings = 16u;
constexpr std::uint32_t texels = size * size;
constexpr std::uint32_t domain = 1u;
constexpr unsigned gl_texture_2d = 0x0DE1;
constexpr unsigned gl_rgba8 = 0x8058;
constexpr unsigned gl_rgba = 0x1908;
constexpr unsigned gl_unsigned_byte = 0x1401;
constexpr unsigned gl_texture_tiling = 0x9580;
constexpr unsigned gl_linear_tiling = 0x9585;

// As the guest's glTextureStorageMem2DEXT reaches the backend: through the decoder and its hook, which puts the
// texture over the share's image where the host GL took one and over its memory object otherwise.
bool storage_over(av::OpenGlBackend &opengl, unsigned texture, std::uint64_t memory)
{
    std::uint8_t   frame[64];
    av::WireWriter call(frame, sizeof frame);
    const std::uint64_t arguments[] = {texture, 1u, gl_rgba8, size, size, memory, 0u};
    for (const std::uint64_t value : arguments) call.write_varint(value);
    std::uint8_t   block[4096];
    av::WireArena  arena(block, sizeof block);
    std::uint8_t   reply[16] = {};
    av::WireReader payload(frame, call.offset());
    av::WireWriter answer(reply, sizeof reply);
    return opengl.run(av::glproto::kCmd_glTextureStorageMem2DEXT, payload, answer, arena);
}

}

namespace {

std::uint8_t written_by_gl(std::uint32_t at, std::uint32_t channel)
{
    const std::uint8_t bytes[4] = {static_cast<std::uint8_t>(at % size), static_cast<std::uint8_t>(at / size),
                                   static_cast<std::uint8_t>(at * 7u), 0xffu};
    return bytes[channel];
}

std::uint8_t written_by_direct3d(std::uint32_t at, std::uint32_t channel)
{
    return static_cast<std::uint8_t>(at * 13u + channel * 61u + 5u);
}

// Whether the GL of the share's GPU can read a texture the host laid out, from the drivers' own answers: one of the
// layouts DXVK makes such a texture in is one the GL takes as a 2D texture, or DXVK makes it as rows the GL takes.
bool readable_by_the_gl(av::D3d11HostDevice &device11, const av::HostGlAnswers &answers)
{
    const av::ExportableImageInfo rows(size, size, 1u, 1u, 1u, format_r8g8b8a8, bind_shader_resource | bind_render_target);
    std::uint64_t       tilings[most_tilings] = {};
    const std::uint32_t count = device11.vulkan().table().tiled_modifiers(rows.info(), tilings, most_tilings);
    if (count == 0u) return answers.takes(drm_format_abgr8888, drm_format_mod_linear);
    for (std::uint32_t at = 0u; at < count; at++)
        if (answers.takes(drm_format_abgr8888, tilings[at])) return true;
    return false;
}

}

// Both ways, byte for byte: what the GL writes Direct3D reads, and what Direct3D writes the GL reads, for a texture the
// guest asked for as rows and for one laid out by the host. The second is laid out in a layout DXVK and the GPU's GL
// have in common; the GL opens a share only in a layout it takes as a 2D texture.
TEST(d3d_gl_interop_device, a_shared_texture_reads_back_through_direct3d_as_opengl_wrote_it_and_the_other_way)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    apis.open();
    std::uint32_t gpu = apis.gpu_count();
    for (std::uint32_t index = 0u; index < apis.gpu_count() && gpu == apis.gpu_count(); index++)
        if (apis.d3d11_device(index) != nullptr && apis.gl_display(index) != nullptr) gpu = index;
    if (gpu == apis.gpu_count()) {
        std::fprintf(stderr, "no GPU here runs both DXVK and OpenGL: nothing judged\n");
        return;
    }
    av::HostShares *const shares = apis.shares(gpu);
    av::D3dBackend direct3d(rig.log);
    av::SessionShares d3d_session;
    d3d_session.bind(*shares, domain, direct3d);
    CHECK(direct3d.initialize(d3d_session, rig.imports, apis.d3d11_device(gpu)));
    av::D3dLoopback wire(direct3d, rig.imports);
    std::uint32_t hresult = 1u, level = 0u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    av::OpenGlBackend opengl(rig.log.opengl());
    CHECK(opengl.initialize(apis.gl_display(gpu), nullptr, nullptr));
    av::SessionShares gl_session;
    gl_session.bind(*shares, domain, opengl);
    static_cast<void>(av::OpenGlBackendProbe::gl(opengl));
    const av::HostGlAnswers answers;
    const bool              laid_out_readable = readable_by_the_gl(*apis.d3d11_device(gpu), answers);

    const std::uint32_t layouts[] = {misc_rows, misc_laid_out_by_the_host};
    for (std::uint32_t round = 0u; round < 2u; round++) {
        const std::uint32_t resource = round + 1u;
        const std::uint64_t shared_key = key + round;
        const bool          rows = layouts[round] == misc_rows;
        ResourceDesc        shared = {};
        shared.dimension = 3u;
        shared.width = size;
        shared.height = size;
        shared.depth_or_array = 1u;
        shared.mip_levels = 1u;
        shared.format = format_r8g8b8a8;
        shared.sample_count = 1u;
        shared.bind_flags = bind_shader_resource | bind_render_target;
        shared.misc_flags = layouts[round];
        CHECK(av_d3d_CreateResource(wire, resource, shared, shared_key, 0u, 0u));
        AvExportedImage laid = {};
        CHECK(apis.d3d11_device(gpu)->export_surface(domain, shared_key, 0u, laid));
        if (laid.fd >= 0) close(laid.fd);
        av::SharedPayload descriptor;
        CHECK(direct3d.export_object(AV_SHARED_MEMORY, resource, descriptor));
        CHECK_EQ(descriptor.handle_kind(), std::uint32_t{AV_SHARED_HANDLE_DMA_BUF});
        CHECK(descriptor.dma_buf() >= 0);
        const off_t bytes = descriptor.held() ? lseek(descriptor.dma_buf(), 0, SEEK_END) : 0;
        CHECK(bytes > 0);
        CHECK(d3d_session.publish(shared_key, AV_SHARED_MEMORY, static_cast<std::uint64_t>(bytes), resource) ==
              av::Status::ok);
        static_cast<void>(av::OpenGlBackendProbe::gl(opengl));
        const bool takes = answers.takes(drm_format_abgr8888, laid.modifier) ||
                           (laid.modifier == drm_format_mod_linear &&
                            answers.takes_memory_object(descriptor.dma_buf(), static_cast<std::uint64_t>(bytes)));
        if (!rows) CHECK_EQ(takes, laid_out_readable);
        descriptor.drop();
        std::uint64_t memory = 0u;
        const bool    opened = gl_session.open(shared_key, AV_SHARED_MEMORY, static_cast<std::uint64_t>(bytes), 0u,
                                               memory) == av::Status::ok;
        CHECK_EQ(opened, takes);
        std::fprintf(stderr, "%s, modifier %016llx: the host GL %s it\n",
                     rows ? "a texture asked for as rows" : "a texture laid out by the host",
                     static_cast<unsigned long long>(laid.modifier), opened ? "opens" : "refuses");
        if (!opened) continue;

        const av::glproto::RealGl &gl = av::OpenGlBackendProbe::gl(opengl);
        unsigned texture = 0u;
        gl.glCreateTextures(gl_texture_2d, 1, &texture);
        gl.glTextureParameteri(texture, gl_texture_tiling, static_cast<int>(gl_linear_tiling));
        CHECK(storage_over(opengl, texture, memory));
        CHECK_EQ(gl.glGetError(), 0u);
        static std::uint8_t pattern[texels * 4u];
        for (std::uint32_t at = 0u; at < texels; at++)
            for (std::uint32_t channel = 0u; channel < 4u; channel++)
                pattern[at * 4u + channel] = written_by_gl(at, channel);
        gl.glTextureSubImage2D(texture, 0, 0, 0, size, size, gl_rgba, gl_unsigned_byte, pattern);
        gl.glFinish();
        CHECK_EQ(gl.glGetError(), 0u);

        static std::uint8_t pixels[texels * 4u];
        std::memset(pixels, 0, sizeof pixels);
        std::uint32_t row_pitch = 0u, depth_pitch = 0u;
        std::uint64_t read = 0u;
        CHECK(av_d3d_ReadSubresource(wire, resource, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels),
                                      &read));
        CHECK_EQ(hresult, 0u);
        CHECK_EQ(row_pitch, size * 4u);
        CHECK_EQ(std::memcmp(pixels, pattern, sizeof pixels), 0);

        for (std::uint32_t at = 0u; at < texels; at++)
            for (std::uint32_t channel = 0u; channel < 4u; channel++)
                pattern[at * 4u + channel] = written_by_direct3d(at, channel);
        const Box whole = {0u, 0u, 0u, size, size, 1u};
        CHECK(av_d3d_UpdateSubresource(wire, resource, 0u, 1u, whole, size * 4u, 0u, 0u, pattern, sizeof pattern));
        CHECK(av_d3d_ReadSubresource(wire, resource, 0u, &hresult, &row_pitch, &depth_pitch, pixels, sizeof(pixels),
                                      &read));
        CHECK_EQ(std::memcmp(pixels, pattern, sizeof pixels), 0);
        static std::uint8_t seen[texels * 4u];
        std::memset(seen, 0, sizeof seen);
        const av::glproto::RealGl &again = av::OpenGlBackendProbe::gl(opengl);
        again.glGetTextureImage(texture, 0, gl_rgba, gl_unsigned_byte, sizeof seen, seen);
        CHECK_EQ(again.glGetError(), 0u);
        CHECK_EQ(std::memcmp(seen, pattern, sizeof seen), 0);
        again.glDeleteTextures(1, &texture);
        gl_session.close(shared_key, memory);
    }
    opengl.shut_down();
    direct3d.shut_down();
}
