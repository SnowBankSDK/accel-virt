#include "core/log/driver_log.hpp"
#include "executor/eventfd_wake.hpp"
#include "executor/opengl/gl_batch_progress.hpp"
#include "executor/opengl/gl_buffer_bindings.hpp"
#include "executor/opengl/gl_buffer_slices.hpp"
#include "executor/opengl/gl_error_queue.hpp"
#include "executor/opengl/gl_upload_ring.hpp"
#include "executor/opengl/gl_memory_objects.hpp"
#include "executor/opengl/gl_pinned_pages.hpp"
#include "executor/opengl/gl_private_buffers.hpp"
#include "executor/opengl/gl_store_book.hpp"
#include "executor/shim/gl_host_import.hpp"
#include "executor/shim/gl_native_fences.hpp"
#include "harness/executor/lent_pages.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"
#include "harness/platform/mock_platform.hpp"
#include "proto/generated/glmem/glmem_protocol_ids.h"
#include "proto/generated/opengl/gl_real_dispatch.h"
#include "proto/submission/gl_error_word.hpp"
#include "proto/wire/guest_bytes.hpp"

#include <cstdint>

using av::GlBatchProgress;
using av::GlBufferSlices;
using av::GlErrorQueue;
using av::GlErrorWord;
using av::GlHostImport;
using av::GlMemoryObjects;

namespace {

constexpr std::uint32_t invalid_operation = 0x0502u;
constexpr std::uint32_t invalid_enum_kind = 0u, invalid_value_kind = 1u, invalid_operation_kind = 2u;
constexpr GLenum        array_buffer = 0x8892u;
constexpr GLenum        array_buffer_binding = 0x8894u;
constexpr GLenum        already_signalled = 0x911Au;
constexpr GLenum        timeout_expired = 0x911Bu;

std::uintptr_t next_sync = 0x1000u;
std::uint32_t  signalled_through = 0u;
std::uint32_t  driver_error = 0u;
std::uint32_t  error_on_store = 0u;
std::uint32_t  stored = 0u;
GLuint         stored_buffer = 0u;
GLsizeiptr     stored_size = 0;
GLuint         stored_memory = 0u;
GLuint64       stored_offset = 0u;
GLint          bound_buffer = 0;
GLenum         asked_binding = 0u;

GLsync make_sync(GLenum, GLbitfield)
{
    next_sync += 0x10u;
    return reinterpret_cast<GLsync>(next_sync);
}

GLenum wait_sync(GLsync sync, GLbitfield, GLuint64)
{
    return reinterpret_cast<std::uintptr_t>(sync) <= 0x1000u + 0x10u * signalled_through ? already_signalled
                                                                                       : timeout_expired;
}

void delete_sync(GLsync) {}

GLenum read_error()
{
    const std::uint32_t error = driver_error;
    driver_error = 0u;
    return error;
}

void storage_mem(GLuint buffer, GLsizeiptr size, GLuint memory, GLuint64 offset)
{
    stored++;
    stored_buffer = buffer;
    stored_size = size;
    stored_memory = memory;
    stored_offset = offset;
    driver_error = error_on_store;
}

void integer(GLenum pname, GLint *value)
{
    asked_binding = pname;
    *value = bound_buffer;
}

struct Rig {
    av::MockPlatform       platform;
    av::RecordingLog       sink;
    av::DriverLog          lines{sink, "gl: "};
    av::glproto::RealGl    gl;
    GlErrorWord            word;
    GlErrorQueue           errors{gl, word};
    GlHostImport           import;
    av::GlNativeFences     natives;
    av::EventfdWake        wake;
    GlBatchProgress        progress{gl, natives, wake};
    av::GuestBytes         guest;
    GlMemoryObjects        memories{platform, progress};
    av::LentPages          lent;
    av::GlBufferStores     stores{platform};
    av::GlPinnedPages      pins{platform};
    av::GlStoreBook        book{platform};
    av::GlBufferBindings   bindings{platform, gl, book};
    av::GlPrivateBuffers   privates{gl};
    GlBufferSlices         slices{memories, gl, bindings, import, progress, errors, privates, book, guest, lines};

    Rig()
    {
        next_sync = 0x1000u;
        signalled_through = 0u;
        driver_error = 0u;
        error_on_store = 0u;
        stored = 0u;
        bound_buffer = 0;
        asked_binding = 0u;
        gl.glFenceSync = make_sync;
        gl.glClientWaitSync = wait_sync;
        gl.glDeleteSync = delete_sync;
        gl.glGetError = read_error;
        gl.glNamedBufferStorageMemEXT = storage_mem;
        gl.glGetIntegerv = integer;
    }
};

}

namespace {

std::uint32_t guest_deleted = 0u;
GLuint        last_guest_deleted = 0u;

void guest_deletes(GLsizei count, const GLuint *names)
{
    guest_deleted += static_cast<std::uint32_t>(count);
    last_guest_deleted = names[count - 1];
}

}

TEST(gl_buffer_slices, installing_hooks_the_four_calls_it_judges_ahead_of_the_driver)
{ Rig rig;
  CHECK(rig.gl.av_hook_glBufferStorageMemEXT == nullptr);
  rig.slices.install();
  CHECK(rig.gl.av_hook_user == &rig.slices);
  CHECK(rig.gl.av_hook_glBufferStorageMemEXT != nullptr);
  CHECK(rig.gl.av_hook_glNamedBufferStorageMemEXT != nullptr);
  CHECK(rig.gl.av_hook_glDeleteMemoryObjectsEXT != nullptr);
  CHECK(rig.gl.av_hook_glDeleteBuffers != nullptr);
  CHECK(rig.gl.av_hook_glBufferSubData != nullptr);
  CHECK(rig.gl.av_hook_glNamedBufferSubData != nullptr);
  CHECK(rig.gl.av_hook_glNamedBufferSubDataEXT == rig.gl.av_hook_glNamedBufferSubData);
  CHECK(rig.slices.knows(av::glmemproto::kCmd_PlaceBufferSlice));
  CHECK(rig.slices.knows(av::glmemproto::kCmd_ForgetBufferSlice));
  CHECK(!rig.slices.knows(0x10001u));
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_buffer_slices, a_host_that_cannot_import_buffers_is_not_offered_to_place_any)
{ Rig rig;
  std::uint32_t supported = 7u;
  CHECK(rig.slices.on_QueryBufferSlicesGL(supported));
  CHECK_EQ(supported, 0u);
  CHECK(rig.progress.fences());
  CHECK(!rig.import.places_buffers());
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  std::uint32_t placed = 7u;
  CHECK(rig.slices.on_PlaceBufferSlice(3u, 7u, 0u, 0x1000u, 0u, placed));
  CHECK_EQ(placed, 0u);
  CHECK_EQ(rig.memories.placed(), 0u);
  CHECK_EQ(stored, 0u); }

