#include "device/abi/av_executor.h"
#include "executor/d3d/d3d_backend.hpp"
#include "executor/owned_fd.hpp"
#include "executor/executor_root.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/gl_display.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/executor/host_gl_answers.hpp"
#include "harness/executor/mock_session_backend.hpp"
#include "harness/executor/root_under_test.hpp"
#include "executor/sharing/shared_payload.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/d3d/resource_misc.hpp"
#include "proto/generated/d3d/d3d_dispatch_client.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#define GL_GLES_PROTOTYPES 0
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <poll.h>
#include <unistd.h>

namespace {

using namespace av::d3dproto;

constexpr std::uint32_t largest_texels = 2560u * 1440u;
constexpr std::uint32_t format_b8g8r8a8 = 87u;
constexpr std::uint32_t dimension_texture2d = 3u;
constexpr std::uint32_t bind_shader_resource = 0x8u;
constexpr std::uint32_t bind_render_target = 0x20u;
constexpr std::uint32_t misc_shared = av::ResourceMisc::shared_bit;
constexpr std::uint32_t misc_shared_rows = av::ResourceMisc::shared_bit | av::ResourceMisc::rows_bit;
constexpr std::uint64_t drm_format_mod_linear = 0u;
constexpr std::uint64_t drm_format_mod_invalid = 0x00ffffffffffffffull;
constexpr std::uint64_t surface = 0x5100000000000077ull;
constexpr std::uint32_t drm_argb8888 = 0x34325241u;
constexpr std::uint32_t uuid_bytes = 16u;

ResourceDesc texture(std::uint32_t across, std::uint32_t down, std::uint32_t misc)
{
    ResourceDesc desc = {};
    desc.dimension = dimension_texture2d;
    desc.width = across;
    desc.height = down;
    desc.depth_or_array = 1u;
    desc.mip_levels = 1u;
    desc.format = format_b8g8r8a8;
    desc.sample_count = 1u;
    desc.bind_flags = bind_shader_resource | bind_render_target;
    desc.misc_flags = misc;
    return desc;
}

std::uint8_t pattern_byte(std::uint32_t texel, std::uint32_t across, std::uint32_t channel)
{
    switch (channel) {
    case 0u: return static_cast<std::uint8_t>(texel * 7u + texel / 251u);
    case 1u: return static_cast<std::uint8_t>(texel / across);
    case 2u: return static_cast<std::uint8_t>(texel % across);
    default: return 0xffu;
    }
}

double milliseconds_since(const timespec &start)
{
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<double>(now.tv_sec - start.tv_sec) * 1e3 + static_cast<double>(now.tv_nsec - start.tv_nsec) / 1e6;
}

class EglConsumer {
public:
    explicit EglConsumer(void *display)
        : display_(static_cast<EGLDisplay>(display)), context_(EGL_NO_CONTEXT),
          create_image_(reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"))),
          destroy_image_(reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"))),
          create_sync_(reinterpret_cast<PFNEGLCREATESYNCKHRPROC>(eglGetProcAddress("eglCreateSyncKHR"))),
          wait_sync_(reinterpret_cast<PFNEGLWAITSYNCKHRPROC>(eglGetProcAddress("eglWaitSyncKHR"))),
          destroy_sync_(reinterpret_cast<PFNEGLDESTROYSYNCKHRPROC>(eglGetProcAddress("eglDestroySyncKHR"))),
          target_(reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
              eglGetProcAddress("glEGLImageTargetTexture2DOES"))),
          gen_textures_(reinterpret_cast<PFNGLGENTEXTURESPROC>(eglGetProcAddress("glGenTextures"))),
          bind_texture_(reinterpret_cast<PFNGLBINDTEXTUREPROC>(eglGetProcAddress("glBindTexture"))),
          delete_textures_(reinterpret_cast<PFNGLDELETETEXTURESPROC>(eglGetProcAddress("glDeleteTextures"))),
          gen_framebuffers_(reinterpret_cast<PFNGLGENFRAMEBUFFERSPROC>(eglGetProcAddress("glGenFramebuffers"))),
          bind_framebuffer_(reinterpret_cast<PFNGLBINDFRAMEBUFFERPROC>(eglGetProcAddress("glBindFramebuffer"))),
          delete_framebuffers_(
              reinterpret_cast<PFNGLDELETEFRAMEBUFFERSPROC>(eglGetProcAddress("glDeleteFramebuffers"))),
          attach_(reinterpret_cast<PFNGLFRAMEBUFFERTEXTURE2DPROC>(eglGetProcAddress("glFramebufferTexture2D"))),
          status_(reinterpret_cast<PFNGLCHECKFRAMEBUFFERSTATUSPROC>(eglGetProcAddress("glCheckFramebufferStatus"))),
          read_pixels_(reinterpret_cast<PFNGLREADPIXELSPROC>(eglGetProcAddress("glReadPixels"))),
          error_(reinterpret_cast<PFNGLGETERRORPROC>(eglGetProcAddress("glGetError"))),
          texture_image_(reinterpret_cast<PFNGLTEXIMAGE2DPROC>(eglGetProcAddress("glTexImage2D"))),
          create_shader_(reinterpret_cast<PFNGLCREATESHADERPROC>(eglGetProcAddress("glCreateShader"))),
          source_(reinterpret_cast<PFNGLSHADERSOURCEPROC>(eglGetProcAddress("glShaderSource"))),
          compile_(reinterpret_cast<PFNGLCOMPILESHADERPROC>(eglGetProcAddress("glCompileShader"))),
          delete_shader_(reinterpret_cast<PFNGLDELETESHADERPROC>(eglGetProcAddress("glDeleteShader"))),
          create_program_(reinterpret_cast<PFNGLCREATEPROGRAMPROC>(eglGetProcAddress("glCreateProgram"))),
          attach_shader_(reinterpret_cast<PFNGLATTACHSHADERPROC>(eglGetProcAddress("glAttachShader"))),
          link_(reinterpret_cast<PFNGLLINKPROGRAMPROC>(eglGetProcAddress("glLinkProgram"))),
          program_value_(reinterpret_cast<PFNGLGETPROGRAMIVPROC>(eglGetProcAddress("glGetProgramiv"))),
          use_(reinterpret_cast<PFNGLUSEPROGRAMPROC>(eglGetProcAddress("glUseProgram"))),
          delete_program_(reinterpret_cast<PFNGLDELETEPROGRAMPROC>(eglGetProcAddress("glDeleteProgram"))),
          viewport_(reinterpret_cast<PFNGLVIEWPORTPROC>(eglGetProcAddress("glViewport"))),
          draw_(reinterpret_cast<PFNGLDRAWARRAYSPROC>(eglGetProcAddress("glDrawArrays"))), program_(0u)
    {
        const char *const extensions = eglQueryString(display_, EGL_EXTENSIONS);
        if (extensions == nullptr || std::strstr(extensions, "EGL_EXT_image_dma_buf_import") == nullptr ||
            std::strstr(extensions, "EGL_ANDROID_native_fence_sync") == nullptr || create_image_ == nullptr ||
            target_ == nullptr || create_sync_ == nullptr || wait_sync_ == nullptr || eglBindAPI(EGL_OPENGL_ES_API) == EGL_FALSE)
            return;
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
        context_ = eglCreateContext(display_, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        if (context_ != EGL_NO_CONTEXT && eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, context_) == EGL_FALSE) {
            eglDestroyContext(display_, context_);
            context_ = EGL_NO_CONTEXT;
        }
    }
    ~EglConsumer()
    {
        if (context_ == EGL_NO_CONTEXT) return;
        if (program_ != 0u) delete_program_(program_);
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display_, context_);
    }
    EglConsumer(const EglConsumer &) = delete;
    EglConsumer &operator=(const EglConsumer &) = delete;

