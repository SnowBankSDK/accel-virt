#ifndef AV_GL_HOST_IMPORT_HPP
#define AV_GL_HOST_IMPORT_HPP

#include "executor/sharing/driver_uuids.hpp"
#include "executor/shim/gl_error_flags.hpp"
#include "executor/shim/gl_extensions.hpp"
#include "proto/generated/opengl/gl_types.h"

#include <stdint.h>

namespace av {

class GlContext;
class GlDmaBufImages;
class SharedPayload;

struct GlHostImportProbe;

class GlHostImport {
public:
    static constexpr uint32_t most_devices = 4u;

    GlHostImport();
    GlHostImport(const GlHostImport &) = delete;
    GlHostImport &operator=(const GlHostImport &) = delete;

    void attach(GlDmaBufImages &images);
    void configure(GlContext &context);
    void give_back();
    bool imports_memory() const;
    bool places_buffers() const;
    void learn_lent(bool taken);
    bool places_lent_buffers() const;
    bool pins_pages() const;

    [[nodiscard]] bool import_memory(int fd, uint64_t size, uint32_t &name);
    [[nodiscard]] bool import_dedicated_memory(int fd, uint64_t size, uint32_t &name);
    [[nodiscard]] bool reserve_memory(uint32_t &name);
    [[nodiscard]] bool import_semaphore(const SharedPayload &payload, uint32_t &name);
    void               delete_memory(uint32_t name);
    void               delete_memory(uint32_t name, GlHostImport &owner);
    void               delete_semaphore(uint32_t name);

private:
    friend struct GlHostImportProbe;

    bool lists(const char *extension) const;
    bool names_buffers() const;
    bool import_with(int fd, uint64_t size, GLint dedicated, uint32_t &name);
    void learn_devices();
    int  opaque_of(const SharedPayload &payload) const;
    GlContext *current();

    void (APIENTRY *create_memory_objects_)(GLsizei, GLuint *);
    void (APIENTRY *import_memory_fd_)(GLuint, GLuint64, GLenum, GLint);
    void (APIENTRY *memory_parameter_)(GLuint, GLenum, const GLint *);
    void (APIENTRY *delete_memory_objects_)(GLsizei, const GLuint *);
    void (APIENTRY *gen_semaphores_)(GLsizei, GLuint *);
    void (APIENTRY *import_semaphore_fd_)(GLuint, GLenum, GLint);
    void (APIENTRY *delete_semaphores_)(GLsizei, const GLuint *);
    void (APIENTRY *get_integerv_)(GLenum, GLint *);
    void (APIENTRY *unsigned_bytes_)(GLenum, GLubyte *);
    void (APIENTRY *unsigned_bytes_at_)(GLenum, GLuint, GLubyte *);
    DriverUuids  devices_[most_devices];
    uint32_t     device_count_;
    GlExtensions extensions_;
    GlErrorFlags errors_;
    GlContext *context_;
    GlDmaBufImages *images_;
    bool memory_;
    bool buffers_;
    bool fences_;
    bool lent_;
    bool pins_;
};

}

#endif