TEST(gl_buffer_slices, a_named_buffer_stored_in_a_memory_is_placed_and_the_driver_is_told_the_same)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  CHECK_EQ(rig.memories.count(), 1u);
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x1000, 7u, 0x2000u));
  CHECK_EQ(stored, 1u);
  CHECK_EQ(stored_buffer, 3u);
  CHECK_EQ(stored_size, 0x1000);
  CHECK_EQ(stored_memory, 7u);
  CHECK_EQ(stored_offset, 0x2000u);
  CHECK_EQ(rig.memories.placed(), 1u);
  CHECK_EQ(rig.word.count(1u), 0u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_buffer_slices, a_store_outside_the_memory_or_of_nothing_or_into_unknown_memory_is_an_invalid_value)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x1000, 7u, 0x4000u));
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0, 7u, 0u));
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, -4, 7u, 0u));
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x1000, 9u, 0u));
  CHECK_EQ(rig.word.count(1u), 4u);
  CHECK_EQ(stored, 0u);
  CHECK_EQ(rig.memories.placed(), 0u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_buffer_slices, a_store_into_a_memory_shared_only_as_an_image_is_an_invalid_operation_the_driver_never_sees)
{ Rig rig;
  CHECK_EQ(rig.memories.add_image_only(7u, 0x4000u), av::Status::ok);
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x1000, 7u, 0u));
  CHECK_EQ(rig.word.count(2u), 1u);
  CHECK_EQ(rig.word.count(1u), 0u);
  CHECK_EQ(stored, 0u);
  CHECK_EQ(rig.memories.placed(), 0u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_buffer_slices, an_error_the_driver_raises_storing_a_buffer_is_recorded_and_places_nothing)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  error_on_store = invalid_operation;
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x1000, 7u, 0u));
  CHECK_EQ(rig.word.count(2u), 1u);
  CHECK_EQ(rig.memories.placed(), 0u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_buffer_slices, a_store_into_the_buffer_bound_to_a_target_goes_to_that_buffer)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  bound_buffer = 5;
  CHECK(!rig.slices.on_buffer_storage_mem(array_buffer, 0x800, 7u, 0u));
  CHECK_EQ(asked_binding, array_buffer_binding);
  CHECK_EQ(stored_buffer, 5u);
  CHECK_EQ(rig.memories.placed(), 1u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_buffer_slices, a_store_into_a_target_with_nothing_bound_or_into_no_buffer_target_never_reaches_the_driver)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  CHECK(!rig.slices.on_buffer_storage_mem(array_buffer, 0x800, 7u, 0u));
  CHECK_EQ(rig.word.count(invalid_operation_kind), 1u);
  bound_buffer = 5;
  CHECK(!rig.slices.on_buffer_storage_mem(0x1234u, 0x800, 7u, 0u));
  CHECK(!rig.slices.on_buffer_storage_mem(0x9160u, 0x800, 7u, 0u));
  CHECK_EQ(rig.word.count(invalid_enum_kind), 2u);
  CHECK_EQ(stored, 0u);
  CHECK_EQ(rig.memories.placed(), 0u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_buffer_slices, a_store_into_the_parameter_or_texture_buffer_is_held_to_the_memory_like_any_other)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  bound_buffer = 6;
  CHECK(!rig.slices.on_buffer_storage_mem(0x80EEu, 0x1000, 7u, 0x3800u));
  CHECK_EQ(asked_binding, 0x80EFu);
  CHECK_EQ(rig.word.count(invalid_value_kind), 1u);
  CHECK_EQ(stored, 0u);
  CHECK(!rig.slices.on_buffer_storage_mem(0x80EEu, 0x800, 7u, 0x3800u));
  CHECK_EQ(stored_buffer, 6u);
  CHECK_EQ(rig.memories.placed(), 1u);
  bound_buffer = 8;
  CHECK(!rig.slices.on_buffer_storage_mem(0x8C2Au, 0x800, 7u, 0u));
  CHECK_EQ(asked_binding, 0x8C2Au);
  CHECK_EQ(stored_buffer, 8u);
  CHECK_EQ(stored, 2u);
  CHECK_EQ(rig.memories.placed(), 2u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_buffer_slices, a_host_without_the_named_store_records_an_invalid_operation_and_places_nothing)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  rig.gl.glNamedBufferStorageMemEXT = nullptr;
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x1000, 7u, 0u));
  CHECK_EQ(rig.word.count(invalid_operation_kind), 1u);
  CHECK_EQ(rig.memories.placed(), 0u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_buffer_slices, a_buffer_deleted_or_forgotten_leaves_its_memory_and_the_driver_still_deletes_it)
{ Rig rig;
  rig.gl.glDeleteBuffers = guest_deletes;
  guest_deleted = 0u;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x1000, 7u, 0u));
  CHECK(!rig.slices.on_named_buffer_storage_mem(4u, 0x1000, 7u, 0x1000u));
  CHECK_EQ(rig.memories.placed(), 2u);
  const GLuint gone[] = {3u, 99u};
  CHECK(!rig.slices.on_delete_buffers(2, gone));
  CHECK_EQ(guest_deleted, 2u);
  CHECK_EQ(last_guest_deleted, 99u);
  CHECK_EQ(rig.memories.placed(), 1u);
  CHECK(!rig.slices.on_delete_buffers(0, gone));
  CHECK(!rig.slices.on_delete_buffers(2, nullptr));
  CHECK_EQ(guest_deleted, 2u);
  CHECK_EQ(rig.memories.placed(), 1u);
  CHECK(rig.slices.on_ForgetBufferSlice(4u));
  CHECK_EQ(rig.memories.placed(), 0u);
  CHECK(rig.slices.on_ForgetBufferSlice(4u));
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_buffer_slices, a_memory_deleted_is_kept_until_nothing_is_placed_in_it_and_the_gpu_has_passed_its_last_batch)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x1000, 7u, 0u));
  const GLuint memories[] = {7u};
  CHECK(!rig.slices.on_delete_memory_objects(1, memories));
  CHECK_EQ(rig.memories.count(), 1u);
  const GLuint buffers[] = {3u};
  CHECK(!rig.slices.on_delete_buffers(1, buffers));
  rig.memories.reclaim(rig.import);
  CHECK_EQ(rig.memories.count(), 1u);
  rig.progress.fence();
  signalled_through = 1u;
  CHECK(!rig.progress.settle());
  rig.memories.reclaim(rig.import);
  CHECK_EQ(rig.memories.count(), 0u);
  CHECK(rig.memories.invariants_hold()); }