    bool usable() const { return context_ != EGL_NO_CONTEXT; }

    bool wait(int fd)
    {
        const EGLint attributes[] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID, fd, EGL_NONE};
        EGLSyncKHR const sync = create_sync_(display_, EGL_SYNC_NATIVE_FENCE_ANDROID, attributes);
        if (sync == EGL_NO_SYNC_KHR) return false;
        const bool waited = wait_sync_(display_, sync, 0) == EGL_TRUE;
        destroy_sync_(display_, sync);
        return waited;
    }

    bool read(const AvExportedImage &image, std::uint8_t *pixels)
    {
        const bool tiled = image.modifier != drm_format_mod_linear;
        const EGLint attributes[] = {EGL_WIDTH,
                                     static_cast<EGLint>(image.width),
                                     EGL_HEIGHT,
                                     static_cast<EGLint>(image.height),
                                     EGL_LINUX_DRM_FOURCC_EXT,
                                     static_cast<EGLint>(image.fourcc),
                                     EGL_DMA_BUF_PLANE0_FD_EXT,
                                     image.fd,
                                     EGL_DMA_BUF_PLANE0_OFFSET_EXT,
                                     static_cast<EGLint>(image.offset),
                                     EGL_DMA_BUF_PLANE0_PITCH_EXT,
                                     static_cast<EGLint>(image.stride),
                                     tiled ? EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT : EGL_NONE,
                                     static_cast<EGLint>(image.modifier & 0xffffffffu),
                                     EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT,
                                     static_cast<EGLint>(image.modifier >> 32u),
                                     EGL_NONE};
        EGLImageKHR const made = create_image_(display_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attributes);
        if (made == EGL_NO_IMAGE_KHR) {
            std::fprintf(stderr, "eglCreateImageKHR refused the export: 0x%x\n", eglGetError());
            return false;
        }
        // EGL_EXT_image_dma_buf_import_modifiers: a format and modifier the driver lists as external only bind to
        // GL_TEXTURE_EXTERNAL_OES alone, which no framebuffer takes, so the image is drawn texel for texel into a
        // texture one does. NVIDIA 620 lists LINEAR so and refuses it for GL_TEXTURE_2D (GL_INVALID_OPERATION).
        const bool   external = av::HostGlAnswers().external_only(image.fourcc, image.modifier);
        const GLenum bound = external ? GL_TEXTURE_EXTERNAL_OES : GL_TEXTURE_2D;
        GLuint       texture = 0u, copy = 0u, framebuffer = 0u;
        gen_textures_(1, &texture);
        bind_texture_(bound, texture);
        target_(bound, made);
        if (external) {
            gen_textures_(1, &copy);
            bind_texture_(GL_TEXTURE_2D, copy);
            texture_image_(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(image.width),
                           static_cast<GLsizei>(image.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        }
        gen_framebuffers_(1, &framebuffer);
        bind_framebuffer_(GL_FRAMEBUFFER, framebuffer);
        attach_(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, external ? copy : texture, 0);
        const bool complete = status_(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE &&
                              (!external || drew(texture, image.width, image.height));
        if (complete)
            read_pixels_(0, 0, static_cast<GLsizei>(image.width), static_cast<GLsizei>(image.height), GL_RGBA,
                         GL_UNSIGNED_BYTE, pixels);
        const bool read = complete && error_() == GL_NO_ERROR;
        bind_framebuffer_(GL_FRAMEBUFFER, 0u);
        delete_framebuffers_(1, &framebuffer);
        if (copy != 0u) delete_textures_(1, &copy);
        delete_textures_(1, &texture);
        destroy_image_(display_, made);
        return read;
    }

private:
    bool drew(GLuint external, std::uint32_t across, std::uint32_t down)
    {
        if (program_ == 0u) program_ = linked();
        if (program_ == 0u) return false;
        use_(program_);
        viewport_(0, 0, static_cast<GLsizei>(across), static_cast<GLsizei>(down));
        bind_texture_(GL_TEXTURE_EXTERNAL_OES, external);
        draw_(GL_TRIANGLES, 0, 3);
        use_(0u);
        return error_() == GL_NO_ERROR;
    }

    GLuint linked()
    {
        const char *const sources[] = {
            "#version 300 es\n"
            "void main() {\n"
            "    vec2 at = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
            "    gl_Position = vec4(at * 2.0 - 1.0, 0.0, 1.0);\n"
            "}\n",
            "#version 300 es\n"
            "#extension GL_OES_EGL_image_external_essl3 : require\n"
            "precision highp float;\n"
            "uniform samplerExternalOES image;\n"
            "out vec4 colour;\n"
            "void main() { colour = texelFetch(image, ivec2(gl_FragCoord.xy), 0); }\n",
        };
        const GLenum kinds[] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
        const GLuint program = create_program_();
        for (std::uint32_t at = 0u; at < 2u; at++) {
            const GLuint shader = create_shader_(kinds[at]);
            source_(shader, 1, &sources[at], nullptr);
            compile_(shader);
            attach_shader_(program, shader);
            delete_shader_(shader);
        }
        link_(program);
        GLint done = GL_FALSE;
        program_value_(program, GL_LINK_STATUS, &done);
        if (done == GL_TRUE) return program;
        delete_program_(program);
        return 0u;
    }

    EGLDisplay                          display_;
    EGLContext                          context_;
    PFNEGLCREATEIMAGEKHRPROC            create_image_;
    PFNEGLDESTROYIMAGEKHRPROC           destroy_image_;
    PFNEGLCREATESYNCKHRPROC             create_sync_;
    PFNEGLWAITSYNCKHRPROC               wait_sync_;
    PFNEGLDESTROYSYNCKHRPROC            destroy_sync_;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC target_;
    PFNGLGENTEXTURESPROC                gen_textures_;
    PFNGLBINDTEXTUREPROC                bind_texture_;
    PFNGLDELETETEXTURESPROC             delete_textures_;
    PFNGLGENFRAMEBUFFERSPROC            gen_framebuffers_;
    PFNGLBINDFRAMEBUFFERPROC            bind_framebuffer_;
    PFNGLDELETEFRAMEBUFFERSPROC         delete_framebuffers_;
    PFNGLFRAMEBUFFERTEXTURE2DPROC       attach_;
    PFNGLCHECKFRAMEBUFFERSTATUSPROC     status_;
    PFNGLREADPIXELSPROC                 read_pixels_;
    PFNGLGETERRORPROC                   error_;
    PFNGLTEXIMAGE2DPROC                 texture_image_;
    PFNGLCREATESHADERPROC               create_shader_;
    PFNGLSHADERSOURCEPROC               source_;
    PFNGLCOMPILESHADERPROC              compile_;
    PFNGLDELETESHADERPROC               delete_shader_;
    PFNGLCREATEPROGRAMPROC              create_program_;
    PFNGLATTACHSHADERPROC               attach_shader_;
    PFNGLLINKPROGRAMPROC                link_;
    PFNGLGETPROGRAMIVPROC               program_value_;
    PFNGLUSEPROGRAMPROC                 use_;
    PFNGLDELETEPROGRAMPROC              delete_program_;
    PFNGLVIEWPORTPROC                   viewport_;
    PFNGLDRAWARRAYSPROC                 draw_;
    GLuint                              program_;
};

bool signalled(int fd, int timeout_ms)
{
    pollfd watched = {fd, POLLIN, 0};
    return poll(&watched, 1u, timeout_ms) == 1 && (watched.revents & POLLIN) != 0;
}

bool find_gpu(av::LoaderHostApis &apis, std::uint32_t &gpu)
{
    for (gpu = 0u; gpu < apis.gpu_count(); gpu++)
        if (apis.d3d11_device(gpu) != nullptr && apis.gl_display(gpu) != nullptr) return true;
    std::fprintf(stderr, "no GPU here runs both DXVK and EGL: nothing judged\n");
    return false;
}

class ExportRig {
public:
    ExportRig()
        : rig_(), apis_(rig_.log), gpu_(0u), uuid_{}, domain_(0u), held_(), direct3d_(rig_.log), session_(),
          wire_(direct3d_, rig_.imports), usable_(false)
    {
        if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
        apis_.open();
        if (!find_gpu(apis_, gpu_)) return;
        apis_.gpu_uuid(gpu_, uuid_);
        CHECK_STATUS(held_->initialize(apis_), av::Status::ok);
        domain_ = held_->open_domain(uuid_, 0u, 0u, 0u, 0u);
        CHECK(domain_ != 0u);
        session_.bind(*apis_.shares(gpu_), domain_, direct3d_);
        CHECK(direct3d_.initialize(session_, rig_.imports, apis_.d3d11_device(gpu_)));
        std::uint32_t hresult = 1u, level = 0u;
        CHECK(av_d3d_CreateDevice11(wire_, 1u, 0u, 0u, &hresult, &level));
        usable_ = true;
    }
    ~ExportRig()
    {
        if (!usable_) return;
        session_.end();
        direct3d_.shut_down();
    }
    ExportRig(const ExportRig &) = delete;
    ExportRig &operator=(const ExportRig &) = delete;

    bool               usable() const { return usable_; }
    av::ExecutorRoot  &root() { return *held_; }
    std::uint32_t      domain() const { return domain_; }
    av::D3dLoopback   &wire() { return wire_; }
    av::D3dBackend    &backend() { return direct3d_; }
    av::SessionShares &session() { return session_; }
    av::HostShares    &shares() { return *apis_.shares(gpu_); }
    void              *display() { return apis_.gl_display(gpu_)->handle(); }

    void fill(std::uint32_t id, std::uint32_t across, std::uint32_t down)
    {
        static std::uint8_t frame[largest_texels * 4u];
        for (std::uint32_t at = 0u; at < across * down; at++)
            for (std::uint32_t channel = 0u; channel < 4u; channel++)
                frame[at * 4u + channel] = pattern_byte(at, across, channel);
        const std::uint32_t strip = (512u * 1024u) / (across * 4u);
        for (std::uint32_t top = 0u; top < down; top += strip) {
            const std::uint32_t bottom = top + strip < down ? top + strip : down;
            const Box           rows = {0u, top, 0u, across, bottom, 1u};
            CHECK(av_d3d_UpdateSubresource(wire_, id, 0u, 1u, rows, across * 4u, 0u, 0u,
                                           frame + std::size_t{top} * across * 4u,
                                           std::size_t{bottom - top} * across * 4u));
        }
    }

private:
    av::ExecutorLogRig rig_;
    av::LoaderHostApis apis_;
    std::uint32_t      gpu_;
    std::uint8_t       uuid_[uuid_bytes];
    std::uint32_t      domain_;
    av::RootUnderTest  held_;
    av::D3dBackend     direct3d_;
    av::SessionShares  session_;
    av::D3dLoopback    wire_;
    bool               usable_;
};

std::uint32_t texels_wrong(const std::uint8_t *pixels, std::uint32_t across, std::uint32_t down)
{
    std::uint32_t wrong = 0u;
    for (std::uint32_t at = 0u; at < across * down; at++)
        wrong += pixels[at * 4u] != pattern_byte(at, across, 2u) || pixels[at * 4u + 1u] != pattern_byte(at, across, 1u) ||
                         pixels[at * 4u + 2u] != pattern_byte(at, across, 0u) || pixels[at * 4u + 3u] != 0xffu
                     ? 1u
                     : 0u;
    return wrong;
}

}

TEST(d3d_external_export_device, copies_into_the_surface_are_counted_and_covered_by_a_sync_file)
{
    constexpr std::uint32_t across = 256u, down = 128u;
    ExportRig rig;
    if (!rig.usable()) return;
    av::ExecutorRoot &root = rig.root();
    CHECK(av_d3d_CreateResource(rig.wire(), 1u, texture(across, down, misc_shared), surface, 0u, 0u));
    CHECK(av_d3d_CreateResource(rig.wire(), 2u, texture(across, down, 0u), 0u, 0u, 0u));

    std::uint64_t writes = 99u;
    int           fence = -1;
    CHECK(root.sync_surface(rig.domain(), surface, 0u, writes, fence));
    CHECK_EQ(writes, 0u);
    CHECK(fence >= 0);
    CHECK(signalled(fence, 5000));
    close(fence);
    CHECK(!root.sync_surface(rig.domain(), surface + 1u, 0u, writes, fence));
    CHECK_EQ(fence, -1);
    const std::uint32_t absent = rig.domain() + 1u;
    CHECK(!root.sync_surface(absent, surface, 0u, writes, fence));
    CHECK(!root.sync_surface(0u, surface, 0u, writes, fence));

    CHECK(av_d3d_CopyResource(rig.wire(), 1u, 2u));
    CHECK(av_d3d_CopyResource(rig.wire(), 2u, 1u));
    const Box corner = {0u, 0u, 0u, 16u, 16u, 1u};
    CHECK(av_d3d_CopySubresourceRegion(rig.wire(), 1u, 0u, 8u, 8u, 0u, 2u, 0u, 1u, corner, 0u));
    CHECK(root.sync_surface(rig.domain(), surface, 0u, writes, fence));
    CHECK_EQ(writes, 2u);
    CHECK(signalled(fence, 5000));
    close(fence);

    AvExportedImage image = {};
    CHECK(!root.export_surface(rig.domain(), surface + 1u, 0u, image));
    CHECK_EQ(image.fd, -1);
    CHECK(!root.export_surface(absent, surface, 0u, image));
    CHECK(root.export_surface(rig.domain(), surface, 0u, image));
    CHECK(image.fd >= 0);
    CHECK_EQ(image.slot, 0u);
    CHECK_EQ(image.width, across);
    CHECK_EQ(image.height, down);
    CHECK_EQ(image.fourcc, drm_argb8888);
    CHECK(image.modifier != drm_format_mod_invalid);
    CHECK(image.stride >= across * 4u);
    CHECK(lseek(image.fd, 0, SEEK_END) >= static_cast<off_t>(std::uint64_t{image.stride} * down));
    close(image.fd);
    root.release_shared(rig.domain(), surface);
    CHECK(!root.export_surface(rig.domain(), surface, 0u, image));
    CHECK(!root.sync_surface(rig.domain(), surface, 0u, writes, fence));
}

TEST(d3d_external_export_device, a_shared_surface_reads_back_as_the_session_drew_it)
{
    constexpr std::uint32_t across = 64u, down = 32u;
    ExportRig rig;
    if (!rig.usable()) return;
    av::ExecutorRoot &root = rig.root();
    CHECK(av_d3d_CreateResource(rig.wire(), 1u, texture(across, down, misc_shared), surface, 0u, 0u));
    rig.fill(1u, across, down);
    static std::uint8_t pixels[across * down * 4u];
    CHECK(root.read_image(rig.domain(), surface, pixels, across * 4u, across, down));
    std::uint32_t wrong = 0u;
    for (std::uint32_t at = 0u; at < across * down; at++)
        for (std::uint32_t channel = 0u; channel < 4u; channel++)
            wrong += pixels[at * 4u + channel] != pattern_byte(at, across, channel) ? 1u : 0u;
    CHECK_EQ(wrong, 0u);
    CHECK(!root.read_image(rig.domain(), surface + 1u, pixels, across * 4u, across, down));
    root.release_shared(rig.domain(), surface);
    CHECK(!root.read_image(rig.domain(), surface, pixels, across * 4u, across, down));
}

TEST(d3d_external_export_device, every_texel_reaches_an_egl_consumer_through_the_surface_s_own_memory)
{
    struct Size {
        std::uint32_t across;
        std::uint32_t down;
    };
    const Size sizes[] = {{256u, 128u}, {1003u, 701u}, {2560u, 1440u}};
    ExportRig  rig;
    if (!rig.usable()) return;
    EglConsumer consumer(rig.display());
    if (!consumer.usable()) {
        std::fprintf(stderr, "EGL here imports no dma-buf or sync_file: nothing judged\n");
        return;
    }
    static std::uint8_t pixels[largest_texels * 4u];
    std::uint32_t       id = 1u;
    const std::uint32_t layouts[] = {misc_shared, misc_shared_rows};
    for (const std::uint32_t misc : layouts)
    for (const Size &size : sizes) {
        const std::uint32_t shared = id++, source = id++;
        const std::uint64_t key = surface + shared;
        CHECK(av_d3d_CreateResource(rig.wire(), shared, texture(size.across, size.down, misc), key, 0u, 0u));
        CHECK(av_d3d_CreateResource(rig.wire(), source, texture(size.across, size.down, 0u), 0u, 0u, 0u));
        rig.fill(source, size.across, size.down);
        CHECK(av_d3d_CopyResource(rig.wire(), shared, source));
        std::uint64_t writes = 0u;
        int           fence = -1;
        CHECK(rig.root().sync_surface(rig.domain(), key, 0u, writes, fence));
        CHECK_EQ(writes, 1u);
        AvExportedImage image = {};
        CHECK(rig.root().export_surface(rig.domain(), key, 0u, image));
        std::fprintf(stderr, "exported %ux%u: modifier %016llx, stride %u, offset %u, %ld bytes\n", image.width,
                     image.height, static_cast<unsigned long long>(image.modifier), image.stride, image.offset,
                     static_cast<long>(lseek(image.fd, 0, SEEK_END)));
        if (misc == misc_shared_rows) CHECK_EQ(image.modifier, drm_format_mod_linear);
        CHECK(consumer.wait(fence));
        std::memset(pixels, 0, std::size_t{size.across} * size.down * 4u);
        CHECK(consumer.read(image, pixels));
        close(image.fd);
        CHECK_EQ(texels_wrong(pixels, size.across, size.down), 0u);
    }
}

// A texture is shared in the layout it was made in, and its share says which: rows for one the guest asked for as
// rows, the host's own layout otherwise, which only an importer that names that layout reads.
TEST(d3d_external_export_device, a_shared_texture_is_handed_with_the_layout_it_was_made_in)
{
    constexpr std::uint32_t across = 614u, down = 289u;
    ExportRig rig;
    if (!rig.usable()) return;
    CHECK(av_d3d_CreateResource(rig.wire(), 1u, texture(across, down, misc_shared_rows), surface, 0u, 0u));
    CHECK(av_d3d_CreateResource(rig.wire(), 2u, texture(across, down, misc_shared), surface + 1u, 0u, 0u));
    const std::uint32_t ids[] = {1u, 2u};
    for (const std::uint32_t id : ids) {
        const std::uint64_t key = surface + id - 1u;
        AvExportedImage     image = {};
        CHECK(rig.root().export_surface(rig.domain(), key, 0u, image));
        close(image.fd);
        if (id == 1u) CHECK_EQ(image.modifier, drm_format_mod_linear);
        av::SharedPayload memory;
        CHECK(rig.backend().export_object(AV_SHARED_MEMORY, id, memory));
        CHECK_EQ(memory.handle_kind(), std::uint32_t{AV_SHARED_HANDLE_DMA_BUF});
        CHECK(memory.dma_buf() >= 0);
        const std::uint64_t bytes = memory.extent();
        CHECK(bytes > 0u);
        CHECK(rig.session().publish(key, AV_SHARED_MEMORY, bytes, id) == av::Status::ok);
        av::MockSessionBackend reader;
        av::SessionShares      reading;
        reading.bind(rig.shares(), rig.domain(), reader);
        std::uint64_t handle = 0u;
        CHECK(reading.open(key, AV_SHARED_MEMORY, bytes, 0u, handle) == av::Status::ok);
        const av::SharedImageShape &shape = reader.imported_shape();
        CHECK(shape.described());
        CHECK_EQ(shape.width(), across);
        CHECK_EQ(shape.height(), down);
        CHECK_EQ(shape.modifier(), image.modifier);
        CHECK_EQ(shape.offset(), std::uint64_t{image.offset});
        CHECK_EQ(shape.pitch(), image.stride);
        CHECK_EQ(shape.rows(), id == 1u);
        reading.close(key, handle);
        reading.end();
        std::fprintf(stderr, "a shared %ux%u texture %s: modifier %016llx, pitch %u\n", across, down,
                     id == 1u ? "asked for as rows" : "laid out by the host",
                     static_cast<unsigned long long>(image.modifier), image.stride);
    }
}

TEST(d3d_external_export_device, a_surface_is_mapped_after_every_frame_drawn_into_it_and_shows_that_frame)
{
    constexpr std::uint32_t across = 128u, down = 128u, frames = 4000u;
    ExportRig rig;
    if (!rig.usable()) return;
    av::ExecutorRoot &root = rig.root();
    for (std::uint32_t id = 1u; id <= 3u; id++)
        CHECK(av_d3d_CreateResource(rig.wire(), id, texture(across, down, id == 1u ? misc_shared : 0u),
                                    id == 1u ? surface : 0u, 0u, 0u));
    rig.fill(2u, across, down);
    static const std::uint8_t dark[across * down * 4u] = {};
    const Box                 whole = {0u, 0u, 0u, across, down, 1u};
    CHECK(av_d3d_UpdateSubresource(rig.wire(), 3u, 0u, 1u, whole, across * 4u, 0u, 0u, dark, sizeof dark));
    std::uint32_t refused = 0u, stale = 0u;
    for (std::uint32_t frame = 0u; frame < frames; frame++) {
        const bool bright = frame % 2u == 0u;
        CHECK(av_d3d_CopyResource(rig.wire(), 1u, bright ? 2u : 3u));
        AvFrameView view = {};
        if (!root.map_surface(rig.domain(), surface, 1000u, view)) {
            refused++;
            continue;
        }
        const std::uint8_t *const last = view.pixels + std::size_t{view.row_pitch} * (down - 1u) + (across - 1u) * 4u;
        stale += last[3] != (bright ? 0xffu : 0u) ? 1u : 0u;
        root.unmap_surface(rig.domain(), surface);
    }
    if (refused != 0u || stale != 0u)
        std::fprintf(stderr, "of %u frames %u were not mapped and %u showed another frame\n", frames, refused, stale);
    CHECK_EQ(refused, 0u);
    CHECK_EQ(stale, 0u);
}

TEST(d3d_external_export_device, the_direct_export_and_a_linear_copy_are_timed_at_a_desktop_s_size)
{
    constexpr std::uint32_t across = 2560u, down = 1440u, frames = 240u;
    ExportRig rig;
    if (!rig.usable()) return;
    av::ExecutorRoot &root = rig.root();
    CHECK(av_d3d_CreateResource(rig.wire(), 1u, texture(across, down, misc_shared), surface, 0u, 0u));
    CHECK(av_d3d_CreateResource(rig.wire(), 2u, texture(across, down, 0u), 0u, 0u, 0u));
    timespec start = {};
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (std::uint32_t frame = 0u; frame < frames; frame++) {
        CHECK(av_d3d_CopyResource(rig.wire(), 1u, 2u));
        std::uint64_t writes = 0u;
        int           fence = -1;
        CHECK(root.sync_surface(rig.domain(), surface, 0u, writes, fence));
        CHECK_EQ(writes, std::uint64_t{frame} + 1u);
        CHECK(signalled(fence, 5000));
        close(fence);
    }
    const double direct = milliseconds_since(start) / frames;
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (std::uint32_t frame = 0u; frame < frames; frame++) {
        CHECK(av_d3d_CopyResource(rig.wire(), 1u, 2u));
        AvExportedImage linear = {};
        CHECK(root.export_image(rig.domain(), surface, linear));
    }
    const double copied = milliseconds_since(start) / frames;
    std::fprintf(stderr,
                 "%ux%u per frame: guest copy + sync_file signalled %.3f ms; guest copy + linear copy waited %.3f ms\n",
                 across, down, direct, copied);
}
