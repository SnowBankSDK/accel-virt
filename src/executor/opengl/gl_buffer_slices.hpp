#ifndef AV_GL_BUFFER_SLICES_HPP
#define AV_GL_BUFFER_SLICES_HPP

#include "executor/opengl/gl_buffer_stores.hpp"
#include "executor/opengl/gl_upload_ring.hpp"
#include "proto/generated/glmem/glmem_dispatch_server.h"
#include "proto/generated/opengl/gl_real_dispatch.h"

#include <stdint.h>

namespace av {

class DriverLog;
class GlBatchProgress;
class GlBufferBindings;
class GlErrorQueue;
class GlHostImport;
class GlMemoryObjects;
class GlPrivateBuffers;
class GlStoreBook;

class GlBufferSlices final : public glmemproto::ServerDispatch {
public:
    GlBufferSlices(GlMemoryObjects &memories, glproto::RealGl &gl, GlBufferBindings &bindings, GlHostImport &import,
                   const GlBatchProgress &progress, GlErrorQueue &errors, GlPrivateBuffers &buffers, GlStoreBook &book,
                   const GuestBytes &guest, DriverLog &lines);
    GlBufferSlices(const GlBufferSlices &) = delete;
    GlBufferSlices &operator=(const GlBufferSlices &) = delete;

    void install();
    void release();
    void forget();

    bool knows(uint32_t command_id) const;
    [[nodiscard]] bool run(uint32_t command_id, WireReader &payload, WireWriter &reply, WireArena &arena);

    bool on_QueryBufferSlicesGL(uint32_t &supported) override;
    bool on_PlaceBufferSlice(uint32_t buffer, uint64_t memory, uint64_t offset, uint64_t bytes, uint32_t flags,
                             uint32_t &placed) override;
    bool on_ForgetBufferSlice(uint32_t buffer) override;
    bool on_WriteBuffer(uint32_t buffer, uint64_t offset, const uint8_t *data, uint64_t data_size) override;
    bool on_StoreData(uint64_t offset, const uint8_t *data, uint64_t data_size) override;
    bool on_MarkGlErrors() override;
    bool on_ErrorsSinceMark(uint32_t &error) override;
    bool on_BufferStorageState(uint32_t buffer, uint32_t &state, uint32_t &flags, uint64_t &size,
                               uint32_t &refused) override;
    bool on_PinBuffer(uint32_t buffer, uint64_t memory, uint64_t offset, uint64_t bytes, uint32_t usage) override;

    bool on_buffer_storage_mem(GLenum target, GLsizeiptr size, GLuint memory, GLuint64 offset);
    bool on_named_buffer_storage_mem(GLuint buffer, GLsizeiptr size, GLuint memory, GLuint64 offset);
    bool on_delete_memory_objects(GLsizei count, const GLuint *memories);
    bool on_delete_buffers(GLsizei count, const GLuint *buffers);
    bool on_buffer_sub_data(GLenum target, GLintptr offset, GLsizeiptr size, const void *data);
    bool on_named_buffer_sub_data(GLuint buffer, GLintptr offset, GLsizeiptr size, const void *data);

private:
    bool     object_ready(uint32_t buffer);
    bool     has_storage(uint32_t buffer);
    void     held_by_gl(uint32_t buffer, uint32_t &state, uint32_t &flags, uint64_t &size);
    uint32_t store(uint32_t buffer, uint64_t bytes, uint32_t memory, uint64_t offset);
    uint32_t made(uint32_t buffer, const GlBufferStores::Store &kept, uint32_t memory, uint64_t offset);
    uint32_t pin(uint32_t buffer, uint32_t memory, uint64_t offset, uint64_t bytes, uint32_t usage);
    uint32_t pin_pages(uint32_t buffer, const uint8_t *pages, uint64_t bytes, uint32_t usage);
    bool     store_of(uint32_t buffer, GlBufferStores::Store &kept);
    void     write_own(uint32_t buffer, uint64_t offset, const uint8_t *data, uint64_t bytes);
    void     write_in_place(uint32_t buffer, uint64_t offset, const uint8_t *data, uint64_t bytes);
    void     copy_into(uint32_t buffer, uint64_t offset, const uint8_t *data, uint64_t bytes);

    glproto::RealGl &gl_;
    GlBufferBindings &bindings_;
    GlHostImport    &import_;
    const GlBatchProgress &progress_;
    GlErrorQueue    &errors_;
    DriverLog       &lines_;
    GlMemoryObjects &memories_;
    GlPrivateBuffers &buffers_;
    GlStoreBook      &book_;
    GlUploadRing     ring_;
};

}

#endif