TEST(gl_buffer_slices, retiring_a_memory_by_name_and_deleting_none_change_what_is_held_only_when_asked)
{ Rig rig;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  CHECK(!rig.slices.on_delete_memory_objects(1, nullptr));
  CHECK(!rig.slices.on_delete_memory_objects(0, nullptr));
  CHECK_EQ(rig.memories.count(), 1u);
  rig.memories.retire(7u);
  rig.progress.fence();
  signalled_through = 1u;
  CHECK(!rig.progress.settle());
  rig.memories.reclaim(rig.import);
  CHECK_EQ(rig.memories.count(), 0u);
  CHECK_EQ(rig.memories.add(8u, 0x1000u), av::Status::ok);
  rig.memories.destroy_all(rig.import);
  CHECK_EQ(rig.memories.count(), 0u);
  CHECK_EQ(rig.memories.placed(), 0u); }

namespace {

GLuint        made_buffer = 0u;
GLuint        filled_buffer = 0u;
std::uint8_t  filled[16] = {};
GLsizeiptr    filled_size = 0;
GLbitfield    filled_flags = 0xFFu;
GLuint        copied_from = 0u;
GLuint        copied_into = 0u;
GLintptr      copied_at = 0;
GLsizeiptr    copied_size = 0;
GLuint        given_back = 0u;
std::uint32_t write_calls = 0u;

void create_buffers(GLsizei, GLuint *names)
{
    write_calls++;
    names[0] = made_buffer;
}

void buffer_storage(GLuint buffer, GLsizeiptr size, const void *data, GLbitfield flags)
{
    write_calls++;
    filled_buffer = buffer;
    filled_size = size;
    filled_flags = flags;
    if (size <= static_cast<GLsizeiptr>(sizeof filled)) __builtin_memcpy(filled, data, static_cast<std::size_t>(size));
}

void copy_buffer(GLuint from, GLuint into, GLintptr, GLintptr at, GLsizeiptr size)
{
    write_calls++;
    copied_from = from;
    copied_into = into;
    copied_at = at;
    copied_size = size;
}

void delete_buffers(GLsizei, const GLuint *names)
{
    write_calls++;
    given_back = names[0];
}

}

TEST(gl_buffer_slices, a_slice_write_goes_through_a_staging_copy_the_gpu_runs_in_command_order)
{ Rig rig;
  write_calls = 0u;
  made_buffer = 77u;
  CHECK(rig.slices.knows(av::glmemproto::kCmd_WriteBuffer));
  const std::uint8_t data[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
  CHECK(rig.slices.on_WriteBuffer(5u, 16u, data, sizeof data));
  CHECK_EQ(write_calls, 0u);
  CHECK_EQ(rig.word.count(invalid_operation - GlErrorWord::first_error), 1u);
  rig.gl.glCreateBuffers = create_buffers;
  rig.gl.glNamedBufferStorage = buffer_storage;
  rig.gl.glCopyNamedBufferSubData = copy_buffer;
  rig.gl.glDeleteBuffers = delete_buffers;
  CHECK(rig.slices.on_WriteBuffer(5u, 16u, data, sizeof data));
  CHECK_EQ(write_calls, 4u);
  CHECK_EQ(filled_buffer, 77u);
  CHECK_EQ(filled_size, static_cast<GLsizeiptr>(sizeof data));
  CHECK_EQ(filled_flags, 0u);
  CHECK(__builtin_memcmp(filled, data, sizeof data) == 0);
  CHECK_EQ(copied_from, 77u);
  CHECK_EQ(copied_into, 5u);
  CHECK_EQ(copied_at, 16);
  CHECK_EQ(copied_size, static_cast<GLsizeiptr>(sizeof data));
  CHECK_EQ(given_back, 77u);
  CHECK(rig.slices.on_WriteBuffer(5u, 0u, data, 0u));
  CHECK_EQ(write_calls, 4u);
  CHECK(rig.slices.on_WriteBuffer(5u, ~std::uint64_t{0}, data, sizeof data));
  CHECK_EQ(write_calls, 4u);
  CHECK_EQ(rig.word.count(0x0501u - GlErrorWord::first_error), 1u);
  made_buffer = 0u;
  CHECK(rig.slices.on_WriteBuffer(5u, 0u, data, sizeof data));
  CHECK_EQ(write_calls, 5u);
  CHECK_EQ(rig.word.count(0x0505u - GlErrorWord::first_error), 1u); }

namespace {

struct RingCalls {
    std::uint32_t made = 0u;
    std::uint32_t deleted = 0u;
    GLuint        deleted_name = 0u;
    GLsizeiptr    ring_size = 0;
    GLbitfield    ring_flags = 0u;
    std::uint32_t filled = 0u;
    GLintptr      filled_at = -1;
    std::uint32_t copies = 0u;
    GLuint        copy_from = 0u;
    GLintptr      copy_read = -1;
    GLuint        copy_into = 0u;
    GLintptr      copy_at = -1;
    GLuint        next_name = 90u;
};

RingCalls ring_calls;

void ring_create(GLsizei, GLuint *names)
{
    ring_calls.made++;
    names[0] = ++ring_calls.next_name;
}

void ring_storage(GLuint, GLsizeiptr size, const void *, GLbitfield flags)
{
    ring_calls.ring_size = size;
    ring_calls.ring_flags = flags;
}

void ring_fill(GLuint, GLintptr at, GLsizeiptr, const void *)
{
    ring_calls.filled++;
    ring_calls.filled_at = at;
}

void ring_copy(GLuint from, GLuint into, GLintptr read, GLintptr at, GLsizeiptr)
{
    ring_calls.copies++;
    ring_calls.copy_from = from;
    ring_calls.copy_read = read;
    ring_calls.copy_into = into;
    ring_calls.copy_at = at;
}

void ring_delete(GLsizei, const GLuint *names)
{
    ring_calls.deleted++;
    ring_calls.deleted_name = names[0];
}

}

TEST(gl_buffer_slices, slice_writes_share_one_staging_ring_and_a_region_comes_back_only_after_its_fence_passes)
{ Rig rig;
  ring_calls = RingCalls{};
  rig.gl.glCreateBuffers = ring_create;
  rig.gl.glNamedBufferStorage = ring_storage;
  rig.gl.glNamedBufferSubData = ring_fill;
  rig.gl.glCopyNamedBufferSubData = ring_copy;
  rig.gl.glDeleteBuffers = ring_delete;
  static std::uint8_t data[av::GlUploadRing::largest] = {};
  CHECK(rig.slices.on_WriteBuffer(5u, 16u, data, 8u));
  CHECK_EQ(ring_calls.made, 1u);
  const GLuint ring = ring_calls.next_name;
  CHECK_EQ(ring_calls.ring_size, static_cast<GLsizeiptr>(av::GlUploadRing::ring_bytes));
  CHECK_EQ(ring_calls.ring_flags, 0x0100u);
  CHECK_EQ(ring_calls.filled_at, 0);
  CHECK_EQ(ring_calls.copy_from, ring);
  CHECK_EQ(ring_calls.copy_read, 0);
  CHECK_EQ(ring_calls.copy_into, 5u);
  CHECK_EQ(ring_calls.copy_at, 16);
  CHECK(rig.slices.on_WriteBuffer(6u, 0u, data, 300u));
  CHECK_EQ(ring_calls.made, 1u);
  CHECK_EQ(ring_calls.filled_at, static_cast<GLintptr>(av::GlUploadRing::alignment));
  for (std::uint32_t piece = 0u; piece < 3u; piece++)
      CHECK(rig.slices.on_WriteBuffer(5u, 0u, data, sizeof data));
  CHECK_EQ(ring_calls.made, 1u);
  CHECK_EQ(ring_calls.copies, 5u);
  CHECK_EQ(ring_calls.deleted, 0u);
  CHECK(rig.slices.on_WriteBuffer(5u, 0u, data, sizeof data));
  CHECK_EQ(ring_calls.made, 2u);
  CHECK_EQ(ring_calls.deleted, 1u);
  CHECK(ring_calls.deleted_name != ring);
  rig.progress.fence();
  CHECK(rig.slices.on_WriteBuffer(5u, 0u, data, sizeof data));
  CHECK_EQ(ring_calls.made, 3u);
  signalled_through = 1u;
  CHECK(!rig.progress.settle());
  CHECK(rig.slices.on_WriteBuffer(7u, 32u, data, 8u));
  CHECK_EQ(ring_calls.made, 3u);
  CHECK_EQ(ring_calls.copy_from, ring);
  CHECK_EQ(ring_calls.filled_at, 0);
  CHECK_EQ(ring_calls.copy_into, 7u);
  rig.slices.release();
  CHECK_EQ(ring_calls.deleted, 3u);
  CHECK_EQ(ring_calls.deleted_name, ring); }

TEST(gl_buffer_slices, a_guest_delete_naming_the_staging_ring_frees_the_guest_s_buffers_and_the_ring_stays)
{ Rig rig;
  ring_calls = RingCalls{};
  rig.gl.glCreateBuffers = ring_create;
  rig.gl.glNamedBufferStorage = ring_storage;
  rig.gl.glNamedBufferSubData = ring_fill;
  rig.gl.glCopyNamedBufferSubData = ring_copy;
  rig.gl.glDeleteBuffers = ring_delete;
  static std::uint8_t data[8] = {};
  CHECK(rig.slices.on_WriteBuffer(5u, 0u, data, sizeof data));
  const GLuint ring = ring_calls.next_name;
  CHECK(rig.privates.holds(ring));
  const GLuint sweep[] = {ring + 1u, ring, 0u};
  CHECK(!rig.slices.on_delete_buffers(3, sweep));
  CHECK_EQ(ring_calls.deleted, 1u);
  CHECK_EQ(ring_calls.deleted_name, ring + 1u);
  CHECK(rig.privates.holds(ring));
  CHECK(rig.slices.on_WriteBuffer(6u, 0u, data, sizeof data));
  CHECK_EQ(ring_calls.made, 1u);
  CHECK_EQ(ring_calls.copy_from, ring);
  rig.slices.forget();
  CHECK(!rig.privates.holds(ring));
  rig.slices.release();
  CHECK_EQ(ring_calls.deleted, 1u);
  CHECK(rig.privates.invariants_hold()); }

TEST(gl_buffer_slices, a_slice_write_naming_a_buffer_the_executor_made_is_an_invalid_operation_that_writes_nothing)
{ Rig rig;
  ring_calls = RingCalls{};
  rig.gl.glCreateBuffers = ring_create;
  rig.gl.glNamedBufferStorage = ring_storage;
  rig.gl.glNamedBufferSubData = ring_fill;
  rig.gl.glCopyNamedBufferSubData = ring_copy;
  rig.gl.glDeleteBuffers = ring_delete;
  static std::uint8_t data[8] = {};
  CHECK(rig.slices.on_WriteBuffer(5u, 0u, data, sizeof data));
  const GLuint ring = ring_calls.next_name;
  CHECK(rig.privates.holds(ring));
  const RingCalls before = ring_calls;
  CHECK(rig.slices.on_WriteBuffer(ring, 0u, data, sizeof data));
  CHECK_EQ(ring_calls.copies, before.copies);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 1u);
  rig.slices.forget();
  rig.slices.release(); }


