#include "executor/opencl/gl_sharing_proof.hpp"

#include "core/log/driver_log.hpp"
#include "core/log/log_line.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/opencl/gl_cl_target.hpp"
#include "executor/shim/gl_context.hpp"
#include "executor/shim/gl_level.hpp"
#include "executor/shim/gl_object_bytes.hpp"

#include <CL/cl_gl.h>

namespace av {

namespace {

constexpr uint32_t gl_array_buffer = 0x8892u;
constexpr uint32_t gl_dynamic_draw = 0x88E8u;
constexpr uint32_t gl_rgba8 = 0x8058u;
constexpr uint32_t gl_rgba = 0x1908u;
constexpr uint32_t gl_unsigned_byte = 0x1401u;
constexpr uint32_t gl_texture_max_level = 0x813Du;
constexpr uint32_t gl_texture_min_filter = 0x2801u;
constexpr uint32_t gl_texture_mag_filter = 0x2800u;
constexpr uint32_t gl_nearest = 0x2600u;
constexpr uint32_t gl_texture_cube_map = 0x8513u;
constexpr uint32_t gl_cube_first_face = 0x8515u;
constexpr uint32_t gl_texture_2d = 0x0DE1u;

struct Kind {
    uint32_t    target;
    int32_t     level;
    const char *name;
};

constexpr Kind kinds[] = {
    {gl_texture_2d, 0, "a 2D texture"},
    {gl_texture_2d, 1, "the second level of a 2D texture"},
    {0x806Fu, 0, "a 3D texture"},
    {0x8C1Au, 0, "a 2D array texture"},
    {gl_cube_first_face, 0, "a cube map face"},
    {0x84F5u, 0, "a rectangle texture"},
    {0x0DE0u, 0, "a 1D texture"},
    {0x8C18u, 0, "a 1D array texture"},
};

}

GlSharingProof::GlSharingProof(GlContext &vehicle, GlObjectBytes &bytes)
    : vehicle_(vehicle), bytes_(bytes),
      gen_buffers_(reinterpret_cast<decltype(gen_buffers_)>(vehicle.resolve("glGenBuffers"))),
      delete_buffers_(reinterpret_cast<decltype(delete_buffers_)>(vehicle.resolve("glDeleteBuffers"))),
      bind_buffer_(reinterpret_cast<decltype(bind_buffer_)>(vehicle.resolve("glBindBuffer"))),
      buffer_data_(reinterpret_cast<decltype(buffer_data_)>(vehicle.resolve("glBufferData"))),
      gen_textures_(reinterpret_cast<decltype(gen_textures_)>(vehicle.resolve("glGenTextures"))),
      delete_textures_(reinterpret_cast<decltype(delete_textures_)>(vehicle.resolve("glDeleteTextures"))),
      bind_texture_(reinterpret_cast<decltype(bind_texture_)>(vehicle.resolve("glBindTexture"))),
      tex_parameter_(reinterpret_cast<decltype(tex_parameter_)>(vehicle.resolve("glTexParameteri"))),
      tex_image_1d_(reinterpret_cast<decltype(tex_image_1d_)>(vehicle.resolve("glTexImage1D"))),
      tex_image_2d_(reinterpret_cast<decltype(tex_image_2d_)>(vehicle.resolve("glTexImage2D"))),
      tex_image_3d_(reinterpret_cast<decltype(tex_image_3d_)>(vehicle.resolve("glTexImage3D"))),
      get_error_(reinterpret_cast<decltype(get_error_)>(vehicle.resolve("glGetError")))
{
    AV_SCOPE("GlSharingProof::GlSharingProof");
}

bool GlSharingProof::resolved() const
{
    AV_SCOPE("GlSharingProof::resolved");
    return gen_buffers_ != nullptr && delete_buffers_ != nullptr && bind_buffer_ != nullptr &&
           buffer_data_ != nullptr && gen_textures_ != nullptr && delete_textures_ != nullptr &&
           bind_texture_ != nullptr && tex_parameter_ != nullptr && tex_image_1d_ != nullptr &&
           tex_image_2d_ != nullptr && tex_image_3d_ != nullptr && get_error_ != nullptr && bytes_.moves_bytes();
}

void GlSharingProof::fill(uint8_t *bytes, uint32_t count, uint32_t seed) const
{
    AV_SCOPE("GlSharingProof::fill");
    for (uint32_t index = 0u; index < count; ++index) bytes[index] = static_cast<uint8_t>(index * 7u + seed * 29u + 1u);
}

bool GlSharingProof::same(const uint8_t *left, const uint8_t *right, uint32_t count) const
{
    AV_SCOPE("GlSharingProof::same");
    return __builtin_memcmp(left, right, count) == 0;
}

// GL rewrites the whole buffer between two uses by OpenCL, as a program that streams into it does.
bool GlSharingProof::buffer_carries(cl_context context, cl_command_queue queue)
{
    AV_SCOPE("GlSharingProof::buffer_carries");
    GLuint buffer = 0u;
    gen_buffers_(1, &buffer);
    bind_buffer_(gl_array_buffer, buffer);
    buffer_data_(gl_array_buffer, buffer_bytes, nullptr, gl_dynamic_draw);
    bind_buffer_(gl_array_buffer, 0u);
    cl_int       made = CL_SUCCESS;
    cl_mem const shared = buffer != 0u ? ::clCreateFromGLBuffer(context, CL_MEM_READ_WRITE, buffer, &made) : nullptr;
    bool         carried = shared != nullptr;
    for (uint32_t round = 0u; carried && round < 2u; ++round) {
        uint8_t written[buffer_bytes];
        uint8_t seen[buffer_bytes] = {};
        fill(written, buffer_bytes, round * 2u);
        carried = bytes_.write_buffer(buffer, buffer_bytes, written);
        bytes_.finish();
        carried = carried && ::clEnqueueAcquireGLObjects(queue, 1u, &shared, 0u, nullptr, nullptr) == CL_SUCCESS;
        carried = carried && ::clEnqueueReadBuffer(queue, shared, CL_TRUE, 0u, buffer_bytes, seen, 0u, nullptr,
                                                   nullptr) == CL_SUCCESS && same(seen, written, buffer_bytes);
        fill(written, buffer_bytes, round * 2u + 1u);
        carried = carried && ::clEnqueueWriteBuffer(queue, shared, CL_TRUE, 0u, buffer_bytes, written, 0u, nullptr,
                                                    nullptr) == CL_SUCCESS;
        carried = carried && ::clEnqueueReleaseGLObjects(queue, 1u, &shared, 0u, nullptr, nullptr) == CL_SUCCESS &&
                  ::clFinish(queue) == CL_SUCCESS;
        carried = carried && bytes_.read_buffer(buffer, buffer_bytes, seen) && same(seen, written, buffer_bytes);
    }
    if (shared != nullptr) static_cast<void>(::clReleaseMemObject(shared));
    static_cast<void>(vehicle_.make_current());
    if (buffer != 0u) delete_buffers_(1, &buffer);
    return carried;
}

uint32_t GlSharingProof::texture_of(const GlClTarget &target, int32_t level)
{
    AV_SCOPE("GlSharingProof::texture_of");
    while (get_error_() != 0u) {}
    GLuint         texture = 0u;
    const uint32_t bind = target.bind_target();
    gen_textures_(1, &texture);
    bind_texture_(bind, texture);
    for (int32_t at = 0; at <= level; ++at) {
        const GLsizei wide = 8 >> at;
        const GLsizei high = (bind == gl_texture_cube_map ? 8 : 4) >> at;
        if (target.dimensions() == 1u) {
            tex_image_1d_(bind, at, gl_rgba8, wide, 0, gl_rgba, gl_unsigned_byte, nullptr);
        } else if (target.dimensions() == 3u) {
            tex_image_3d_(bind, at, gl_rgba8, wide, high, 2, 0, gl_rgba, gl_unsigned_byte, nullptr);
        } else if (bind == gl_texture_cube_map) {
            for (uint32_t face = 0u; face < 6u; ++face)
                tex_image_2d_(gl_cube_first_face + face, at, gl_rgba8, wide, high, 0, gl_rgba, gl_unsigned_byte, nullptr);
        } else {
            tex_image_2d_(bind, at, gl_rgba8, wide, high, 0, gl_rgba, gl_unsigned_byte, nullptr);
        }
    }
    tex_parameter_(bind, gl_texture_max_level, level);
    tex_parameter_(bind, gl_texture_min_filter, gl_nearest);
    tex_parameter_(bind, gl_texture_mag_filter, gl_nearest);
    bind_texture_(bind, 0u);
    if (get_error_() == 0u) return texture;
    while (get_error_() != 0u) {}
    delete_textures_(1, &texture);
    return 0u;
}

// A kind of texture this GL context does not make is one no guest shares, so it proves nothing either way.
bool GlSharingProof::level_carries(cl_context context, cl_command_queue queue, uint32_t target, int32_t level)
{
    AV_SCOPE("GlSharingProof::level_carries");
    const GlClTarget kind(target);
    GLuint           texture = texture_of(kind, level);
    if (texture == 0u) return true;
    const uint32_t wide = 8u >> level;
    const uint32_t high = kind.dimensions() == 1u ? 1u : (kind.bind_target() == gl_texture_cube_map ? 8u : 4u) >> level;
    const uint32_t deep = kind.dimensions() == 3u ? 2u : 1u;
    const uint32_t count = wide * high * deep * 4u;
    GlLevel        moved(texture, kind.bind_target(), target, kind.dimensions(), level);
    moved.moves_as(gl_rgba, gl_unsigned_byte, wide, high, deep);
    uint8_t written[level_bytes];
    uint8_t seen[level_bytes] = {};
    fill(written, count, static_cast<uint32_t>(target) + static_cast<uint32_t>(level));
    bool carried = bytes_.write_level(moved, written);
    bytes_.finish();
    cl_int       made = CL_SUCCESS;
    cl_mem const shared = carried ? ::clCreateFromGLTexture(context, CL_MEM_READ_WRITE, target, level, texture, &made) : nullptr;
    const size_t origin[3] = {0u, 0u, 0u};
    const size_t region[3] = {wide, high, deep};
    carried = shared != nullptr && ::clEnqueueAcquireGLObjects(queue, 1u, &shared, 0u, nullptr, nullptr) == CL_SUCCESS;
    carried = carried && ::clEnqueueReadImage(queue, shared, CL_TRUE, origin, region, 0u, 0u, seen, 0u, nullptr,
                                              nullptr) == CL_SUCCESS && same(seen, written, count);
    fill(written, count, static_cast<uint32_t>(target) + static_cast<uint32_t>(level) + 1u);
    carried = carried && ::clEnqueueWriteImage(queue, shared, CL_TRUE, origin, region, 0u, 0u, written, 0u, nullptr,
                                               nullptr) == CL_SUCCESS;
    carried = carried && ::clEnqueueReleaseGLObjects(queue, 1u, &shared, 0u, nullptr, nullptr) == CL_SUCCESS &&
              ::clFinish(queue) == CL_SUCCESS;
    carried = carried && bytes_.read_level(moved, count, seen) && same(seen, written, count);
    if (shared != nullptr) static_cast<void>(::clReleaseMemObject(shared));
    static_cast<void>(vehicle_.make_current());
    delete_textures_(1, &texture);
    return carried;
}

bool GlSharingProof::holds(cl_context context, cl_device_id device, DriverLog &lines)
{
    AV_SCOPE("GlSharingProof::holds");
    if (!resolved() || !vehicle_.make_current()) return false;
    cl_int                 made = CL_SUCCESS;
    cl_command_queue const queue = ::clCreateCommandQueueWithProperties(context, device, nullptr, &made);
    if (queue == nullptr) return false;
    const char *lost = buffer_carries(context, queue) ? nullptr : "a buffer GL rewrites whole";
    for (const Kind &kind : kinds) {
        if (lost != nullptr) break;
        if (!level_carries(context, queue, kind.target, kind.level)) lost = kind.name;
    }
    static_cast<void>(::clReleaseCommandQueue(queue));
    if (lost == nullptr) return true;
    LogLine(lines)
        .text("the host's GL sharing loses the bytes of ")
        .text(lost)
        .text("; GL objects are copied")
        .write();
    return false;
}

}
