#include "executor/opengl/gl_buffer_slices.hpp"

#include "core/log/log_line.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/opengl/gl_batch_progress.hpp"
#include "executor/opengl/gl_buffer_bindings.hpp"
#include "executor/opengl/gl_error_queue.hpp"
#include "executor/opengl/gl_memory_objects.hpp"
#include "executor/opengl/gl_private_buffers.hpp"
#include "executor/opengl/gl_store_book.hpp"
#include "executor/shim/gl_host_import.hpp"
#include "executor/source_memory.hpp"
#include "proto/generated/glmem/glmem_command_names.h"

namespace av {

namespace {

constexpr uint32_t gl_invalid_enum = 0x0500u;
constexpr uint32_t gl_invalid_value = 0x0501u;
constexpr uint32_t gl_invalid_operation = 0x0502u;
constexpr uint32_t gl_out_of_memory = 0x0505u;
constexpr GLenum   gl_copy_write_buffer = 0x8F37u;
constexpr GLenum   gl_external_virtual_memory_buffer = 0x9160u;
constexpr GLenum   gl_buffer_immutable_storage = 0x821Fu;
constexpr GLenum   gl_buffer_storage_flags = 0x8220u;
constexpr GLenum   gl_buffer_size = 0x8764u;
constexpr uint32_t mutable_storage = 1u, immutable_storage = 2u;
constexpr uint32_t dynamic_storage = 0x0100u;

// The GL's own store, which takes sub-data: glBufferData's, a glBufferStorage the host made dynamic, or a pin the GL made
// over the pages (AMD_pinned_memory). A memory object's pages, a slice's, take bytes only by a copy.
bool takes_sub_data(GlBufferStores::Kind kind)
{
    AV_SCOPE("takes_sub_data");
    return kind == GlBufferStores::Kind::data || kind == GlBufferStores::Kind::storage ||
           kind == GlBufferStores::Kind::pinned;
}

// A slice is glBufferStorage's store to the application.
uint32_t answered_state(GlBufferStores::Kind kind)
{
    AV_SCOPE("answered_state");
    return kind == GlBufferStores::Kind::slice ? immutable_storage : static_cast<uint32_t>(kind);
}

bool hook_buffer_storage_mem(void *user, GLenum target, GLsizeiptr size, GLuint memory, GLuint64 offset)
{
    AV_SCOPE("hook_buffer_storage_mem");
    return static_cast<GlBufferSlices *>(user)->on_buffer_storage_mem(target, size, memory, offset);
}

bool hook_named_buffer_storage_mem(void *user, GLuint buffer, GLsizeiptr size, GLuint memory, GLuint64 offset)
{
    AV_SCOPE("hook_named_buffer_storage_mem");
    return static_cast<GlBufferSlices *>(user)->on_named_buffer_storage_mem(buffer, size, memory, offset);
}

bool hook_delete_memory_objects(void *user, GLsizei count, const GLuint *memories)
{
    AV_SCOPE("hook_delete_memory_objects");
    return static_cast<GlBufferSlices *>(user)->on_delete_memory_objects(count, memories);
}

bool hook_delete_buffers(void *user, GLsizei count, const GLuint *buffers)
{
    AV_SCOPE("hook_delete_buffers");
    return static_cast<GlBufferSlices *>(user)->on_delete_buffers(count, buffers);
}

bool hook_buffer_sub_data(void *user, GLenum target, GLintptr offset, GLsizeiptr size, const void *data)
{
    AV_SCOPE("hook_buffer_sub_data");
    return static_cast<GlBufferSlices *>(user)->on_buffer_sub_data(target, offset, size, data);
}

bool hook_named_buffer_sub_data(void *user, GLuint buffer, GLintptr offset, GLsizeiptr size, const void *data)
{
    AV_SCOPE("hook_named_buffer_sub_data");
    return static_cast<GlBufferSlices *>(user)->on_named_buffer_sub_data(buffer, offset, size, data);
}

}

GlBufferSlices::GlBufferSlices(GlMemoryObjects &memories, glproto::RealGl &gl, GlBufferBindings &bindings,
                               GlHostImport &import, const GlBatchProgress &progress, GlErrorQueue &errors,
                               GlPrivateBuffers &buffers, GlStoreBook &book, const GuestBytes &guest, DriverLog &lines)
    : glmemproto::ServerDispatch(guest), gl_(gl), bindings_(bindings), import_(import), progress_(progress), errors_(errors),
      lines_(lines), memories_(memories), buffers_(buffers), book_(book), ring_(gl, buffers, progress, errors)
{
    AV_SCOPE("GlBufferSlices::GlBufferSlices");
}

void GlBufferSlices::release()
{
    AV_SCOPE("GlBufferSlices::release");
    ring_.release();
}

void GlBufferSlices::forget()
{
    AV_SCOPE("GlBufferSlices::forget");
    ring_.forget();
}

void GlBufferSlices::install()
{
    AV_SCOPE("GlBufferSlices::install");
    gl_.av_hook_user = this;
    gl_.av_hook_glBufferStorageMemEXT = hook_buffer_storage_mem;
    gl_.av_hook_glNamedBufferStorageMemEXT = hook_named_buffer_storage_mem;
    gl_.av_hook_glDeleteMemoryObjectsEXT = hook_delete_memory_objects;
    gl_.av_hook_glDeleteBuffers = hook_delete_buffers;
    gl_.av_hook_glBufferSubData = hook_buffer_sub_data;
    gl_.av_hook_glNamedBufferSubData = hook_named_buffer_sub_data;
    gl_.av_hook_glNamedBufferSubDataEXT = hook_named_buffer_sub_data;
}

bool GlBufferSlices::knows(uint32_t command_id) const
{
    AV_SCOPE("GlBufferSlices::knows");
    return glmemproto::knows_command(command_id);
}

bool GlBufferSlices::run(uint32_t command_id, WireReader &payload, WireWriter &reply, WireArena &arena)
{
    AV_SCOPE("GlBufferSlices::run");
    if (glmemproto::dispatch_command(*this, command_id, payload, reply, arena)) return true;
    LogLine(lines_).text(glmemproto::command_name(command_id)).text(" could not run").write();
    return false;
}

bool GlBufferSlices::on_QueryBufferSlicesGL(uint32_t &supported)
{
    AV_SCOPE("GlBufferSlices::on_QueryBufferSlicesGL");
    supported = import_.places_lent_buffers() && gl_.glNamedBufferStorageMemEXT != nullptr && progress_.fences() ? 1u : 0u;
    return true;
}

bool GlBufferSlices::on_PlaceBufferSlice(uint32_t buffer, uint64_t memory, uint64_t offset, uint64_t bytes,
                                         uint32_t flags, uint32_t &placed)
{
    AV_SCOPE("GlBufferSlices::on_PlaceBufferSlice");
    placed = 0u;
    if (!import_.places_buffers() || gl_.glNamedBufferStorageMemEXT == nullptr || memory > UINT32_MAX) return true;
    // A name the executor made for itself is no buffer of the guest's: its storage is the executor's to specify, and
    // a placement there would never be forgotten, since no guest delete reaches it.
    if (buffers_.holds(buffer)) return true;
    const Status admitted = memories_.admit(buffer, static_cast<uint32_t>(memory), offset, bytes);
    if (admitted != Status::ok) {
        LogLine(lines_).text("a buffer slice was refused, status ").number(static_cast<uint32_t>(admitted)).write();
        return true;
    }
    if (!object_ready(buffer) || has_storage(buffer)) return true;
    // A placement the GL refuses is no store call of the application's, which then makes its store the ordinary way.
    if (book_.open(buffer, GlBufferStores::Store{GlBufferStores::Kind::slice, flags, bytes}) != Status::ok) return true;
    const uint32_t error = store(buffer, bytes, static_cast<uint32_t>(memory), offset);
    if (error != 0u) {
        book_.drop();
        LogLine(lines_).text("the host GL refused a buffer slice, error ").number(error).write();
        return true;
    }
    book_.settle(0u);
    placed = 1u;
    return true;
}

bool GlBufferSlices::on_ForgetBufferSlice(uint32_t buffer)
{
    AV_SCOPE("GlBufferSlices::on_ForgetBufferSlice");
    memories_.leave(buffer);
    return true;
}

bool GlBufferSlices::on_WriteBuffer(uint32_t buffer, uint64_t offset, const uint8_t *data, uint64_t data_size)
{
    AV_SCOPE("GlBufferSlices::on_WriteBuffer");
    write_own(buffer, offset, data, data_size);
    return true;
}

// A store call's data the guest cut into pieces is its own, sent without waiting for the verdict: it belongs to the store
// that call made, and a refused call has no effect (GL 4.6 2.3.1), so its pieces are dropped rather than written into
// whatever store the buffer had before.
bool GlBufferSlices::on_StoreData(uint64_t offset, const uint8_t *data, uint64_t data_size)
{
    AV_SCOPE("GlBufferSlices::on_StoreData");
    uint32_t buffer = 0u;
    if (book_.made(buffer)) write_own(buffer, offset, data, data_size);
    return true;
}

// The ICD's own bytes are written whatever flags the application gave: into the GL's own store as sub-data, and into
// any other (a memory object's pages, or a store no call recorded) by a copy, which no storage flag refuses.
void GlBufferSlices::write_own(uint32_t buffer, uint64_t offset, const uint8_t *data, uint64_t data_size)
{
    AV_SCOPE("GlBufferSlices::write_own");
    if (data_size == 0u) return;
    if (offset > static_cast<uint64_t>(INT64_MAX) || data_size > static_cast<uint64_t>(INT64_MAX) - offset)
        return errors_.record(gl_invalid_value);
    if (buffers_.holds(buffer)) return errors_.record(gl_invalid_operation);
    GlBufferStores::Store kept = {};
    if (store_of(buffer, kept) && takes_sub_data(kept.kind_)) write_in_place(buffer, offset, data, data_size);
    else copy_into(buffer, offset, data, data_size);
}

// GL 4.6 6.2: BufferSubData into immutable storage made without DYNAMIC_STORAGE_BIT is an INVALID_OPERATION (glBufferData's
// and a pin's store have it, Table 6.3 and AMD_pinned_memory). The host's GL cannot judge it, since the host made the
// storage dynamic, nor write the pages of a slice or a pin, so the call is judged by the store the share group recorded
// and written as the GL can take it. A memory object's store, and a buffer no store call made, are the GL's to judge.
bool GlBufferSlices::on_named_buffer_sub_data(GLuint buffer, GLintptr offset, GLsizeiptr size, const void *data)
{
    AV_SCOPE("GlBufferSlices::on_named_buffer_sub_data");
    GlBufferStores::Store kept = {};
    if (!store_of(buffer, kept) || kept.kind_ == GlBufferStores::Kind::memory) return true;
    if ((kept.flags_ & dynamic_storage) == 0u) {
        errors_.record(gl_invalid_operation);
        return false;
    }
    if (takes_sub_data(kept.kind_)) return true;
    const uint64_t at = static_cast<uint64_t>(offset);
    const uint64_t bytes = static_cast<uint64_t>(size);
    if (offset < 0 || size < 0 || at > kept.size_ || bytes > kept.size_ - at) {
        errors_.record(gl_invalid_value);
        return false;
    }
    if (bytes != 0u && data != nullptr) copy_into(buffer, at, static_cast<const uint8_t *>(data), bytes);
    return false;
}

bool GlBufferSlices::on_buffer_sub_data(GLenum target, GLintptr offset, GLsizeiptr size, const void *data)
{
    AV_SCOPE("GlBufferSlices::on_buffer_sub_data");
    uint32_t buffer = 0u;
    if (!bindings_.bound(target, buffer) || buffer == 0u) return true;
    return on_named_buffer_sub_data(buffer, offset, size, data);
}

bool GlBufferSlices::store_of(uint32_t buffer, GlBufferStores::Store &kept)
{
    AV_SCOPE("GlBufferSlices::store_of");
    bool refused = false;
    return book_.answer(buffer, kept, refused);
}

void GlBufferSlices::write_in_place(uint32_t buffer, uint64_t offset, const uint8_t *data, uint64_t bytes)
{
    AV_SCOPE("GlBufferSlices::write_in_place");
    if (gl_.glNamedBufferSubData == nullptr) return errors_.record(gl_invalid_operation);
    gl_.glNamedBufferSubData(buffer, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(bytes), data);
}

void GlBufferSlices::copy_into(uint32_t buffer, uint64_t offset, const uint8_t *data, uint64_t bytes)
{
    AV_SCOPE("GlBufferSlices::copy_into");
    if (gl_.glCreateBuffers == nullptr || gl_.glNamedBufferStorage == nullptr ||
        gl_.glCopyNamedBufferSubData == nullptr || gl_.glDeleteBuffers == nullptr)
        return errors_.record(gl_invalid_operation);
    if (ring_.write(buffer, offset, data, bytes)) return;
    GLuint staging = 0u;
    if (!buffers_.make(staging)) return errors_.record(gl_out_of_memory);
    gl_.glNamedBufferStorage(staging, static_cast<GLsizeiptr>(bytes), data, 0u);
    gl_.glCopyNamedBufferSubData(staging, buffer, 0, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(bytes));
    buffers_.destroy(staging);
}

bool GlBufferSlices::on_MarkGlErrors()
{
    AV_SCOPE("GlBufferSlices::on_MarkGlErrors");
    errors_.mark();
    return true;
}

bool GlBufferSlices::on_ErrorsSinceMark(uint32_t &error)
{
    AV_SCOPE("GlBufferSlices::on_ErrorsSinceMark");
    error = errors_.since_mark();
    return true;
}

// A buffer's store as the application made it, which the share group recorded from the store call its GL took. A name
// the executor made is no buffer of the guest's.
bool GlBufferSlices::on_BufferStorageState(uint32_t buffer, uint32_t &state, uint32_t &flags, uint64_t &size,
                                           uint32_t &refused)
{
    AV_SCOPE("GlBufferSlices::on_BufferStorageState");
    state = 0u;
    flags = 0u;
    size = 0u;
    refused = 0u;
    if (buffers_.holds(buffer)) return true;
    GlBufferStores::Store kept = {};
    bool                  was_refused = false;
    const bool            recorded = book_.answer(buffer, kept, was_refused);
    refused = was_refused ? 1u : 0u;
    if (!recorded) {
        held_by_gl(buffer, state, flags, size);
        return true;
    }
    state = answered_state(kept.kind_);
    flags = kept.flags_;
    size = kept.size_;
    return true;
}

// A buffer no store call made storage for, as its GL holds it. The errors the guest's calls raised are taken into the
// published counts first; the queries' own, on a name the GL does not know as a buffer, are not the guest's and are
// dropped.
void GlBufferSlices::held_by_gl(uint32_t buffer, uint32_t &state, uint32_t &flags, uint64_t &size)
{
    AV_SCOPE("GlBufferSlices::held_by_gl");
    auto *const query = gl_.glGetNamedBufferParameteriv != nullptr ? gl_.glGetNamedBufferParameteriv
                                                                   : gl_.glGetNamedBufferParameterivEXT;
    if (query == nullptr || gl_.glIsBuffer == nullptr || gl_.glIsBuffer(buffer) == 0u) return;
    errors_.collect();
    GLint immutable = 0;
    GLint stored = 0;
    GLint bytes = 0;
    query(buffer, gl_buffer_immutable_storage, &immutable);
    query(buffer, gl_buffer_storage_flags, &stored);
    query(buffer, gl_buffer_size, &bytes);
    if (errors_.drain() != 0u) return;
    state = immutable != 0 ? immutable_storage : mutable_storage;
    flags = static_cast<uint32_t>(stored);
    size = bytes > 0 ? static_cast<uint64_t>(bytes) : 0u;
}

// AMD_pinned_memory: a pin the GL cannot make raises INVALID_OPERATION, whatever kept it from taking the pages, and
// leaves the buffer as it was.
bool GlBufferSlices::on_PinBuffer(uint32_t buffer, uint64_t memory, uint64_t offset, uint64_t bytes, uint32_t usage)
{
    AV_SCOPE("GlBufferSlices::on_PinBuffer");
    const bool named = memory <= UINT32_MAX && bytes != 0u && bytes <= static_cast<uint64_t>(INT64_MAX);
    if (!named || pin(buffer, static_cast<uint32_t>(memory), offset, bytes, usage) != 0u)
        errors_.record(gl_invalid_operation);
    return true;
}

// The host's own AMD_pinned_memory makes the pin, so the GL re-specifies the buffer at its next store call as the
// extension says. The pages stay referenced from before the GL reads them until the share group is done with them.
uint32_t GlBufferSlices::pin(uint32_t buffer, uint32_t memory, uint64_t offset, uint64_t bytes, uint32_t usage)
{
    AV_SCOPE("GlBufferSlices::pin");
    SourceMemory *pages = nullptr;
    if (!import_.pins_pages() || buffers_.holds(buffer) || book_.room_for_pin() != Status::ok ||
        !object_ready(buffer) || memories_.take_pages(memory, offset, bytes, pages) != Status::ok)
        return gl_invalid_operation;
    const GlBufferStores::Store pinned{GlBufferStores::Kind::pinned, GlBufferStores::data_flags, bytes};
    uint32_t                    error = gl_out_of_memory;
    if (book_.open(buffer, pinned) == Status::ok) {
        error = pin_pages(buffer, pages->at(offset, bytes), bytes, usage);
        book_.settle(error);
    }
    book_.keep_pin(*pages);
    return error;
}

// The guest never binds the pinned target on the host (the ICD keeps that binding), so it is left unbound.
uint32_t GlBufferSlices::pin_pages(uint32_t buffer, const uint8_t *pages, uint64_t bytes, uint32_t usage)
{
    AV_SCOPE("GlBufferSlices::pin_pages");
    if (gl_.glBindBuffer == nullptr || gl_.glBufferData == nullptr) return gl_invalid_operation;
    errors_.collect();
    gl_.glBindBuffer(gl_external_virtual_memory_buffer, buffer);
    gl_.glBufferData(gl_external_virtual_memory_buffer, static_cast<GLsizeiptr>(bytes), pages, usage);
    gl_.glBindBuffer(gl_external_virtual_memory_buffer, 0u);
    const uint32_t error = errors_.take();
    errors_.collect();
    return error;
}

bool GlBufferSlices::on_named_buffer_storage_mem(GLuint buffer, GLsizeiptr size, GLuint memory, GLuint64 offset)
{
    AV_SCOPE("GlBufferSlices::on_named_buffer_storage_mem");
    const GlBufferStores::Store imported{GlBufferStores::Kind::memory, 0u, size > 0 ? static_cast<uint64_t>(size) : 0u};
    const uint32_t              error = made(buffer, imported, memory, offset);
    if (error != 0u) errors_.record(error);
    return false;
}

bool GlBufferSlices::on_buffer_storage_mem(GLenum target, GLsizeiptr size, GLuint memory, GLuint64 offset)
{
    AV_SCOPE("GlBufferSlices::on_buffer_storage_mem");
    uint32_t buffer = 0u;
    if (!bindings_.bound(target, buffer)) errors_.record(gl_invalid_enum);
    else if (buffer == 0u) errors_.record(gl_invalid_operation);
    else return on_named_buffer_storage_mem(buffer, size, memory, offset);
    return false;
}

bool GlBufferSlices::on_delete_memory_objects(GLsizei count, const GLuint *memories)
{
    AV_SCOPE("GlBufferSlices::on_delete_memory_objects");
    for (GLsizei at = 0; memories != nullptr && at < count; at++) memories_.retire(memories[at]);
    memories_.reclaim(import_);
    return false;
}

bool GlBufferSlices::on_delete_buffers(GLsizei count, const GLuint *buffers)
{
    AV_SCOPE("GlBufferSlices::on_delete_buffers");
    for (GLsizei at = 0; buffers != nullptr && at < count; at++) memories_.leave(buffers[at]);
    book_.forget(count, buffers);
    bindings_.forget_buffers(count, buffers);
    buffers_.spare(count, buffers);
    return false;
}

bool GlBufferSlices::object_ready(uint32_t buffer)
{
    AV_SCOPE("GlBufferSlices::object_ready");
    if (gl_.glIsBuffer == nullptr || gl_.glBindBuffer == nullptr || gl_.glGetIntegerv == nullptr) return false;
    if (gl_.glIsBuffer(buffer) != 0u) return true;
    errors_.collect();
    GLint previous = 0;
    gl_.glGetIntegerv(gl_copy_write_buffer, &previous);
    gl_.glBindBuffer(gl_copy_write_buffer, buffer);
    gl_.glBindBuffer(gl_copy_write_buffer, static_cast<GLuint>(previous));
    const uint32_t error = errors_.take();
    errors_.collect();
    return error == 0u && gl_.glIsBuffer(buffer) != 0u;
}

bool GlBufferSlices::has_storage(uint32_t buffer)
{
    AV_SCOPE("GlBufferSlices::has_storage");
    auto *const query = gl_.glGetNamedBufferParameteriv != nullptr ? gl_.glGetNamedBufferParameteriv
                                                                   : gl_.glGetNamedBufferParameterivEXT;
    if (query == nullptr) return true;
    errors_.collect();
    GLint immutable = 1;
    query(buffer, gl_buffer_immutable_storage, &immutable);
    const uint32_t error = errors_.take();
    errors_.collect();
    return error != 0u || immutable != 0;
}

// A store the executor makes for a call of the guest's is recorded by the call's verdict, as the GL's own stores are.
uint32_t GlBufferSlices::made(uint32_t buffer, const GlBufferStores::Store &kept, uint32_t memory, uint64_t offset)
{
    AV_SCOPE("GlBufferSlices::made");
    if (book_.open(buffer, kept) != Status::ok) return gl_out_of_memory;
    const uint32_t error = store(buffer, kept.size_, memory, offset);
    book_.settle(error);
    return error;
}

uint32_t GlBufferSlices::store(uint32_t buffer, uint64_t bytes, uint32_t memory, uint64_t offset)
{
    AV_SCOPE("GlBufferSlices::store");
    const Status admitted = memories_.admit(buffer, memory, offset, bytes);
    if (admitted == Status::no_memory) return gl_out_of_memory;
    if (admitted == Status::not_supported) return gl_invalid_operation;
    if (admitted != Status::ok) return gl_invalid_value;
    if (gl_.glNamedBufferStorageMemEXT == nullptr) return gl_invalid_operation;
    errors_.collect();
    gl_.glNamedBufferStorageMemEXT(buffer, static_cast<GLsizeiptr>(bytes), memory, offset);
    const uint32_t error = errors_.take();
    errors_.collect();
    if (error != 0u) return error;
    const Status placed = memories_.place(buffer, memory, offset, bytes);
    return placed == Status::ok ? 0u : gl_out_of_memory;
}

}