namespace {

using Kind = av::GlBufferStores::Kind;

struct InPlace {
    std::uint32_t calls = 0u;
    GLuint        buffer = 0u;
    GLintptr      at = -1;
    GLsizeiptr    size = -1;
};

InPlace in_place;

// The ring's names start above the guest's in these rows, so a fill of the ring is no write in place.
void sub_data_into(GLuint buffer, GLintptr at, GLsizeiptr size, const void *)
{
    if (buffer > ring_calls.next_name - 8u) return;
    in_place.calls++;
    in_place.buffer = buffer;
    in_place.at = at;
    in_place.size = size;
}

void with_ring(Rig &rig)
{
    ring_calls = RingCalls{};
    in_place = InPlace{};
    rig.gl.glCreateBuffers = ring_create;
    rig.gl.glNamedBufferStorage = ring_storage;
    rig.gl.glNamedBufferSubData = sub_data_into;
    rig.gl.glCopyNamedBufferSubData = ring_copy;
    rig.gl.glDeleteBuffers = ring_delete;
}

void recorded(Rig &rig, GLuint buffer, Kind kind, std::uint32_t flags)
{
    CHECK_EQ(rig.book.open(buffer, av::GlBufferStores::Store{kind, flags, 64u}), av::Status::ok);
    rig.book.settle(0u);
}

}

TEST(gl_buffer_slices, the_application_s_sub_data_into_storage_made_without_dynamic_storage_is_refused_before_the_driver)
{ Rig rig;
  with_ring(rig);
  recorded(rig, 3u, Kind::storage, 0x0002u);
  recorded(rig, 4u, Kind::storage, 0x0102u);
  recorded(rig, 5u, Kind::data, 0x0103u);
  recorded(rig, 6u, Kind::memory, 0u);
  const std::uint8_t data[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
  CHECK(!rig.slices.on_named_buffer_sub_data(3u, 0, sizeof data, data));
  CHECK_EQ(rig.word.count(invalid_operation_kind), 1u);
  CHECK(rig.slices.on_named_buffer_sub_data(4u, 0, sizeof data, data));
  CHECK(rig.slices.on_named_buffer_sub_data(5u, 0, sizeof data, data));
  CHECK(rig.slices.on_named_buffer_sub_data(6u, 0, sizeof data, data));
  CHECK(rig.slices.on_named_buffer_sub_data(9u, 0, sizeof data, data));
  CHECK_EQ(rig.word.count(invalid_operation_kind), 1u);
  CHECK_EQ(in_place.calls, 0u);
  CHECK_EQ(ring_calls.copies, 0u);
  bound_buffer = 3;
  CHECK(!rig.slices.on_buffer_sub_data(array_buffer, 0, sizeof data, data));
  CHECK_EQ(asked_binding, array_buffer_binding);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 2u);
  rig.bindings.bind(array_buffer, 4u);
  CHECK(rig.slices.on_buffer_sub_data(array_buffer, 0, sizeof data, data));
  rig.bindings.bind(array_buffer, 0u);
  CHECK(rig.slices.on_buffer_sub_data(array_buffer, 0, sizeof data, data));
  CHECK(rig.slices.on_buffer_sub_data(0x1234u, 0, sizeof data, data));
  CHECK_EQ(rig.word.count(invalid_operation_kind), 2u);
  CHECK_EQ(rig.word.count(invalid_value_kind), 0u); }

