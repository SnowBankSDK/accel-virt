#ifndef AV_GL_SHARING_PROOF_HPP
#define AV_GL_SHARING_PROOF_HPP

#include "proto/generated/opengl/gl_types.h"

#include <CL/cl.h>

#include <stdint.h>

namespace av {

class DriverLog;
class GlClTarget;
class GlContext;
class GlObjectBytes;

// Whether a host context that says it shares GL objects carries their bytes. A host may share an object by its
// storage instead of its name: the OpenCL object then keeps the storage GL had when it was shared, and loses a
// buffer GL rewrites whole or a level other than the first.
class GlSharingProof {
public:
    GlSharingProof(GlContext &vehicle, GlObjectBytes &bytes);
    GlSharingProof(const GlSharingProof &) = delete;
    GlSharingProof &operator=(const GlSharingProof &) = delete;

    [[nodiscard]] bool holds(cl_context context, cl_device_id device, DriverLog &lines);

private:
    static constexpr uint32_t buffer_bytes = 256u;
    static constexpr uint32_t level_bytes = 8u * 8u * 2u * 4u;

    [[nodiscard]] bool resolved() const;
    [[nodiscard]] bool buffer_carries(cl_context context, cl_command_queue queue);
    [[nodiscard]] bool level_carries(cl_context context, cl_command_queue queue, uint32_t target, int32_t level);
    [[nodiscard]] uint32_t texture_of(const GlClTarget &target, int32_t level);
    void          fill(uint8_t *bytes, uint32_t count, uint32_t seed) const;
    bool          same(const uint8_t *left, const uint8_t *right, uint32_t count) const;

    GlContext     &vehicle_;
    GlObjectBytes &bytes_;
    void (APIENTRY *gen_buffers_)(GLsizei, GLuint *);
    void (APIENTRY *delete_buffers_)(GLsizei, const GLuint *);
    void (APIENTRY *bind_buffer_)(GLenum, GLuint);
    void (APIENTRY *buffer_data_)(GLenum, GLsizeiptr, const void *, GLenum);
    void (APIENTRY *gen_textures_)(GLsizei, GLuint *);
    void (APIENTRY *delete_textures_)(GLsizei, const GLuint *);
    void (APIENTRY *bind_texture_)(GLenum, GLuint);
    void (APIENTRY *tex_parameter_)(GLenum, GLenum, GLint);
    void (APIENTRY *tex_image_1d_)(GLenum, GLint, GLint, GLsizei, GLint, GLenum, GLenum, const void *);
    void (APIENTRY *tex_image_2d_)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    void (APIENTRY *tex_image_3d_)(GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum,
                                   const void *);
    GLenum (APIENTRY *get_error_)();
};

}

#endif