TEST(gl_buffer_slices, the_application_s_sub_data_into_a_slice_is_copied_in_as_its_flags_allow_and_a_pin_takes_it_itself)
{ Rig rig;
  with_ring(rig);
  recorded(rig, 3u, Kind::slice, 0x0102u);
  recorded(rig, 4u, Kind::slice, 0x0002u);
  recorded(rig, 5u, Kind::pinned, 0x0103u);
  const std::uint8_t data[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
  CHECK(!rig.slices.on_named_buffer_sub_data(3u, 16, sizeof data, data));
  CHECK_EQ(ring_calls.copies, 1u);
  CHECK_EQ(ring_calls.copy_into, 3u);
  CHECK_EQ(ring_calls.copy_at, 16);
  CHECK(!rig.slices.on_named_buffer_sub_data(4u, 0, sizeof data, data));
  CHECK_EQ(rig.word.count(invalid_operation_kind), 1u);
  CHECK_EQ(ring_calls.copies, 1u);
  CHECK(rig.slices.on_named_buffer_sub_data(5u, 56, sizeof data, data));
  CHECK_EQ(ring_calls.copies, 1u);
  CHECK(!rig.slices.on_named_buffer_sub_data(3u, 56, sizeof data, data));
  CHECK_EQ(ring_calls.copies, 2u);
  CHECK_EQ(ring_calls.copy_into, 3u);
  CHECK_EQ(ring_calls.copy_at, 56);
  CHECK(!rig.slices.on_named_buffer_sub_data(3u, 57, sizeof data, data));
  CHECK(!rig.slices.on_named_buffer_sub_data(3u, -1, sizeof data, data));
  CHECK(!rig.slices.on_named_buffer_sub_data(3u, 0, -1, data));
  CHECK(!rig.slices.on_named_buffer_sub_data(3u, 65, 0, data));
  CHECK_EQ(rig.word.count(invalid_value_kind), 4u);
  CHECK(!rig.slices.on_named_buffer_sub_data(3u, 64, 0, data));
  CHECK(!rig.slices.on_named_buffer_sub_data(3u, 0, sizeof data, nullptr));
  CHECK_EQ(ring_calls.copies, 2u);
  CHECK_EQ(rig.word.count(invalid_value_kind), 4u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 1u);
  CHECK_EQ(in_place.calls, 0u);
  rig.slices.release(); }

TEST(gl_buffer_slices, the_icd_s_own_bytes_are_written_whatever_flags_the_application_gave_the_storage)
{ Rig rig;
  with_ring(rig);
  recorded(rig, 3u, Kind::storage, 0x0002u);
  recorded(rig, 4u, Kind::data, 0x0103u);
  recorded(rig, 5u, Kind::slice, 0x0002u);
  recorded(rig, 6u, Kind::pinned, 0x0103u);
  recorded(rig, 7u, Kind::memory, 0u);
  const std::uint8_t data[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
  CHECK(rig.slices.on_WriteBuffer(3u, 8u, data, sizeof data));
  CHECK_EQ(in_place.calls, 1u);
  CHECK_EQ(in_place.buffer, 3u);
  CHECK_EQ(in_place.at, 8);
  CHECK_EQ(in_place.size, static_cast<GLsizeiptr>(sizeof data));
  CHECK(rig.slices.on_WriteBuffer(4u, 0u, data, sizeof data));
  CHECK_EQ(in_place.calls, 2u);
  CHECK_EQ(in_place.buffer, 4u);
  CHECK(rig.slices.on_WriteBuffer(6u, 0u, data, sizeof data));
  CHECK_EQ(in_place.calls, 3u);
  CHECK_EQ(in_place.buffer, 6u);
  CHECK_EQ(ring_calls.copies, 0u);
  const GLuint copied[] = {5u, 7u, 8u};
  for (std::uint32_t at = 0u; at < 3u; at++) {
      CHECK(rig.slices.on_WriteBuffer(copied[at], 0u, data, sizeof data));
      CHECK_EQ(ring_calls.copies, at + 1u);
      CHECK_EQ(ring_calls.copy_into, copied[at]);
  }
  CHECK_EQ(in_place.calls, 3u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 0u);
  rig.gl.glNamedBufferSubData = nullptr;
  CHECK(rig.slices.on_WriteBuffer(3u, 0u, data, sizeof data));
  CHECK_EQ(rig.word.count(invalid_operation_kind), 1u);
  CHECK_EQ(in_place.calls, 3u);
  rig.slices.release(); }

namespace av {

struct GlHostImportProbe {
    static void place_buffers(GlHostImport &import) { import.buffers_ = true; }
    static void pin_pages(GlHostImport &import, bool pins) { import.pins_ = pins; }
};

}

namespace {

GLuint next_private = 40u;

void make_private(GLsizei, GLuint *names) { names[0] = next_private++; }

void delete_private(GLsizei, const GLuint *) {}

GLboolean is_buffer(GLuint) { return 1u; }

void bind_any(GLenum, GLuint) {}

void mutable_storage(GLuint, GLenum, GLint *value) { *value = 0; }

}

TEST(gl_buffer_slices, a_slice_placement_naming_a_buffer_the_executor_made_places_nothing_in_it)
{ Rig rig;
  av::GlHostImportProbe::place_buffers(rig.import);
  rig.gl.glCreateBuffers = make_private;
  rig.gl.glDeleteBuffers = delete_private;
  rig.gl.glIsBuffer = is_buffer;
  rig.gl.glBindBuffer = bind_any;
  rig.gl.glGetNamedBufferParameteriv = mutable_storage;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  GLuint scratch = 0u;
  CHECK(rig.privates.make(scratch));
  std::uint32_t placed = 7u;
  CHECK(rig.slices.on_PlaceBufferSlice(scratch, 7u, 0u, 4u, 0u, placed));
  CHECK_EQ(placed, 0u);
  CHECK_EQ(stored, 0u);
  CHECK_EQ(rig.memories.placed(), 0u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 0u);
  CHECK(rig.slices.on_PlaceBufferSlice(3u, 7u, 0u, 0x1000u, 0u, placed));
  CHECK_EQ(placed, 1u);
  CHECK_EQ(stored_buffer, 3u);
  CHECK_EQ(rig.memories.placed(), 1u);
  CHECK(rig.memories.invariants_hold());
  CHECK(rig.privates.invariants_hold()); }

// The import places buffers only where its GL takes the host's dma-bufs as memory objects (GlHostImport), so a GL that
// would refuse every block the guest lends offers no slices.
TEST(gl_buffer_slices, slices_are_offered_only_where_the_gl_places_buffers_in_the_memory_the_guest_lends)
{ Rig rig;
  std::uint32_t supported = 7u;
  CHECK(!rig.import.places_buffers());
  CHECK(rig.slices.on_QueryBufferSlicesGL(supported));
  CHECK_EQ(supported, 0u);
  av::GlHostImportProbe::place_buffers(rig.import);
  CHECK(rig.import.places_buffers());
  CHECK(rig.slices.on_QueryBufferSlicesGL(supported));
  CHECK_EQ(supported, 1u);
  rig.import.give_back();
  CHECK(!rig.import.places_buffers());
  CHECK(rig.slices.on_QueryBufferSlicesGL(supported));
  CHECK_EQ(supported, 0u); }

TEST(gl_buffer_slices, the_errors_since_a_mark_answer_only_what_the_driver_raised_after_it_and_stay_published)
{ Rig rig;
  driver_error = invalid_operation;
  CHECK(rig.slices.on_MarkGlErrors());
  CHECK_EQ(rig.word.count(invalid_operation_kind), 1u);
  std::uint32_t error = 1u;
  CHECK(rig.slices.on_ErrorsSinceMark(error));
  CHECK_EQ(error, 0u);
  driver_error = invalid_operation;
  CHECK(rig.slices.on_ErrorsSinceMark(error));
  CHECK_EQ(error, invalid_operation);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 2u);
  CHECK_EQ(rig.word.count(invalid_value_kind), 0u);
  CHECK(rig.memories.invariants_hold()); }

namespace {

GLint storage_immutable = 0;
GLint storage_flags = 0;
GLint storage_size = 0;
GLuint known_buffer = 0u;

GLboolean known_as_buffer(GLuint buffer) { return buffer == known_buffer ? 1u : 0u; }

void buffer_parameter(GLuint, GLenum pname, GLint *value)
{
    *value = pname == 0x821Fu ? storage_immutable : pname == 0x8764u ? storage_size : storage_flags;
}

struct Answer {
    std::uint32_t state = 9u;
    std::uint32_t flags = 9u;
    std::uint64_t size = 9u;
    std::uint32_t refused = 9u;
};

Answer storage_of(GlBufferSlices &slices, std::uint32_t buffer)
{
    Answer answer;
    CHECK(slices.on_BufferStorageState(buffer, answer.state, answer.flags, answer.size, answer.refused));
    return answer;
}

// A GL that holds every store as immutable storage with the dynamic storage the executor adds, as a memory object
// store and a store of the ICD's are held.
void held_as_dynamic(GLuint, GLenum pname, GLint *value)
{
    *value = pname == 0x821Fu ? 1 : pname == 0x8764u ? 0x1000 : 0x0100;
}

}

TEST(gl_buffer_slices, a_buffer_no_store_call_made_is_answered_as_the_gl_holds_it_and_the_queries_raise_nothing_published)
{ Rig rig;
  Answer answer = storage_of(rig.slices, 5u);
  CHECK_EQ(answer.state, 0u);
  CHECK_EQ(answer.flags, 0u);
  CHECK_EQ(answer.size, 0u);
  CHECK_EQ(answer.refused, 0u);
  rig.gl.glIsBuffer = known_as_buffer;
  rig.gl.glGetNamedBufferParameterivEXT = buffer_parameter;
  known_buffer = 5u;
  storage_immutable = 1;
  storage_flags = 0x0142;
  storage_size = 0x300;
  driver_error = invalid_operation;
  answer = storage_of(rig.slices, 5u);
  CHECK_EQ(answer.state, 2u);
  CHECK_EQ(answer.flags, 0x0142u);
  CHECK_EQ(answer.size, 0x300u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 1u);
  rig.gl.glGetNamedBufferParameteriv = buffer_parameter;
  storage_immutable = 0;
  storage_flags = 0x0103;
  storage_size = -1;
  answer = storage_of(rig.slices, 5u);
  CHECK_EQ(answer.state, 1u);
  CHECK_EQ(answer.flags, 0x0103u);
  CHECK_EQ(answer.size, 0u);
  answer = storage_of(rig.slices, 6u);
  CHECK_EQ(answer.state, 0u);
  CHECK_EQ(answer.flags, 0u);
  known_buffer = 6u;
  rig.gl.glGetNamedBufferParameteriv = [](GLuint, GLenum, GLint *) { driver_error = invalid_operation; };
  answer = storage_of(rig.slices, 6u);
  CHECK_EQ(answer.state, 0u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 1u);
  rig.gl.glCreateBuffers = make_private;
  rig.gl.glDeleteBuffers = delete_private;
  GLuint scratch = 0u;
  CHECK(rig.privates.make(scratch));
  known_buffer = scratch;
  rig.gl.glGetNamedBufferParameteriv = buffer_parameter;
  CHECK_EQ(storage_of(rig.slices, scratch).state, 0u);
  CHECK(rig.privates.invariants_hold()); }

TEST(gl_buffer_slices, a_memory_object_store_is_answered_as_one_with_no_flags_whatever_the_gl_holds)
{ Rig rig;
  rig.gl.glIsBuffer = is_buffer;
  rig.gl.glGetNamedBufferParameteriv = held_as_dynamic;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x800, 7u, 0u));
  const Answer answer = storage_of(rig.slices, 3u);
  CHECK_EQ(answer.state, 3u);
  CHECK_EQ(answer.flags, 0u);
  CHECK_EQ(answer.size, 0x800u);
  CHECK_EQ(answer.refused, 0u);
  CHECK(rig.book.invariants_hold()); }

TEST(gl_buffer_slices, a_refused_store_leaves_the_store_before_it_and_is_reported_refused_until_one_is_taken)
{ Rig rig;
  rig.gl.glIsBuffer = is_buffer;
  rig.gl.glGetNamedBufferParameteriv = held_as_dynamic;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x800, 7u, 0u));
  error_on_store = invalid_operation;
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x400, 7u, 0u));
  Answer answer = storage_of(rig.slices, 3u);
  CHECK_EQ(answer.state, 3u);
  CHECK_EQ(answer.size, 0x800u);
  CHECK_EQ(answer.refused, 1u);
  CHECK(!rig.slices.on_named_buffer_storage_mem(4u, 0, 7u, 0u));
  answer = storage_of(rig.slices, 4u);
  CHECK_EQ(answer.state, 2u);
  CHECK_EQ(answer.flags, 0x0100u);
  CHECK_EQ(answer.refused, 1u);
  error_on_store = 0u;
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x400, 7u, 0u));
  answer = storage_of(rig.slices, 3u);
  CHECK_EQ(answer.size, 0x400u);
  CHECK_EQ(answer.refused, 0u);
  CHECK(rig.book.invariants_hold()); }

TEST(gl_buffer_slices, a_placed_slice_is_answered_with_the_flags_the_application_gave_and_a_refused_one_is_no_store)
{ Rig rig;
  av::GlHostImportProbe::place_buffers(rig.import);
  rig.gl.glIsBuffer = is_buffer;
  rig.gl.glBindBuffer = bind_any;
  rig.gl.glGetNamedBufferParameteriv = mutable_storage;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  std::uint32_t placed = 0u;
  CHECK(rig.slices.on_PlaceBufferSlice(3u, 7u, 0u, 0x1000u, 0x0042u, placed));
  CHECK_EQ(placed, 1u);
  rig.gl.glGetNamedBufferParameteriv = held_as_dynamic;
  Answer answer = storage_of(rig.slices, 3u);
  CHECK_EQ(answer.state, 2u);
  CHECK_EQ(answer.flags, 0x0042u);
  CHECK_EQ(answer.size, 0x1000u);
  CHECK_EQ(answer.refused, 0u);
  rig.gl.glGetNamedBufferParameteriv = mutable_storage;
  error_on_store = invalid_operation;
  CHECK(rig.slices.on_PlaceBufferSlice(4u, 7u, 0u, 0x1000u, 0x0042u, placed));
  CHECK_EQ(placed, 0u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 0u);
  rig.gl.glGetNamedBufferParameteriv = buffer_parameter;
  storage_immutable = 0;
  storage_flags = 0x0103;
  storage_size = 0;
  answer = storage_of(rig.slices, 4u);
  CHECK_EQ(answer.state, 1u);
  CHECK_EQ(answer.refused, 0u);
  CHECK(rig.book.invariants_hold()); }

TEST(gl_buffer_slices, a_deleted_buffer_has_no_store_recorded_and_its_refusals_are_forgotten)
{ Rig rig;
  rig.gl.glIsBuffer = is_buffer;
  rig.gl.glGetNamedBufferParameteriv = held_as_dynamic;
  CHECK_EQ(rig.memories.add(7u, 0x4000u), av::Status::ok);
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x800, 7u, 0u));
  error_on_store = invalid_operation;
  CHECK(!rig.slices.on_named_buffer_storage_mem(3u, 0x400, 7u, 0u));
  const GLuint gone[] = {3u};
  CHECK(!rig.slices.on_delete_buffers(1, gone));
  rig.gl.glIsBuffer = known_as_buffer;
  known_buffer = 0u;
  const Answer answer = storage_of(rig.slices, 3u);
  CHECK_EQ(answer.state, 0u);
  CHECK_EQ(answer.refused, 0u);
  CHECK(rig.book.invariants_hold()); }

namespace {

std::uint32_t storage_queries = 0u;

void counted_dynamic(GLuint buffer, GLenum pname, GLint *value)
{
    storage_queries++;
    held_as_dynamic(buffer, pname, value);
}

}

namespace {

constexpr GLenum pinned_target = 0x9160u;
constexpr GLenum static_draw = 0x88E4u;

struct PinCall {
    std::uint32_t calls = 0u;
    GLenum        target = 0u;
    GLuint        bound = 0u;
    GLsizeiptr    size = 0;
    const void   *data = nullptr;
    GLenum        usage = 0u;
};

PinCall       pin_call;
GLuint        pinned_bound = 0u;
std::uint32_t error_on_pin = 0u;

void bind_pinned(GLenum target, GLuint buffer)
{
    if (target == pinned_target) pinned_bound = buffer;
    else if (buffer != 0u) known_buffer = buffer;
}

void pin_data(GLenum target, GLsizeiptr size, const void *data, GLenum usage)
{
    pin_call.calls++;
    pin_call.target = target;
    pin_call.bound = pinned_bound;
    pin_call.size = size;
    pin_call.data = data;
    pin_call.usage = usage;
    driver_error = error_on_pin;
}

// A context of a share group whose GL has AMD_pinned_memory, with the lent piece 1 imported as memory 7 and given back
// by the guest, so that only the session's reference holds it.
av::SourceMemory &pinning(Rig &rig)
{
    rig.book.join(rig.stores, &rig.pins);
    CHECK(rig.pins.join(rig.progress));
    av::GlHostImportProbe::pin_pages(rig.import, true);
    rig.gl.glIsBuffer = known_as_buffer;
    rig.gl.glBindBuffer = bind_pinned;
    rig.gl.glBufferData = pin_data;
    rig.gl.glGetNamedBufferParameteriv = counted_dynamic;
    known_buffer = 0u;
    pin_call = PinCall{};
    pinned_bound = 0u;
    error_on_pin = 0u;
    av::SourceMemory &pages = rig.lent.take(1u);
    rig.lent.give_back(1u);
    CHECK_EQ(rig.memories.add_pages(7u, pages), av::Status::ok);
    return pages;
}

}

TEST(gl_buffer_slices, a_pin_is_the_host_gl_s_own_pin_of_its_mapping_of_the_pages_and_is_answered_as_glBufferData_storage)
{ Rig rig;
  av::SourceMemory &pages = pinning(rig);
  CHECK(rig.slices.on_PinBuffer(3u, 7u, 0x100u, 0x800u, static_draw));
  CHECK_EQ(known_buffer, 3u);
  CHECK_EQ(pin_call.calls, 1u);
  CHECK_EQ(pin_call.target, pinned_target);
  CHECK_EQ(pin_call.bound, 3u);
  CHECK_EQ(pin_call.size, 0x800);
  CHECK(pin_call.data == pages.pointer() + 0x100u);
  CHECK_EQ(pin_call.usage, static_draw);
  CHECK_EQ(pinned_bound, 0u);
  CHECK_EQ(stored, 0u);
  CHECK_EQ(rig.memories.placed(), 0u);
  CHECK_EQ(rig.pins.pinned(), 1u);
  CHECK_EQ(pages.references(), 2u);
  storage_queries = 0u;
  const Answer answer = storage_of(rig.slices, 3u);
  CHECK_EQ(answer.state, 4u);
  CHECK_EQ(answer.flags, 0x0103u);
  CHECK_EQ(answer.size, 0x800u);
  CHECK_EQ(answer.refused, 0u);
  CHECK_EQ(storage_queries, 0u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 0u);
  rig.memories.retire(7u);
  pages.owner()->release(pages);
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 0u);
  recorded(rig, 3u, Kind::data, 0x0103u);
  CHECK_EQ(rig.pins.pinned(), 0u);
  rig.pins.reclaim();
  CHECK_EQ(rig.lent.unmapped(), 1u);
  CHECK(rig.pins.invariants_hold());
  CHECK(rig.book.invariants_hold()); }

TEST(gl_buffer_slices, pinning_a_buffer_again_or_deleting_it_gives_its_pages_back)
{ Rig rig;
  av::SourceMemory &pages = pinning(rig);
  CHECK(rig.slices.on_PinBuffer(3u, 7u, 0u, 0x800u, static_draw));
  CHECK(rig.slices.on_PinBuffer(3u, 7u, 0x800u, 0x800u, static_draw));
  CHECK_EQ(pin_call.calls, 2u);
  CHECK_EQ(rig.pins.pinned(), 1u);
  CHECK_EQ(rig.pins.ending(), 1u);
  CHECK_EQ(pages.references(), 3u);
  rig.pins.reclaim();
  CHECK_EQ(pages.references(), 2u);
  const GLuint gone[] = {3u};
  CHECK(!rig.slices.on_delete_buffers(1, gone));
  CHECK_EQ(rig.pins.pinned(), 0u);
  rig.pins.reclaim();
  CHECK_EQ(pages.references(), 1u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 0u);
  CHECK(rig.pins.invariants_hold()); }

TEST(gl_buffer_slices, a_pin_the_host_cannot_make_is_an_invalid_operation_that_leaves_the_buffer_and_the_pages_as_they_were)
{ Rig rig;
  av::SourceMemory &pages = pinning(rig);
  rig.gl.glCreateBuffers = make_private;
  rig.gl.glDeleteBuffers = delete_private;
  CHECK_EQ(rig.memories.add(8u, 0x4000u), av::Status::ok);
  recorded(rig, 3u, Kind::storage, 0x0042u);
  known_buffer = 3u;
  CHECK(rig.slices.on_PinBuffer(3u, 0x1'0000'0007ull, 0u, 0x800u, static_draw));
  CHECK(rig.slices.on_PinBuffer(3u, 7u, 0u, 0u, static_draw));
  CHECK(rig.slices.on_PinBuffer(3u, 7u, 0u, 0x8000'0000'0000'0000ull, static_draw));
  CHECK(rig.slices.on_PinBuffer(3u, 7u, 0x3800u, 0x1000u, static_draw));
  CHECK(rig.slices.on_PinBuffer(3u, 8u, 0u, 0x800u, static_draw));
  CHECK(rig.slices.on_PinBuffer(3u, 9u, 0u, 0x800u, static_draw));
  GLuint scratch = 0u;
  CHECK(rig.privates.make(scratch));
  CHECK(rig.slices.on_PinBuffer(scratch, 7u, 0u, 0x800u, static_draw));
  rig.gl.glIsBuffer = [](GLuint) -> GLboolean { return 0u; };
  CHECK(rig.slices.on_PinBuffer(4u, 7u, 0u, 0x800u, static_draw));
  rig.gl.glIsBuffer = known_as_buffer;
  known_buffer = 3u;
  av::GlHostImportProbe::pin_pages(rig.import, false);
  CHECK(rig.slices.on_PinBuffer(3u, 7u, 0u, 0x800u, static_draw));
  av::GlHostImportProbe::pin_pages(rig.import, true);
  CHECK_EQ(pin_call.calls, 0u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 9u);
  CHECK_EQ(pages.references(), 1u);
  error_on_pin = 0x0505u;
  CHECK(rig.slices.on_PinBuffer(3u, 7u, 0u, 0x800u, static_draw));
  CHECK_EQ(pin_call.calls, 1u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 10u);
  CHECK_EQ(rig.word.count(5u), 0u);
  CHECK_EQ(pages.references(), 1u);
  CHECK_EQ(rig.pins.pinned(), 0u);
  const Answer answer = storage_of(rig.slices, 3u);
  CHECK_EQ(answer.state, 2u);
  CHECK_EQ(answer.flags, 0x0042u);
  CHECK_EQ(answer.refused, 1u);
  rig.memories.retire(7u);
  error_on_pin = 0u;
  CHECK(rig.slices.on_PinBuffer(3u, 7u, 0u, 0x800u, static_draw));
  CHECK_EQ(pin_call.calls, 1u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 11u);
  CHECK_EQ(rig.word.count(invalid_value_kind), 0u);
  CHECK(rig.pins.invariants_hold());
  CHECK(rig.book.invariants_hold()); }

TEST(gl_buffer_slices, a_context_outside_a_share_group_has_nothing_to_keep_pinned_pages_and_pins_nothing)
{ Rig rig;
  av::SourceMemory &pages = pinning(rig);
  rig.book.part();
  CHECK(rig.slices.on_PinBuffer(3u, 7u, 0u, 0x800u, static_draw));
  CHECK_EQ(pin_call.calls, 0u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 1u);
  CHECK_EQ(pages.references(), 1u);
  CHECK(rig.book.invariants_hold()); }

TEST(gl_buffer_slices, a_store_s_data_goes_into_the_store_the_gl_took_and_a_refused_store_s_goes_nowhere)
{ Rig rig;
  with_ring(rig);
  CHECK(rig.slices.knows(av::glmemproto::kCmd_StoreData));
  const std::uint8_t data[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
  CHECK(rig.slices.on_StoreData(0u, data, sizeof data));
  CHECK_EQ(in_place.calls, 0u);
  recorded(rig, 3u, Kind::data, 0x0103u);
  CHECK(rig.slices.on_StoreData(8u, data, sizeof data));
  CHECK_EQ(in_place.calls, 1u);
  CHECK_EQ(in_place.buffer, 3u);
  CHECK_EQ(in_place.at, 8);
  CHECK_EQ(in_place.size, static_cast<GLsizeiptr>(sizeof data));
  CHECK_EQ(rig.book.open(3u, av::GlBufferStores::Store{Kind::storage, 0u, 64u}), av::Status::ok);
  rig.book.settle(invalid_operation);
  CHECK(rig.slices.on_StoreData(0u, data, sizeof data));
  CHECK_EQ(in_place.calls, 1u);
  recorded(rig, 4u, Kind::storage, 0u);
  CHECK(rig.slices.on_StoreData(16u, data, sizeof data));
  CHECK_EQ(in_place.calls, 2u);
  CHECK_EQ(in_place.buffer, 4u);
  CHECK(rig.slices.on_StoreData(~std::uint64_t{0}, data, sizeof data));
  CHECK_EQ(rig.word.count(invalid_value_kind), 1u);
  const std::uint32_t deleted[] = {4u};
  rig.book.forget(1, deleted);
  CHECK(rig.slices.on_StoreData(0u, data, sizeof data));
  recorded(rig, 5u, Kind::slice, 0x0002u);
  CHECK(rig.slices.on_StoreData(0u, data, sizeof data));
  CHECK_EQ(ring_calls.copies, 1u);
  CHECK_EQ(ring_calls.copy_into, 5u);
  CHECK_EQ(in_place.calls, 2u);
  CHECK_EQ(rig.word.count(invalid_operation_kind), 0u);
  rig.slices.release(); }
