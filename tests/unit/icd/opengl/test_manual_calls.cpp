#include "harness/framework/test_registry.hpp"
#include "proto/resources/allocation_descriptor.hpp"
#include "proto/resources/allocation_kind.hpp"
#include "proto/resources/scanout_target.hpp"
#include "proto/resources/shared_object_kind.hpp"
#include "proto/resources/shared_object_record.hpp"
#include "proto/resources/surface_layout.hpp"
#include "proto/submission/command_header.hpp"
#include "proto/wire/wire_reader.hpp"
#include "harness/icd/gl_context_rig.hpp"
#include "harness/icd/gl_icd_rig.hpp"
#include "harness/icd/recording_thread_lock.hpp"
#include "harness/icd/scripted_thread_slot.hpp"
#include "icd/opengl/buffer_pieces.hpp"
#include "icd/opengl/buffer_shadows.hpp"
#include "icd/opengl/client_vertex_state.hpp"
#include "icd/opengl/current_contexts.hpp"
#include "icd/opengl/gl_context_table.hpp"
#include "icd/opengl/gl_extension_policy.hpp"
#include "icd/opengl/gl_entry_points.hpp"
#include "icd/opengl/gl_external_objects.hpp"
#include "icd/opengl/gl_error_query.hpp"
#include "icd/opengl/guest_gl_context.hpp"
#include "icd/opengl/pinned_buffers.hpp"
#include "icd/opengl/manual_calls.hpp"
#include "icd/opengl/sync_wait_probe.hpp"
#include "icd/opengl/sliced_buffers.hpp"
#include "icd/opengl/buffer_mapping.hpp"
#include "proto/submission/command_header.hpp"
#include "proto/wire/wire_reader.hpp"

#include "proto/generated/glmem/glmem_protocol_ids.h"

#include "gl_icd_entries.h"
#include "gl_protocol_ids.h"

#include <cstdint>
#include <cstring>

using av::GlIcdRig;
using av::glicd::ManualCalls;
using av::glicd::SyncWaitProbe;
namespace gen = av::glicd::generated;
namespace ids = av::glproto;
namespace glmem = av::glmemproto;

namespace {

constexpr GLenum gl_invalid_enum = 0x0500u, gl_invalid_value = 0x0501u, gl_invalid_operation = 0x0502u;
constexpr GLenum array_buffer = 0x8892u, element_array_buffer = 0x8893u, pixel_pack_buffer = 0x88EBu;
constexpr GLenum gl_triangles = 0x0004u, gl_unsigned_short = 0x1403u, gl_float = 0x1406u;
constexpr GLenum gl_read_write = 0x88BAu, gl_buffer_map_pointer = 0x88BDu;

constexpr std::uint32_t storage_none = 0u, storage_mutable = 1u, storage_immutable = 2u;

void answer_size(av::ScriptedHost &host, std::int64_t size)
{
    host.gl_bytes(reinterpret_cast<const std::uint8_t *>(&size), sizeof size);
}

struct Bare {
    av::GlContextRig               rig;
    av::ScriptedThreadSlot         slot;
    av::glicd::CurrentContexts     currents{slot};
    av::RecordingThreadLock        lock{rig.trace(), 'T'};
    av::RecordingThreadLock        slice_lock{rig.trace(), 'M'};
    av::glicd::GlContextTable      contexts;
    ManualCalls                    calls;

    explicit Bare(const av::glicd::GlExtensionPolicy &policy)
        : contexts(rig.platform(), rig.connection(), lock, rig.send_lock(), slice_lock, rig.lines(), policy,
                   rig.handles()),
          calls(currents, contexts, rig.kmt())
    {}
    Bare() : Bare(default_policy()) {}

private:
    static const av::glicd::GlExtensionPolicy &default_policy()
    {
        static const av::glicd::GlExtensionPolicy none(nullptr, 0u, nullptr, 0u);
        return none;
    }
};

constexpr std::uint64_t no_arena = 4096u;

class Current {
public:
    explicit Current(std::uint64_t window = av::MockKmt::rig_window_bytes)
    {
        if (window != no_arena) rig_.kmt().open_host_window(window);
        rig_.load_with_format();
        handle_ = window == no_arena ? current_without_arena() : rig_.current_context();
        CHECK(handle_ != nullptr);
        if (handle_ != nullptr) context().flush();
        commands_ = rig_.kmt().commands();
    }
    void *handle() const { return handle_; }
    GlIcdRig                  &rig() { return rig_; }
    av::glicd::GuestGlContext &context() { return *rig_.root().current(); }
    std::uint32_t sent_since(std::uint32_t index)
    {
        context().flush();
        return rig_.kmt().command_id(absolute(index));
    }
    std::uint64_t argument_since(std::uint32_t index, std::uint32_t nth)
    {
        context().flush();
        av::WireReader reader(rig_.kmt().command_bytes(absolute(index)) + av::CommandHeader::encoded_size,
                              av::MockKmt::journal_bytes - av::CommandHeader::encoded_size);
        std::uint64_t  value = 0u;
        for (std::uint32_t at = 0u; at <= nth; at++) CHECK(reader.read_varint(value));
        return value;
    }
    std::uint32_t sent()
    {
        context().flush();
        std::uint32_t count = 0u;
        for (std::uint32_t at = commands_; at < rig_.kmt().commands(); at++)
            count += rig_.kmt().command_id(at) == av::CommandHeader::channel_stats_id ? 0u : 1u;
        return count;
    }
    const std::uint8_t *command_since(std::uint32_t index)
    {
        context().flush();
        return rig_.kmt().command_bytes(absolute(index));
    }
    std::uint32_t error() { return av::glicd::entry::get_error(); }

private:
    std::uint32_t absolute(std::uint32_t index)
    {
        std::uint32_t seen = 0u;
        for (std::uint32_t at = commands_; at < rig_.kmt().commands(); at++) {
            if (rig_.kmt().command_id(at) == av::CommandHeader::channel_stats_id) continue;
            if (seen++ == index) return at;
        }
        return rig_.kmt().commands();
    }
    void *current_without_arena()
    {
        void *const context = rig_.opengl32().create_context(rig_.dc());
        if (context == nullptr) return nullptr;
        av::ScriptedHost &host = rig_.host();
        host.blob_import(1u, 0u);
        host.blob_import(1u, 0u);
        host.gl_string("av host vendor");
        host.gl_string("host gpu");
        host.gl_string("4.6.0 host");
        host.gl_string("4.60");
        for (int list = 0; list < 3; list++) host.gl_integer(0);
        host.gl_integer(4);
        host.gl_integer(6);
        host.gl_integer(2);
        host.gl_integer(0);
        host.gl_integer(0);
        host.gl_window(1u, 1u);
        return rig_.opengl32().make_current(rig_.dc(), context) ? context : nullptr;
    }

    GlIcdRig      rig_;
    void         *handle_ = nullptr;
    std::uint32_t commands_ = 0u;
};

// The storage of a buffer a test maps without making it, which the ICD would otherwise ask the host for at the
// buffer's first map (GL 4.6 6.3): immutable with the map's access for a persistent map, mutable otherwise.
void known_storage(Current &current, GLuint buffer, GLbitfield access)
{
    constexpr GLbitfield persistent_bits = 0x0040u | 0x0080u;
    if ((access & persistent_bits) != 0u)
        current.context().mappings().keep_flags(buffer, access | 0x0001u | 0x0002u);
    else
        current.context().mappings().keep_mutable(buffer);
}

std::uint64_t storage_flags(Current &current, std::uint32_t index)
{
    av::WireReader reader(current.command_since(index) + av::CommandHeader::encoded_size,
                          av::MockKmt::journal_bytes - av::CommandHeader::encoded_size);
    std::uint64_t  value = 0u;
    std::uint8_t   mode = 0u;
    std::uint8_t   bytes[8];
    CHECK(reader.read_varint(value));
    CHECK(reader.read_varint(value));
    CHECK(reader.read_pod(mode));
    CHECK_EQ(mode, 1u);
    CHECK(reader.read_varint(value));
    CHECK_EQ(value, 8u);
    CHECK(reader.read(bytes, sizeof bytes));
    CHECK(reader.read_varint(value));
    return value;
}

}

TEST(manual_calls, a_front_buffer_read_is_answered_and_every_other_is_sent)
{ Current      current;
  ManualCalls &calls = current.rig().root().manual();
  std::uint8_t pixels[64] = {};
  const std::uint32_t before = current.sent();
  current.rig().host().gl_bytes(nullptr, 0u);
  calls.read_pixels(0, 0, 1, 1, 0x80E1u , 0x1401u, pixels);
  CHECK_EQ(current.sent(), before + 1u);

  current.rig().host().gl_bytes(nullptr, 0u);
  CHECK(current.rig().opengl32().swap_buffers(current.rig().dc()));
  calls.read_buffer(0x0404u );
  const std::uint32_t asked = current.sent();
  calls.read_pixels(0, 0, 1, 1, 0x80E1u, 0x1401u, pixels);
  CHECK_EQ(current.sent(), asked);
  current.rig().host().gl_bytes(nullptr, 0u);
  calls.read_pixels(0, 0, 1, 1, 0x1907u , 0x1401u, pixels);
  CHECK(current.sent() > asked); }

TEST(manual_calls, a_read_of_a_multisampled_window_resolves_it_first)
{ GlIcdRig rig;
  CHECK(rig.opengl32().load(av::glicd::GlIcdRoot::icd_version, 1u) == av::FakeOpengl32::Load::loaded);
  CHECK(rig.opengl32().set_pixel_format(rig.dc(), 13));
  void *const handle = rig.opengl32().create_context(rig.dc());
  CHECK(handle != nullptr);
  rig.host().gl_make("host gpu", "4.6.0 host");
  rig.host().gl_policy(0);
  rig.host().gl_window(2u, 2u, 100u);
  CHECK(rig.opengl32().make_current(rig.dc(), handle));
  av::glicd::GuestGlContext &context = *rig.root().current();
  context.flush();
  std::uint32_t at = rig.kmt().commands();
  std::uint8_t  pixels[16] = {};
  rig.host().gl_bytes(nullptr, 0u);
  rig.root().manual().read_pixels(0, 0, 1, 1, 0x80E1u, 0x1401u, pixels);
  gen::Wrap_glCopyTexSubImage2D(0x0DE1u, 0, 0, 0, 0, 0, 1, 1);
  gen::Wrap_glClear(0x4000u);
  gen::Wrap_glCopyTexSubImage2D(0x0DE1u, 0, 0, 0, 0, 0, 1, 1);
  context.flush();
  const auto scalar = [&rig](std::uint32_t index, std::uint32_t nth) {
    av::WireReader reader(rig.kmt().command_bytes(index) + av::CommandHeader::encoded_size,
                          av::MockKmt::journal_bytes - av::CommandHeader::encoded_size);
    std::uint64_t  value = 0u;
    for (std::uint32_t read = 0u; read <= nth; read++) CHECK(reader.read_varint(value));
    return value;
  };
  const std::uint32_t reads[] = {ids::kCmd_glReadPixels, ids::kCmd_glCopyTexSubImage2D, ids::kCmd_glClear,
                                 ids::kCmd_glCopyTexSubImage2D};
  const bool          resolves[] = {true, false, false, true};
  for (std::uint32_t read = 0u; read < 4u; read++) {
    while (at < rig.kmt().commands() && rig.kmt().command_id(at) == av::CommandHeader::channel_stats_id) at++;
    if (reads[read] == ids::kCmd_glClear) {
      CHECK_EQ(rig.kmt().command_id(at++), ids::kCmd_glClear);
      continue;
    }
    if (resolves[read]) {
      CHECK_EQ(rig.kmt().command_id(at), ids::kCmd_glBlitNamedFramebuffer);
      CHECK_EQ(scalar(at, 0u), 100u);
      CHECK_EQ(scalar(at, 1u), 101u);
      at++;
    }
    CHECK_EQ(rig.kmt().command_id(at), ids::kCmd_glBindFramebuffer);
    CHECK_EQ(scalar(at, 0u), 0x8CA8u);
    CHECK_EQ(scalar(at, 1u), 101u);
    CHECK_EQ(rig.kmt().command_id(at + 1u), reads[read]);
    CHECK_EQ(rig.kmt().command_id(at + 2u), ids::kCmd_glBindFramebuffer);
    CHECK_EQ(scalar(at + 2u, 0u), 0x8CA8u);
    CHECK_EQ(scalar(at + 2u, 1u), 100u);
    at += 3u;
  }
  CHECK(rig.opengl32().make_current(nullptr, nullptr));
  CHECK(rig.opengl32().delete_context(handle)); }

TEST(manual_calls, a_read_into_a_pack_buffer_is_sent_as_an_offset)
{ Current      current;
  ManualCalls &calls = current.rig().root().manual();
  calls.bind_buffer(pixel_pack_buffer, 3u);
  const std::uint32_t before = current.sent();
  calls.read_pixels(0, 0, 1, 1, 0x80E1u, 0x1401u, nullptr);
  CHECK_EQ(current.sent(), before + 1u); }

TEST(manual_calls, a_read_with_nothing_current_is_not_sent)
{ GlIcdRig rig;
  rig.load_with_format();
  std::uint8_t pixels[16] = {};
  const std::uint32_t before = rig.kmt().commands();
  rig.root().manual().read_pixels(0, 0, 1, 1, 0x80E1u, 0x1401u, pixels);
  CHECK_EQ(rig.kmt().commands(), before); }

TEST(manual_calls, the_granted_profile_is_answered_without_the_host)
{ Current      current;
  ManualCalls &calls = current.rig().root().manual();
  const std::uint32_t before = current.sent();
  GLint mask = -1, major = -1, minor = -1;
  calls.integers(0x9126u , &mask);
  calls.integers(0x821Bu , &major);
  calls.integers(0x821Cu , &minor);
  CHECK_EQ(mask, 2);
  CHECK_EQ(major, 4);
  CHECK_EQ(minor, 6);
  CHECK_EQ(current.sent(), before);
  calls.integers(0x9126u, nullptr);
  CHECK_EQ(current.sent(), before); }

TEST(manual_calls, pixel_store_is_kept_and_sent)
{ Current current;
  gen::Wrap_glPixelStorei(0x0D05u , 1);
  gen::Wrap_glPixelStoref(0x0D02u , 2.6f);
  gen::Wrap_glPixelStoref(0x0D02u, -5.0f);
  gen::Wrap_glPixelStoref(0x0D02u, 3.0e10f);
  gen::Wrap_glPixelStoref(0x0D02u, -3.0e10f);
  CHECK_EQ(current.sent(), 5u);
  CHECK_EQ(current.sent_since(0u), ids::kCmd_glPixelStorei);
  CHECK_EQ(current.sent_since(1u), ids::kCmd_glPixelStoref);
  CHECK_EQ(current.context().arrays().pixel_bytes(0x1908u, 0x1401u, 1, 2, 1, true), 12u + 4u); }

TEST(manual_calls, buffer_binds_and_deletes_are_kept_and_sent)
{ Current current;
  gen::Wrap_glBindBuffer(pixel_pack_buffer, 5u);
  CHECK(current.context().arrays().pixel_buffer_bound(true));
  const GLuint deleted[] = {5u};
  gen::Wrap_glDeleteBuffers(1, deleted);
  CHECK(!current.context().arrays().pixel_buffer_bound(true));
  gen::Wrap_glBindVertexArray(3u);
  gen::Wrap_glBindBuffer(element_array_buffer, 9u);
  CHECK(current.context().arrays().indices_are_offset());
  const GLuint arrays[] = {3u};
  gen::Wrap_glDeleteVertexArrays(1, arrays);
  CHECK(!current.context().arrays().indices_are_offset());
  const std::uint32_t expected[] = {ids::kCmd_glBindBuffer, ids::kCmd_glDeleteBuffers, ids::kCmd_glBindVertexArray,
                                    ids::kCmd_glBindBuffer, ids::kCmd_glDeleteVertexArrays};
  CHECK_EQ(current.sent(), 5u);
  for (std::uint32_t index = 0u; index < 5u; index++) CHECK_EQ(current.sent_since(index), expected[index]); }

TEST(manual_calls, names_and_data_are_the_hosts)
{ Current current;
  const GLuint made[] = {11u, 12u};
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(made), sizeof made);
  GLuint buffers[2] = {};
  gen::Wrap_glGenBuffers(2, buffers);
  CHECK_EQ(buffers[1], 12u);
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(made), sizeof(GLuint));
  GLuint texture = 0u;
  gen::Wrap_glGenTextures(1, &texture);
  CHECK_EQ(texture, 11u);
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(made), sizeof(GLuint));
  GLuint array = 0u;
  gen::Wrap_glGenVertexArrays(1, &array);
  CHECK_EQ(array, 11u);
  const std::uint8_t data[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  gen::Wrap_glBufferData(array_buffer, sizeof data, data, 0x88E4u);
  gen::Wrap_glBufferStorage(array_buffer, sizeof data, data, 0u);
  gen::Wrap_glNamedBufferData(11u, sizeof data, data, 0x88E4u);
  gen::Wrap_glNamedBufferStorage(11u, sizeof data, data, 0u);
  const std::uint32_t expected[] = {ids::kCmd_glGenBuffers,     ids::kCmd_glGenTextures,  ids::kCmd_glGenVertexArrays,
                                    ids::kCmd_glBufferData,     ids::kCmd_glBufferStorage, ids::kCmd_glNamedBufferData,
                                    ids::kCmd_glNamedBufferStorage};
  CHECK_EQ(current.sent(), 7u);
  for (std::uint32_t index = 0u; index < 7u; index++) CHECK_EQ(current.sent_since(index), expected[index]);
  CHECK_EQ(storage_flags(current, 4u), 0x0100u);
  CHECK_EQ(storage_flags(current, 6u), 0x0100u); }

TEST(manual_calls, a_client_side_array_is_kept_and_an_offset_is_sent)
{ Current current;
  gen::Wrap_glVertexAttribPointer(2u, 3, gl_float, 0u, 0, reinterpret_cast<const void *>(0x1000u));
  CHECK_EQ(current.sent(), 0u);
  gen::Wrap_glBindBuffer(array_buffer, 4u);
  gen::Wrap_glVertexAttribPointer(2u, 3, gl_float, 0u, 12, reinterpret_cast<const void *>(0x10u));
  gen::Wrap_glEnableVertexAttribArray(2u);
  gen::Wrap_glDisableVertexAttribArray(2u);
  CHECK_EQ(current.sent(), 4u);
  CHECK_EQ(current.sent_since(1u), ids::kCmd_glVertexAttribPointer);
  CHECK_EQ(current.sent_since(2u), ids::kCmd_glEnableVertexAttribArray);
  CHECK_EQ(current.sent_since(3u), ids::kCmd_glDisableVertexAttribArray);
  void *pointer = nullptr;
  gen::Wrap_glGetVertexAttribPointerv(2u, 0x8645u, &pointer);
  CHECK(pointer == reinterpret_cast<void *>(0x10u));
  gen::Wrap_glGetVertexAttribPointerv(2u, 0x1234u, &pointer);
  CHECK_EQ(current.error(), gl_invalid_enum);
  gen::Wrap_glGetVertexAttribPointerv(99u, 0x8645u, &pointer);
  CHECK_EQ(current.error(), gl_invalid_value);
  gen::Wrap_glGetVertexAttribPointerv(2u, 0x8645u, nullptr);
  CHECK_EQ(current.sent(), 4u); }

TEST(manual_calls, draws_are_sent)
{ Current current;
  gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
  gen::Wrap_glDrawArraysInstanced(gl_triangles, 0, 3, 2);
  CHECK_EQ(current.sent(), 2u);
  gen::Wrap_glDrawElements(gl_triangles, 3, gl_unsigned_short, nullptr);
  gen::Wrap_glBindVertexArray(1u);
  gen::Wrap_glBindBuffer(element_array_buffer, 2u);
  gen::Wrap_glDrawElements(gl_triangles, 3, gl_unsigned_short, reinterpret_cast<const void *>(6u));
  gen::Wrap_glDrawElementsInstanced(gl_triangles, 3, gl_unsigned_short, nullptr, 4);
  gen::Wrap_glDrawRangeElements(gl_triangles, 0u, 2u, 3, gl_unsigned_short, nullptr);
  const std::uint32_t expected[] = {ids::kCmd_glDrawArrays,       ids::kCmd_glDrawArraysInstanced,
                                    ids::kCmd_glDrawElements,     ids::kCmd_glBindVertexArray,
                                    ids::kCmd_glBindBuffer,       ids::kCmd_glDrawElements,
                                    ids::kCmd_glDrawElementsInstanced, ids::kCmd_glDrawRangeElements};
  CHECK_EQ(current.sent(), 8u);
  for (std::uint32_t index = 0u; index < 8u; index++) CHECK_EQ(current.sent_since(index), expected[index]); }

TEST(manual_calls, flush_wait_and_program_calls_reach_the_host)
{ Current current;
  gen::Wrap_glFlush();
  current.rig().host().gl_varint(0x911Au );
  CHECK_EQ(gen::Wrap_glClientWaitSync(reinterpret_cast<GLsync>(0x9u), 1u, 1000u), 0x911Au);
  current.rig().host().gl_varint(3u);
  CHECK_EQ(gen::Wrap_glGetAttribLocation(5u, "position"), 3);
  gen::Wrap_glLinkProgram(5u);
  gen::Wrap_glDeleteProgram(5u);
  const std::uint32_t expected[] = {ids::kCmd_glFlush, ids::kCmd_glClientWaitSync, ids::kCmd_glGetAttribLocation,
                                    ids::kCmd_glLinkProgram, ids::kCmd_glDeleteProgram};
  CHECK_EQ(current.sent(), 5u);
  for (std::uint32_t index = 0u; index < 5u; index++) CHECK_EQ(current.sent_since(index), expected[index]); }

TEST(manual_calls, a_uniform_location_is_one_round_trip_that_asks_nothing_of_the_uniform_s_type)
{ Current current;
  current.rig().host().gl_varint(4u);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 4);
  CHECK_EQ(current.sent(), 1u);
  CHECK_EQ(current.sent_since(0u), ids::kCmd_glGetUniformLocation);
  current.rig().host().gl_varint(static_cast<std::uint64_t>(-1));
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "missing"), -1);
  CHECK_EQ(current.sent(), 2u);
  CHECK_EQ(current.context().take_error(), 0u); }

TEST(manual_calls, a_uniform_location_asked_again_costs_no_round_trip_until_its_program_links_again)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  host.gl_varint(4u);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 4);
  std::uint32_t sent = current.sent();
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 4);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 4);
  CHECK_EQ(current.sent(), sent);
  gen::Wrap_glLinkProgram(5u);
  host.gl_varint(6u);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 6);
  CHECK_EQ(current.sent(), sent + 2u);
  sent = current.sent();
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 6);
  CHECK_EQ(current.sent(), sent);
  gen::Wrap_glDeleteProgram(5u);
  host.gl_varint(static_cast<std::uint64_t>(-1));
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), -1);
  CHECK_EQ(current.sent(), sent + 2u); }

TEST(manual_calls, a_program_given_a_binary_or_deleted_as_an_object_asks_for_its_locations_again)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  host.gl_varint(4u);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 4);
  host.gl_varint(2u);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(6u, "scale"), 2);
  const std::uint8_t binary[4] = {1u, 2u, 3u, 4u};
  gen::Wrap_glProgramBinary(5u, 0x8741u, binary, 4);
  std::uint32_t sent = current.sent();
  host.gl_varint(9u);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 9);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(6u, "scale"), 2);
  CHECK_EQ(current.sent(), sent + 1u);
  gen::Wrap_glDeleteObjectARB(6u);
  sent = current.sent();
  host.gl_varint(static_cast<std::uint64_t>(-1));
  CHECK_EQ(gen::Wrap_glGetUniformLocation(6u, "scale"), -1);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 9);
  CHECK_EQ(current.sent(), sent + 1u); }

TEST(manual_calls, an_absent_uniform_or_one_on_a_context_that_shares_its_names_is_asked_every_time)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  host.gl_varint(static_cast<std::uint64_t>(-1));
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "missing"), -1);
  std::uint32_t sent = current.sent();
  host.gl_varint(static_cast<std::uint64_t>(-1));
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "missing"), -1);
  CHECK_EQ(current.sent(), sent + 1u);
  host.gl_varint(4u);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 4);
  current.context().lend();
  sent = current.sent();
  host.gl_varint(7u);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 7);
  CHECK_EQ(current.sent(), sent + 1u); }

TEST(manual_calls, a_uniform_location_with_no_memory_to_keep_it_is_asked_again_and_is_no_error)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  host.gl_varint(4u);
  current.rig().platform().fail_allocation_at(1u);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 4);
  CHECK_EQ(current.context().take_error(), 0u);
  const std::uint32_t sent = current.sent();
  host.gl_varint(4u);
  CHECK_EQ(gen::Wrap_glGetUniformLocation(5u, "transform"), 4);
  CHECK_EQ(current.sent(), sent + 1u); }

TEST(manual_calls, a_uniform_query_asks_for_the_largest_uniform_and_writes_only_the_values_the_host_answers)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  const float value = 2.5f;
  host.gl_bytes(reinterpret_cast<const std::uint8_t *>(&value), sizeof value);
  float scalar[17];
  for (float &slot : scalar) slot = -1.0f;
  gen::Wrap_glGetUniformfv(5u, 3, scalar);
  CHECK_EQ(current.sent_since(0u), ids::kCmd_glGetUniformfv);
  CHECK_EQ(current.argument_since(0u, 3u), 16u * sizeof(float));
  CHECK(scalar[0] == 2.5f);
  for (std::uint32_t at = 1u; at < 17u; at++) CHECK(scalar[at] == -1.0f);
  float matrix[16];
  for (std::uint32_t at = 0u; at < 16u; at++) matrix[at] = static_cast<float>(at);
  host.gl_bytes(reinterpret_cast<const std::uint8_t *>(matrix), sizeof matrix);
  float whole[17];
  for (float &slot : whole) slot = -1.0f;
  gen::Wrap_glGetUniformfv(5u, 0, whole);
  for (std::uint32_t at = 0u; at < 16u; at++) CHECK(whole[at] == static_cast<float>(at));
  CHECK(whole[16] == -1.0f);
  host.gl_bytes(nullptr, 0u);
  float none = -1.0f;
  gen::Wrap_glGetUniformfv(5u, 9, &none);
  CHECK(none == -1.0f);
  const std::uint8_t past[sizeof(float) * 17u] = {1u};
  host.gl_bytes(past, sizeof past);
  float overlong[18];
  for (float &slot : overlong) slot = -1.0f;
  gen::Wrap_glGetUniformfv(5u, 0, overlong);
  for (const float slot : overlong) CHECK(slot == -1.0f);
  const double precise = 0.125;
  host.gl_bytes(reinterpret_cast<const std::uint8_t *>(&precise), sizeof precise);
  double wide[2] = {-1.0, -1.0};
  gen::Wrap_glGetUniformdv(5u, 1, wide);
  CHECK_EQ(current.argument_since(4u, 3u), 16u * sizeof(double));
  CHECK(wide[0] == 0.125);
  CHECK(wide[1] == -1.0); }

TEST(manual_calls, a_vertex_array_with_no_memory_to_keep_is_out_of_memory)
{ Current current;
  const std::uint32_t sent = current.sent();
  current.rig().platform().fail_allocation_at(1u);
  gen::Wrap_glBindVertexArray(9u);
  CHECK_EQ(current.context().take_error(), 0x0505u );
  CHECK_EQ(current.sent(), sent + 1u);
  CHECK_EQ(current.sent_since(sent), ids::kCmd_glBindVertexArray); }

TEST(manual_calls, strings_are_the_hosts_and_no_extension_is_listed)
{ Current current;
  const std::uint32_t sent = current.sent();
  CHECK(std::strcmp(reinterpret_cast<const char *>(gen::Wrap_glGetString(0x1F00u)), "av host vendor") == 0);
  CHECK(std::strcmp(reinterpret_cast<const char *>(gen::Wrap_glGetString(0x1F03u)), "") == 0);
  CHECK(gen::Wrap_glGetString(0x1234u) == nullptr);
  CHECK_EQ(current.error(), gl_invalid_enum);
  CHECK(gen::Wrap_glGetStringi(0x1F03u, 0u) == nullptr);
  CHECK_EQ(current.error(), gl_invalid_value);
  CHECK(gen::Wrap_glGetStringi(0x1F00u, 0u) == nullptr);
  CHECK_EQ(current.error(), gl_invalid_enum);
  CHECK_EQ(current.sent(), sent); }

TEST(manual_calls, a_target_map_is_the_hosts_bound_buffer_filled_and_written_back)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  const std::uint8_t data[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  gen::Wrap_glBindBuffer(array_buffer, 7u);
  host.gl_storage_state(storage_mutable, 0x0103u);
  answer_size(host, sizeof data);
  host.gl_bytes(data, sizeof data);
  auto *const mapped = static_cast<std::uint8_t *>(gen::Wrap_glMapBuffer(array_buffer, gl_read_write));
  CHECK(mapped != nullptr);
  CHECK(std::memcmp(mapped, data, sizeof data) == 0);
  CHECK_EQ(current.sent(), 4u);
  CHECK_EQ(current.sent_since(0u), ids::kCmd_glBindBuffer);
  CHECK_EQ(current.argument_since(0u, 0u), array_buffer);
  CHECK_EQ(current.sent_since(1u), glmem::kCmd_BufferStorageState);
  CHECK_EQ(current.argument_since(1u, 0u), 7u);
  CHECK_EQ(current.sent_since(2u), ids::kCmd_glGetNamedBufferParameteri64v);
  CHECK_EQ(current.argument_since(2u, 0u), 7u);
  CHECK_EQ(current.argument_since(2u, 1u), 0x8764u);
  CHECK_EQ(current.sent_since(3u), ids::kCmd_glGetNamedBufferSubData);
  CHECK_EQ(current.argument_since(3u, 2u), sizeof data);
  CHECK_EQ(current.rig().log().holding("buffer maps are guest copies"), 1u);
  CHECK(current.context().mappings().invariants_hold());
  void *pointer = nullptr;
  gen::Wrap_glGetBufferPointerv(array_buffer, gl_buffer_map_pointer, &pointer);
  CHECK(pointer == mapped);
  pointer = nullptr;
  gen::Wrap_glGetNamedBufferPointerv(7u, gl_buffer_map_pointer, &pointer);
  CHECK(pointer == mapped);
  CHECK_EQ(current.sent(), 4u);
  mapped[0] = 0xAAu;
  CHECK(gen::Wrap_glUnmapBuffer(array_buffer) == 1u);
  CHECK_EQ(current.sent(), 5u);
  CHECK_EQ(current.sent_since(4u), ids::kCmd_glNamedBufferSubData);
  CHECK_EQ(current.argument_since(4u, 0u), 7u);
  CHECK_EQ(current.argument_since(4u, 1u), 0u);
  CHECK_EQ(current.argument_since(4u, 2u), 1u);
  CHECK_EQ(current.context().mappings().held(), 0u);
  CHECK_EQ(current.error(), 0u); }

TEST(manual_calls, an_explicit_range_writes_back_each_flushed_range_and_no_byte_between_them)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  gen::Wrap_glBindBuffer(array_buffer, 7u);
  answer_size(host, 16u);
  const GLbitfield explicit_write = 0x0002u | 0x0010u;
  known_storage(current, 7u, explicit_write);
  auto *const mapped = static_cast<std::uint8_t *>(gen::Wrap_glMapBufferRange(array_buffer, 4, 8, explicit_write));
  CHECK(mapped != nullptr);
  CHECK_EQ(mapped[7], 0u);
  CHECK_EQ(current.sent(), 2u);
  mapped[1] = 0x11u;
  mapped[2] = 0x12u;
  mapped[4] = 0x44u;
  mapped[6] = 0x16u;
  gen::Wrap_glFlushMappedBufferRange(array_buffer, 1, 2);
  gen::Wrap_glFlushMappedNamedBufferRange(7u, 6, 1);
  CHECK(gen::Wrap_glUnmapNamedBuffer(7u) == 1u);
  CHECK_EQ(current.sent(), 4u);
  if (current.sent() != 4u) return;
  CHECK_EQ(current.sent_since(2u), ids::kCmd_glNamedBufferSubData);
  CHECK_EQ(current.argument_since(2u, 1u), 5u);
  CHECK_EQ(current.argument_since(2u, 2u), 2u);
  CHECK_EQ(current.sent_since(3u), ids::kCmd_glNamedBufferSubData);
  CHECK_EQ(current.argument_since(3u, 1u), 10u);
  CHECK_EQ(current.argument_since(3u, 2u), 1u);
  CHECK_EQ(current.error(), 0u); }

TEST(manual_calls, a_coherent_persistent_write_map_is_sent_before_every_draw)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  answer_size(host, 8u);
  host.gl_bytes(nullptr, 0u);
  const GLbitfield persistent_write = 0x0002u | 0x0040u | 0x0080u;
  known_storage(current, 3u, persistent_write);
  auto *const mapped = static_cast<std::uint8_t *>(gen::Wrap_glMapNamedBufferRange(3u, 0, 8, persistent_write));
  CHECK(mapped != nullptr);
  mapped[0] = 1u;
  gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
  mapped[1] = 2u;
  gen::Wrap_glDrawElements(gl_triangles, 3, gl_unsigned_short, nullptr);
  mapped[2] = 3u;
  gen::Wrap_glDrawRangeElements(gl_triangles, 0u, 2u, 3, gl_unsigned_short, nullptr);
  gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
  const std::uint32_t expected[] = {ids::kCmd_glGetNamedBufferParameteri64v, ids::kCmd_glGetNamedBufferSubData,
                                    ids::kCmd_glNamedBufferSubData,          ids::kCmd_glDrawArrays,
                                    ids::kCmd_glNamedBufferSubData,          ids::kCmd_glDrawElements,
                                    ids::kCmd_glNamedBufferSubData,          ids::kCmd_glDrawRangeElements,
                                    ids::kCmd_glDrawArrays};
  CHECK_EQ(current.sent(), 9u);
  for (std::uint32_t index = 0u; index < 9u; index++) CHECK_EQ(current.sent_since(index), expected[index]);
  const GLuint deleted[] = {3u};
  gen::Wrap_glDeleteBuffers(1, deleted);
  gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
  CHECK_EQ(current.sent(), 11u);
  CHECK_EQ(current.sent_since(10u), ids::kCmd_glDrawArrays);
  CHECK_EQ(current.context().mappings().held(), 0u); }

TEST(manual_calls, a_non_coherent_persistent_write_map_is_sent_at_a_memory_barrier_and_not_before_each_draw)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  answer_size(host, 8u);
  host.gl_bytes(nullptr, 0u);
  constexpr GLbitfield persistent_write = 0x0002u | 0x0040u;
  constexpr GLbitfield client_mapped_buffer_barrier = 0x4000u;
  known_storage(current, 3u, persistent_write);
  auto *const mapped = static_cast<std::uint8_t *>(gen::Wrap_glMapNamedBufferRange(3u, 0, 8, persistent_write));
  CHECK(mapped != nullptr);
  mapped[0] = 1u;
  gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
  gen::Wrap_glMemoryBarrier(client_mapped_buffer_barrier);
  gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
  mapped[1] = 2u;
  gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
  const std::uint32_t expected[] = {ids::kCmd_glGetNamedBufferParameteri64v, ids::kCmd_glGetNamedBufferSubData,
                                    ids::kCmd_glDrawArrays,                  ids::kCmd_glNamedBufferSubData,
                                    ids::kCmd_glMemoryBarrier,               ids::kCmd_glDrawArrays,
                                    ids::kCmd_glDrawArrays};
  CHECK_EQ(current.sent(), 7u);
  for (std::uint32_t index = 0u; index < 7u; index++) CHECK_EQ(current.sent_since(index), expected[index]);
  const GLuint deleted[] = {3u};
  gen::Wrap_glDeleteBuffers(1, deleted);
  CHECK_EQ(current.context().mappings().held(), 0u); }

TEST(manual_calls, a_coherent_persistent_write_reaches_the_host_before_a_following_copy_and_every_buffer_read)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  answer_size(host, 8u);
  host.gl_bytes(nullptr, 0u);
  const GLbitfield coherent_write = 0x0002u | 0x0040u | 0x0080u;
  known_storage(current, 3u, coherent_write);
  auto *const mapped = static_cast<std::uint8_t *>(gen::Wrap_glMapNamedBufferRange(3u, 0, 8, coherent_write));
  CHECK(mapped != nullptr);
  mapped[0] = 1u;
  gen::Wrap_glCopyBufferSubData(0x8F36u, 0x8F37u, 0, 0, 8);
  mapped[1] = 2u;
  gen::Wrap_glCopyNamedBufferSubData(3u, 4u, 0, 0, 8);
  mapped[2] = 3u;
  gen::Wrap_glMemoryBarrier(0x00004000u);
  gen::Wrap_glDrawBuffers(0, nullptr);
  const std::uint32_t expected[] = {ids::kCmd_glGetNamedBufferParameteri64v, ids::kCmd_glGetNamedBufferSubData,
                                    ids::kCmd_glNamedBufferSubData,          ids::kCmd_glCopyBufferSubData,
                                    ids::kCmd_glNamedBufferSubData,          ids::kCmd_glCopyNamedBufferSubData,
                                    ids::kCmd_glNamedBufferSubData,          ids::kCmd_glMemoryBarrier,
                                    ids::kCmd_glDrawBuffers};
  CHECK_EQ(current.sent(), 9u);
  for (std::uint32_t index = 0u; index < 9u; index++) CHECK_EQ(current.sent_since(index), expected[index]);
  mapped[3] = 4u;
  std::uint8_t read[8] = {};
  host.gl_bytes(nullptr, 0u);
  gen::Wrap_glGetNamedBufferSubData(4u, 0, 8, read);
  CHECK_EQ(current.sent_since(9u), ids::kCmd_glNamedBufferSubData);
  CHECK_EQ(current.sent_since(10u), ids::kCmd_glGetNamedBufferSubData);
  mapped[4] = 5u;
  current.rig().root().manual().flush();
  CHECK_EQ(current.sent_since(11u), ids::kCmd_glNamedBufferSubData);
  CHECK_EQ(current.sent_since(12u), ids::kCmd_glFlush); }

namespace {

constexpr GLuint written_buffer = 3u, copy_source_buffer = 4u;
constexpr GLenum copy_read_target = 0x8F36u, copy_write_target = 0x8F37u, query_buffer_target = 0x9192u, query_result_pname = 0x8866u;
constexpr GLenum format_r8 = 0x8229u, format_red = 0x1903u, format_rgba = 0x1908u, type_ubyte = 0x1401u;
constexpr GLenum storage_target = 0x90D2u, atomic_target = 0x92C0u, feedback_target = 0x8C8Eu;

void copy_into_bound(Current &current)
{
    current.rig().root().manual().bind_buffer(copy_write_target, written_buffer);
    gen::Wrap_glCopyBufferSubData(copy_read_target, copy_write_target, 0, 16, 16);
}
void copy_into_named(Current &) { gen::Wrap_glCopyNamedBufferSubData(copy_source_buffer, written_buffer, 0, 16, 16); }
void clear_bound(Current &current)
{
    current.rig().root().manual().bind_buffer(copy_write_target, written_buffer);
    gen::Wrap_glClearBufferSubData(copy_write_target, format_r8, 16, 16, format_red, type_ubyte, nullptr);
}
void clear_named(Current &)
{
    gen::Wrap_glClearNamedBufferSubData(written_buffer, format_r8, 16, 16, format_red, type_ubyte, nullptr);
}
void clear_whole(Current &) { gen::Wrap_glClearNamedBufferData(written_buffer, format_r8, format_red, type_ubyte, nullptr); }
void invalidate(Current &) { gen::Wrap_glInvalidateBufferSubData(written_buffer, 16, 16); }
void query_into_named(Current &) { gen::Wrap_glGetQueryBufferObjectiv(1u, written_buffer, query_result_pname, 16); }
void query_into_bound(Current &current)
{
    current.rig().root().manual().bind_buffer(query_buffer_target, written_buffer);
    current.rig().host().gl_bytes(nullptr, 0u);
    gen::Wrap_glGetQueryObjectiv(1u, query_result_pname, nullptr);
}
void pixels_into_pack(Current &current)
{
    current.rig().root().manual().bind_buffer(pixel_pack_buffer, written_buffer);
    current.rig().host().gl_bytes(nullptr, 0u);
    current.rig().root().manual().read_pixels(0, 0, 1, 1, format_rgba, type_ubyte, nullptr);
}
void image_into_pack(Current &current)
{
    current.rig().root().manual().bind_buffer(pixel_pack_buffer, written_buffer);
    current.rig().host().gl_bytes(nullptr, 0u);
    gen::Wrap_glGetTexImage(0x0DE1u, 0, format_rgba, type_ubyte, nullptr);
}
void shader_storage_draw(Current &)
{
    gen::Wrap_glBindBufferBase(storage_target, 0u, written_buffer);
    gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
}
void atomic_counter_dispatch(Current &)
{
    gen::Wrap_glBindBufferRange(atomic_target, 0u, written_buffer, 0, 16);
    gen::Wrap_glDispatchCompute(1u, 1u, 1u);
}
void feedback_draw(Current &)
{
    const GLuint names[] = {written_buffer};
    gen::Wrap_glBindBuffersBase(feedback_target, 0u, 1, names);
    gen::Wrap_glBeginTransformFeedback(gl_triangles);
    gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
}
void feedback_object_draw(Current &)
{
    gen::Wrap_glTransformFeedbackBufferBase(1u, 0u, written_buffer);
    gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
}
void image_dispatch(Current &)
{
    gen::Wrap_glBindImageTexture(0u, 1u, 0, 0u, 0, 0x88B9u, 0x8058u);
    gen::Wrap_glDispatchCompute(1u, 1u, 1u);
}

void check_written(Current &current, std::uint32_t index, std::uint64_t offset, std::uint64_t size)
{
    CHECK(index < current.sent());
    if (index >= current.sent()) return;
    CHECK_EQ(current.sent_since(index), ids::kCmd_glNamedBufferSubData);
    CHECK_EQ(current.argument_since(index, 0u), written_buffer);
    CHECK_EQ(current.argument_since(index, 1u), offset);
    CHECK_EQ(current.argument_since(index, 2u), size);
}

}

TEST(manual_calls, after_any_command_the_host_runs_into_a_persistent_map_only_the_bytes_the_client_changed_go_back)
{ using HostWrite = void (*)(Current &);
  constexpr HostWrite writes[] = {copy_into_bound,     copy_into_named,         clear_bound,      clear_named,
                                  clear_whole,         invalidate,              query_into_named, query_into_bound,
                                  pixels_into_pack,    image_into_pack,         shader_storage_draw,
                                  atomic_counter_dispatch, feedback_draw,       feedback_object_draw, image_dispatch};
  constexpr GLbitfield coherent_write = 0x0002u | 0x0040u | 0x0080u;
  constexpr std::uint32_t length = 64u;
  std::uint8_t host_bytes[length];
  for (std::uint32_t at = 0u; at < length; at++) host_bytes[at] = static_cast<std::uint8_t>(0x90u + at);
  for (const HostWrite host_write : writes) {
    Current current;
    av::ScriptedHost &host = current.rig().host();
    answer_size(host, length);
    host.gl_bytes(nullptr, 0u);
    known_storage(current, written_buffer, coherent_write);
    auto *const mapped =
        static_cast<std::uint8_t *>(gen::Wrap_glMapNamedBufferRange(written_buffer, 0, length, coherent_write));
    CHECK(mapped != nullptr);
    if (mapped == nullptr) return;
    std::memset(mapped, 0x11, 4u);
    gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
    host_write(current);
    std::memset(mapped + 40, 0x22, 4u);
    std::uint32_t mark = current.sent();
    gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
    CHECK_EQ(current.sent() - mark, 2u);
    check_written(current, mark, 40u, 4u);
    CHECK(mark + 1u < current.sent());
    if (mark + 1u >= current.sent()) continue;
    CHECK_EQ(current.sent_since(mark + 1u), ids::kCmd_glDrawArrays);
    mark = current.sent();
    host.gl_varint(0x911Au);
    host.gl_bytes(host_bytes, length);
    CHECK_EQ(gen::Wrap_glClientWaitSync(reinterpret_cast<GLsync>(0x9u), 1u, 1000u), 0x911Au);
    CHECK_EQ(current.sent() - mark, 2u);
    if (current.sent() - mark != 2u) continue;
    CHECK_EQ(current.sent_since(mark), ids::kCmd_glClientWaitSync);
    CHECK_EQ(current.sent_since(mark + 1u), ids::kCmd_glGetNamedBufferSubData);
    CHECK_EQ(current.argument_since(mark + 1u, 0u), written_buffer);
    CHECK_EQ(current.argument_since(mark + 1u, 2u), length);
    CHECK(std::memcmp(mapped, host_bytes, length) == 0);
    mapped[16] = 0u;
    mark = current.sent();
    gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
    CHECK_EQ(current.sent() - mark, 2u);
    check_written(current, mark, 16u, 1u);
    CHECK(current.context().mappings().invariants_hold());
  } }

TEST(manual_calls, a_sync_status_of_signaled_shows_the_gpus_writes_in_a_coherent_persistent_map_and_no_other_answer_does)
{ constexpr GLbitfield coherent_write = 0x0002u | 0x0040u | 0x0080u;
  constexpr GLenum gl_object_type = 0x9112u, gl_sync_status = 0x9114u, gl_sync_fence = 0x9116u;
  constexpr GLint gl_unsignaled = 0x9118, gl_signaled = 0x9119;
  constexpr std::uint32_t length = 16u;
  GLsync const fence = reinterpret_cast<GLsync>(0x9u);
  std::uint8_t host_bytes[length];
  for (std::uint32_t at = 0u; at < length; at++) host_bytes[at] = static_cast<std::uint8_t>(0xA0u + at);
  Current current;
  av::ScriptedHost &host = current.rig().host();
  answer_size(host, length);
  host.gl_bytes(nullptr, 0u);
  known_storage(current, written_buffer, coherent_write);
  auto *const mapped =
      static_cast<std::uint8_t *>(gen::Wrap_glMapNamedBufferRange(written_buffer, 0, length, coherent_write));
  CHECK(mapped != nullptr);
  if (mapped == nullptr) return;
  copy_into_named(current);
  GLint   values[2] = {-1, -1};
  GLsizei written = -1;
  std::uint32_t mark = current.sent();
  host.gl_resource_property(gl_unsignaled);
  gen::Wrap_glGetSynciv(fence, gl_sync_status, 2, &written, values);
  CHECK_EQ(values[0], gl_unsignaled);
  CHECK_EQ(values[1], -1);
  CHECK_EQ(written, 1);
  CHECK_EQ(current.sent() - mark, 1u);
  CHECK_EQ(current.sent_since(mark), ids::kCmd_glGetSynciv);
  mark = current.sent();
  host.gl_integer(gl_sync_fence);
  gen::Wrap_glGetSynciv(fence, gl_object_type, 1, nullptr, values);
  CHECK_EQ(values[0], static_cast<GLint>(gl_sync_fence));
  CHECK_EQ(current.sent() - mark, 1u);
  mark = current.sent();
  values[0] = 7;
  host.gl_bytes(nullptr, 0u);
  gen::Wrap_glGetSynciv(fence, gl_sync_status, 1, nullptr, values);
  CHECK_EQ(values[0], 7);
  CHECK_EQ(current.sent() - mark, 1u);
  mark = current.sent();
  host.gl_bytes(nullptr, 0u);
  gen::Wrap_glGetSynciv(fence, gl_sync_status, 0, nullptr, values);
  CHECK_EQ(values[0], 7);
  CHECK_EQ(current.sent() - mark, 1u);
  mark = current.sent();
  host.gl_resource_property(gl_signaled);
  host.gl_bytes(host_bytes, length);
  gen::Wrap_glGetSynciv(fence, gl_sync_status, 1, &written, values);
  CHECK_EQ(values[0], gl_signaled);
  CHECK_EQ(current.sent() - mark, 2u);
  if (current.sent() - mark != 2u) return;
  CHECK_EQ(current.sent_since(mark), ids::kCmd_glGetSynciv);
  CHECK_EQ(current.sent_since(mark + 1u), ids::kCmd_glGetNamedBufferSubData);
  CHECK_EQ(current.argument_since(mark + 1u, 0u), written_buffer);
  CHECK_EQ(current.argument_since(mark + 1u, 2u), length);
  CHECK(std::memcmp(mapped, host_bytes, length) == 0);
  CHECK(current.context().mappings().invariants_hold()); }

TEST(manual_calls, a_sync_query_without_a_current_context_sends_nothing)
{ Bare bare;
  GLint values[1] = {5};
  bare.calls.get_synciv(reinterpret_cast<void *>(0x9u), 0x9114u, 1, nullptr, values);
  CHECK_EQ(values[0], 5); }

namespace {

constexpr GLenum static_draw = 0x88E4u;

void data_bound(Current &current, std::uint32_t verdict)
{
    current.rig().root().manual().bind_buffer(array_buffer, written_buffer);
    current.rig().host().gl_errors_since_mark(verdict);
    gen::Wrap_glBufferData(array_buffer, 16, nullptr, static_draw);
}
void data_named(Current &current, std::uint32_t verdict)
{
    current.rig().host().gl_errors_since_mark(verdict);
    gen::Wrap_glNamedBufferData(written_buffer, 16, nullptr, static_draw);
}
void data_named_ext(Current &current, std::uint32_t verdict)
{
    current.rig().host().gl_errors_since_mark(verdict);
    gen::Wrap_glNamedBufferDataEXT(written_buffer, 16, nullptr, static_draw);
}
void storage_bound(Current &current, std::uint32_t verdict)
{
    current.rig().root().manual().bind_buffer(array_buffer, written_buffer);
    current.rig().host().gl_errors_since_mark(verdict);
    gen::Wrap_glBufferStorage(array_buffer, 16, nullptr, 0x0002u);
}
void storage_named(Current &current, std::uint32_t verdict)
{
    current.rig().host().gl_errors_since_mark(verdict);
    gen::Wrap_glNamedBufferStorage(written_buffer, 16, nullptr, 0x0002u);
}
void storage_named_ext(Current &current, std::uint32_t verdict)
{
    current.rig().host().gl_errors_since_mark(verdict);
    gen::Wrap_glNamedBufferStorageEXT(written_buffer, 16, nullptr, 0x0002u);
}
void pinned_data(Current &current, std::uint32_t verdict)
{
    constexpr GLenum pinned_target = av::glicd::PinnedBuffers::target;
    alignas(4096) static std::uint8_t pages[4096u];
    current.rig().root().manual().bind_buffer(pinned_target, written_buffer);
    current.rig().host().blob_import(0u, 0x0000700000000300ull);
    current.rig().host().gl_errors_since_mark(verdict);
    gen::Wrap_glBufferData(pinned_target, 64, pages, static_draw);
}

struct StoreRow {
    void (*call)(Current &, std::uint32_t);
    std::uint32_t command;
};

const StoreRow store_rows[] = {{data_bound, ids::kCmd_glBufferData},
                               {data_named, ids::kCmd_glNamedBufferData},
                               {data_named_ext, ids::kCmd_glNamedBufferDataEXT},
                               {storage_bound, ids::kCmd_glBufferStorage},
                               {storage_named, ids::kCmd_glNamedBufferStorage},
                               {storage_named_ext, ids::kCmd_glNamedBufferStorageEXT},
                               {pinned_data, ids::kCmd_glNamedBufferStorageMemEXT}};

std::uint8_t *map_and_write(Current &current)
{
    constexpr GLbitfield read_write = 0x0001u | 0x0002u;
    answer_size(current.rig().host(), 16);
    current.rig().host().gl_bytes(nullptr, 0u);
    known_storage(current, written_buffer, read_write);
    auto *const mapped = static_cast<std::uint8_t *>(gen::Wrap_glMapNamedBufferRange(written_buffer, 0, 16, read_write));
    CHECK(mapped != nullptr);
    if (mapped != nullptr) std::memset(mapped, 0x5A, 16u);
    return mapped;
}

struct VerdictTrail {
    std::uint32_t marked = 0u;
    std::uint32_t asked = 0u;
    std::uint32_t written = 0u;
    std::uint32_t replaced = 0u;
};

VerdictTrail verdict_trail(Current &current, std::uint32_t mark, std::uint32_t command)
{
    VerdictTrail trail;
    for (std::uint32_t at = mark; at < current.sent(); at++) {
        const std::uint32_t id = current.sent_since(at);
        trail.marked += id == glmem::kCmd_MarkGlErrors && trail.replaced == 0u ? 1u : 0u;
        trail.asked += id == glmem::kCmd_ErrorsSinceMark && trail.replaced == 1u ? 1u : 0u;
        trail.written += id == ids::kCmd_glNamedBufferSubData ? 1u : 0u;
        trail.replaced += id == command ? 1u : 0u;
    }
    return trail;
}

void check_still_mapped(Current &current)
{
    constexpr GLenum gl_buffer_mapped = 0x88BCu;
    CHECK_EQ(current.context().mappings().held(), 1u);
    GLint state = 0;
    gen::Wrap_glGetNamedBufferParameteriv(written_buffer, gl_buffer_mapped, &state);
    CHECK_EQ(state, 1);
    const std::uint32_t unmapped = current.sent();
    CHECK_EQ(gen::Wrap_glUnmapNamedBuffer(written_buffer), GLboolean{1});
    CHECK_EQ(current.sent() - unmapped, 1u);
    check_written(current, unmapped, 0u, 16u);
    CHECK(current.context().mappings().invariants_hold());
}

}

TEST(manual_calls, a_call_that_gives_a_mapped_buffer_a_new_store_ends_the_mapping_and_sends_nothing_the_client_wrote)
{ constexpr GLenum gl_buffer_mapped = 0x88BCu;
  for (const StoreRow &row : store_rows) {
    Current current;
    if (map_and_write(current) == nullptr) return;
    const std::uint32_t mark = current.sent();
    row.call(current, 0u);
    const VerdictTrail trail = verdict_trail(current, mark, row.command);
    CHECK_EQ(trail.marked, 1u);
    CHECK_EQ(trail.asked, 1u);
    CHECK_EQ(trail.written, 0u);
    CHECK_EQ(trail.replaced, 1u);
    CHECK_EQ(current.context().mappings().held(), 0u);
    GLint state = 1;
    gen::Wrap_glGetNamedBufferParameteriv(written_buffer, gl_buffer_mapped, &state);
    CHECK_EQ(state, 0);
    const std::uint32_t unmapped = current.sent();
    CHECK_EQ(gen::Wrap_glUnmapNamedBuffer(written_buffer), GLboolean{0});
    CHECK_EQ(current.sent(), unmapped);
    CHECK_EQ(current.error(), gl_invalid_operation);
    CHECK(current.context().mappings().invariants_hold());
  } }

TEST(manual_calls, a_new_store_that_immutable_storage_refuses_leaves_its_mapping_and_what_a_map_reads)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  constexpr GLbitfield read_write = 0x0001u | 0x0002u;
  std::uint8_t initial[16];
  for (std::uint32_t at = 0u; at < 16u; at++) initial[at] = static_cast<std::uint8_t>(0x30u + at);
  gen::Wrap_glNamedBufferStorage(written_buffer, 16, initial, read_write);
  std::uint32_t mark = current.sent();
  host.gl_errors_since_mark(gl_invalid_operation);
  gen::Wrap_glNamedBufferData(written_buffer, 16, nullptr, static_draw);
  CHECK_EQ(current.sent() - mark, 3u);
  CHECK_EQ(current.sent_since(mark + 1u), ids::kCmd_glNamedBufferData);
  host.gl_storage_state(storage_immutable, read_write | 0x0100u);
  host.gl_bytes(initial, 16u);
  auto *const mapped = static_cast<std::uint8_t *>(gen::Wrap_glMapNamedBufferRange(written_buffer, 0, 16, 0x0002u));
  CHECK(mapped != nullptr);
  if (mapped == nullptr) return;
  CHECK(std::memcmp(mapped, initial, 16u) == 0);
  mapped[0] = 0x77u;
  mark = current.sent();
  host.gl_errors_since_mark(gl_invalid_operation);
  host.gl_errors_since_mark(gl_invalid_operation);
  gen::Wrap_glNamedBufferData(written_buffer, 16, nullptr, static_draw);
  gen::Wrap_glNamedBufferStorage(written_buffer, 16, nullptr, read_write);
  CHECK_EQ(current.sent() - mark, 6u);
  CHECK_EQ(current.context().mappings().held(), 1u);
  mark = current.sent();
  CHECK_EQ(gen::Wrap_glUnmapNamedBuffer(written_buffer), GLboolean{1});
  CHECK_EQ(current.sent() - mark, 1u);
  check_written(current, mark, 0u, 1u);
  CHECK(current.context().mappings().invariants_hold()); }

namespace {

constexpr std::uint32_t gl_out_of_memory = 0x0505u;

struct Refusal {
    GLenum        bound;
    void (*call)();
    std::uint32_t error;
};

void usage_bound() { gen::Wrap_glBufferData(array_buffer, 16, nullptr, 0x88E3u); }
void usage_named() { gen::Wrap_glNamedBufferData(written_buffer, 16, nullptr, 0x1234u); }
void usage_named_ext() { gen::Wrap_glNamedBufferDataEXT(written_buffer, 16, nullptr, 0x88E7u); }
void usage_pinned()
{
    alignas(4096) static std::uint8_t pages[4096u];
    gen::Wrap_glBufferData(av::glicd::PinnedBuffers::target, 64, pages, 0x88EBu);
}
void negative_data() { gen::Wrap_glNamedBufferData(written_buffer, -1, nullptr, static_draw); }
void empty_storage_bound() { gen::Wrap_glBufferStorage(array_buffer, 0, nullptr, 0x0002u); }
void empty_storage_named() { gen::Wrap_glNamedBufferStorage(written_buffer, 0, nullptr, 0x0002u); }
void persistent_without_access() { gen::Wrap_glNamedBufferStorageEXT(written_buffer, 16, nullptr, 0x0040u); }
void coherent_without_persistent() { gen::Wrap_glNamedBufferStorage(written_buffer, 16, nullptr, 0x0082u); }

const Refusal refusals[] = {{array_buffer, usage_bound, gl_invalid_enum},
                            {0u, usage_named, gl_invalid_enum},
                            {0u, usage_named_ext, gl_invalid_enum},
                            {av::glicd::PinnedBuffers::target, usage_pinned, gl_invalid_enum},
                            {0u, negative_data, gl_invalid_value},
                            {array_buffer, empty_storage_bound, gl_invalid_value},
                            {0u, empty_storage_named, gl_invalid_value},
                            {0u, persistent_without_access, gl_invalid_value},
                            {0u, coherent_without_persistent, gl_invalid_value}};

}

TEST(manual_calls, a_store_call_the_spec_refuses_without_the_host_records_its_error_sends_nothing_and_keeps_the_mapping)
{ for (const Refusal &row : refusals) {
    Current current;
    if (map_and_write(current) == nullptr) return;
    if (row.bound != 0u) current.rig().root().manual().bind_buffer(row.bound, written_buffer);
    const std::uint32_t mark = current.sent();
    row.call();
    CHECK_EQ(current.sent(), mark);
    CHECK_EQ(current.context().take_error(), row.error);
    check_still_mapped(current);
  } }

TEST(manual_calls, a_store_the_host_refuses_keeps_the_mapping_and_what_the_client_wrote_into_it)
{ for (const StoreRow &row : store_rows) {
    Current current;
    if (map_and_write(current) == nullptr) return;
    const std::uint32_t mark = current.sent();
    row.call(current, gl_out_of_memory);
    const VerdictTrail trail = verdict_trail(current, mark, row.command);
    CHECK_EQ(trail.marked, 1u);
    CHECK_EQ(trail.replaced, 1u);
    CHECK_EQ(trail.asked, 1u);
    CHECK_EQ(trail.written, 0u);
    CHECK_EQ(current.context().take_error(), 0u);
    check_still_mapped(current);
  } }

TEST(manual_calls, storage_flags_gl_does_not_define_are_kept_only_once_the_host_takes_the_storage)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  constexpr GLbitfield write_only = 0x0002u, undefined_bit = 0x00010000u;
  const std::uint8_t   word[4] = {1u, 2u, 3u, 4u};
  constexpr std::uint32_t immutable = storage_immutable, dynamic_storage = 0x0100u;
  gen::Wrap_glNamedBufferStorage(7u, 16, nullptr, write_only | undefined_bit);
  std::uint32_t mark = current.sent();
  host.gl_storage_state(storage_mutable, 0x0103u);
  gen::Wrap_glNamedBufferSubData(7u, 0, sizeof word, word);
  CHECK_EQ(current.sent() - mark, 2u);
  CHECK_EQ(current.sent_since(mark), glmem::kCmd_BufferStorageState);
  CHECK_EQ(current.context().take_error(), 0u);
  gen::Wrap_glNamedBufferStorage(8u, 16, nullptr, write_only | undefined_bit);
  mark = current.sent();
  host.gl_storage_state(immutable, write_only | undefined_bit | dynamic_storage);
  gen::Wrap_glNamedBufferSubData(8u, 0, sizeof word, word);
  CHECK_EQ(current.sent() - mark, 1u);
  CHECK_EQ(current.context().take_error(), gl_invalid_operation);
  mark = current.sent();
  gen::Wrap_glNamedBufferStorage(9u, 16, nullptr, write_only | 0x0200u);
  CHECK_EQ(current.sent() - mark, 1u);
  CHECK_EQ(current.sent_since(mark), ids::kCmd_glNamedBufferStorage);
  CHECK(current.context().mappings().invariants_hold()); }

TEST(manual_calls, storage_waits_on_no_verdict_and_its_flags_hold_only_once_the_host_holds_the_storage_it_made)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  constexpr GLbitfield    write_only = 0x0002u;
  constexpr GLenum        storage_flags_query = 0x8220u;
  constexpr std::uint32_t immutable = storage_immutable, dynamic_storage = 0x0100u;
  const std::uint8_t      word[4] = {1u, 2u, 3u, 4u};
  for (GLuint buffer = 1u; buffer <= 3u; buffer++) gen::Wrap_glNamedBufferStorage(buffer, 16, nullptr, write_only);
  CHECK_EQ(current.sent(), 3u);
  for (std::uint32_t store = 0u; store < 3u; store++)
    CHECK_EQ(current.sent_since(store), ids::kCmd_glNamedBufferStorage);
  host.gl_storage_state(storage_none, 0u);
  gen::Wrap_glNamedBufferSubData(1u, 0, sizeof word, word);
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK_EQ(current.sent(), 5u);
  CHECK_EQ(current.sent_since(3u), glmem::kCmd_BufferStorageState);
  CHECK_EQ(current.argument_since(3u, 0u), 1u);
  CHECK_EQ(current.sent_since(4u), ids::kCmd_glNamedBufferSubData);
  CHECK(!current.context().mappings().holds(1u));
  gen::Wrap_glNamedBufferData(1u, 16, nullptr, static_draw);
  CHECK_EQ(current.sent(), 6u);
  CHECK_EQ(current.sent_since(5u), ids::kCmd_glNamedBufferData);
  host.gl_storage_state(immutable, 0x0042u | dynamic_storage);
  GLint flags = 7;
  gen::Wrap_glGetNamedBufferParameteriv(2u, storage_flags_query, &flags);
  CHECK_EQ(flags, 0x0142);
  CHECK_EQ(current.sent(), 7u);
  CHECK_EQ(current.sent_since(6u), glmem::kCmd_BufferStorageState);
  host.gl_storage_state(immutable, write_only | dynamic_storage);
  gen::Wrap_glNamedBufferSubData(3u, 0, sizeof word, word);
  CHECK_EQ(current.context().take_error(), gl_invalid_operation);
  CHECK_EQ(current.sent(), 8u);
  gen::Wrap_glGetNamedBufferParameteriv(3u, storage_flags_query, &flags);
  CHECK_EQ(flags, static_cast<GLint>(write_only));
  CHECK_EQ(current.sent(), 8u);
  CHECK(current.context().mappings().invariants_hold()); }

TEST(manual_calls, a_coherent_persistent_write_reaches_the_host_before_a_command_that_writes_its_buffer)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  answer_size(host, 32u);
  host.gl_bytes(nullptr, 0u);
  constexpr GLbitfield coherent_write = 0x0002u | 0x0040u | 0x0080u;
  known_storage(current, written_buffer, coherent_write);
  auto *const mapped = static_cast<std::uint8_t *>(gen::Wrap_glMapNamedBufferRange(written_buffer, 0, 32, coherent_write));
  CHECK(mapped != nullptr);
  if (mapped == nullptr) return;
  mapped[20] = 0x55u;
  std::uint32_t mark = current.sent();
  gen::Wrap_glClearNamedBufferSubData(written_buffer, format_r8, 16, 16, format_red, type_ubyte, nullptr);
  CHECK_EQ(current.sent() - mark, 2u);
  if (current.sent() - mark != 2u) return;
  check_written(current, mark, 20u, 1u);
  CHECK_EQ(current.sent_since(mark + 1u), ids::kCmd_glClearNamedBufferSubData);
  mapped[21] = 0x56u;
  mark = current.sent();
  gen::Wrap_glInvalidateBufferData(written_buffer);
  CHECK_EQ(current.sent() - mark, 2u);
  if (current.sent() - mark != 2u) return;
  check_written(current, mark, 21u, 1u);
  CHECK_EQ(current.sent_since(mark + 1u), ids::kCmd_glInvalidateBufferData); }

TEST(manual_calls, a_maps_state_is_answered_by_the_guest)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  constexpr GLenum map_length = 0x9120u, map_offset = 0x9121u, access_flags = 0x911Fu, mapped_name = 0x88BCu,
                   access = 0x88BBu, buffer_size = 0x8764u;
  gen::Wrap_glBindBuffer(array_buffer, 7u);
  answer_size(host, 64u);
  host.gl_bytes(nullptr, 0u);
  const GLbitfield unsynchronized_write = 0x0002u | 0x0020u;
  known_storage(current, 7u, unsynchronized_write);
  CHECK(gen::Wrap_glMapBufferRange(array_buffer, 8, 32, unsynchronized_write) != nullptr);
  const std::uint32_t sent = current.sent();
  GLint value = -1;
  gen::Wrap_glGetBufferParameteriv(array_buffer, map_length, &value);
  CHECK_EQ(value, 32);
  GLint64 wide = -1;
  gen::Wrap_glGetBufferParameteri64v(array_buffer, map_offset, &wide);
  CHECK_EQ(wide, 8);
  gen::Wrap_glGetNamedBufferParameteriv(7u, access_flags, &value);
  CHECK_EQ(value, static_cast<GLint>(unsynchronized_write));
  gen::Wrap_glGetNamedBufferParameteri64v(7u, mapped_name, &wide);
  CHECK_EQ(wide, 1);
  gen::Wrap_glGetNamedBufferParameterivEXT(7u, access, &value);
  CHECK_EQ(value, static_cast<GLint>(0x88B9u));
  CHECK_EQ(current.sent(), sent);
  const std::int32_t host_size = 64;
  host.gl_bytes(reinterpret_cast<const std::uint8_t *>(&host_size), sizeof host_size);
  gen::Wrap_glGetBufferParameteriv(array_buffer, buffer_size, &value);
  CHECK_EQ(value, 64);
  CHECK_EQ(current.sent() - sent, 1u);
  CHECK_EQ(current.sent_since(sent), ids::kCmd_glGetBufferParameteriv);
  host.gl_varint(0u);
  CHECK_EQ(current.error(), 0u);
  gen::Wrap_glBindBuffer(array_buffer, 0u);
  gen::Wrap_glGetBufferParameteriv(array_buffer, map_length, &value);
  CHECK_EQ(current.error(), gl_invalid_operation);
  const std::uint32_t before_unknown = current.sent();
  const std::int32_t  host_answer = 0;
  host.gl_bytes(reinterpret_cast<const std::uint8_t *>(&host_answer), sizeof host_answer);
  gen::Wrap_glGetBufferParameteriv(0x1234u, map_length, &value);
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK_EQ(current.sent_since(before_unknown), ids::kCmd_glGetBufferParameteriv);
  CHECK_EQ(current.argument_since(before_unknown, 0u), 0x1234u);
  const std::uint32_t before_zero = current.sent();
  const std::int32_t  host_zero = 0;
  host.gl_bytes(reinterpret_cast<const std::uint8_t *>(&host_zero), sizeof host_zero);
  gen::Wrap_glGetNamedBufferParameteriv(0u, map_length, &value);
  CHECK_EQ(current.sent() - before_zero, 1u);
  CHECK_EQ(current.sent_since(before_zero), ids::kCmd_glGetNamedBufferParameteriv); }

TEST(manual_calls, a_target_the_icd_does_not_keep_is_judged_by_the_host_and_raises_nothing_here)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  for (int asked = 0; asked < 5; asked++) host.gl_integer(0);
  CHECK(gen::Wrap_glMapBuffer(0x1234u, gl_read_write) == nullptr);
  CHECK(gen::Wrap_glMapBufferRange(0x1234u, 0, 1, 1u) == nullptr);
  CHECK(!gen::Wrap_glUnmapBuffer(0x1234u));
  gen::Wrap_glFlushMappedBufferRange(0x1234u, 0, 1);
  void *pointer = reinterpret_cast<void *>(0x1u);
  gen::Wrap_glGetBufferPointerv(0x1234u, gl_buffer_map_pointer, &pointer);
  CHECK(pointer == reinterpret_cast<void *>(0x1u));
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK_EQ(current.sent(), 5u);
  for (std::uint32_t asked = 0u; asked < 5u; asked++) {
    CHECK_EQ(current.sent_since(asked), ids::kCmd_glGetBufferParameteriv);
    CHECK_EQ(current.argument_since(asked, 0u), 0x1234u);
  }
  host.gl_integer(0);
  GLint mapped = 7;
  gen::Wrap_glGetBufferParameteriv(0x1234u, 0x88BCu, &mapped);
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK_EQ(current.sent(), 6u);
  CHECK_EQ(current.sent_since(5u), ids::kCmd_glGetBufferParameteriv);
  CHECK_EQ(current.argument_since(5u, 1u), 0x88BCu);
  CHECK(current.context().mappings().invariants_hold()); }

TEST(manual_calls, a_map_through_the_parameter_buffer_target_is_of_the_buffer_bound_there)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  constexpr GLenum   parameter_buffer = 0x80EEu;
  const std::uint8_t data[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  gen::Wrap_glBindBuffer(parameter_buffer, 7u);
  known_storage(current, 7u, gl_read_write);
  answer_size(host, sizeof data);
  host.gl_bytes(data, sizeof data);
  auto *const mapped = static_cast<std::uint8_t *>(gen::Wrap_glMapBuffer(parameter_buffer, gl_read_write));
  CHECK(mapped != nullptr);
  CHECK(mapped != nullptr && std::memcmp(mapped, data, sizeof data) == 0);
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK_EQ(current.sent_since(1u), ids::kCmd_glGetNamedBufferParameteri64v);
  CHECK_EQ(current.argument_since(1u, 0u), 7u);
  void *pointer = nullptr;
  gen::Wrap_glGetBufferPointerv(parameter_buffer, gl_buffer_map_pointer, &pointer);
  CHECK(pointer == mapped);
  CHECK(gen::Wrap_glUnmapBuffer(parameter_buffer) == 1u);
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK_EQ(current.context().mappings().held(), 0u); }

TEST(manual_calls, a_binding_the_icd_lost_track_of_is_asked_of_the_host_once_and_kept)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  constexpr GLenum   transform_feedback = 0x8E22u, feedback_buffer = 0x8C8Eu, feedback_binding = 0x8C8Fu;
  const std::uint8_t data[8] = {9, 8, 7, 6, 5, 4, 3, 2};
  gen::Wrap_glBindBuffer(feedback_buffer, 9u);
  gen::Wrap_glBindTransformFeedback(transform_feedback, 3u);
  CHECK_EQ(current.context().arrays().bound_buffer(feedback_buffer), av::glicd::ClientArrayState::unknown);
  host.gl_integer(9);
  known_storage(current, 9u, gl_read_write);
  answer_size(host, sizeof data);
  host.gl_bytes(data, sizeof data);
  auto *const mapped = static_cast<std::uint8_t *>(gen::Wrap_glMapBuffer(feedback_buffer, gl_read_write));
  CHECK(mapped != nullptr && std::memcmp(mapped, data, sizeof data) == 0);
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK_EQ(current.sent_since(2u), ids::kCmd_glGetIntegerv);
  CHECK_EQ(current.argument_since(2u, 0u), feedback_binding);
  CHECK_EQ(current.sent_since(3u), ids::kCmd_glGetNamedBufferParameteri64v);
  CHECK_EQ(current.argument_since(3u, 0u), 9u);
  CHECK_EQ(current.context().arrays().bound_buffer(feedback_buffer), 9u);
  CHECK(gen::Wrap_glUnmapBuffer(feedback_buffer) == 1u);
  CHECK_EQ(current.context().take_error(), 0u);
  for (std::uint32_t at = 4u; at < current.sent(); at++) CHECK(current.sent_since(at) != ids::kCmd_glGetIntegerv); }

TEST(manual_calls, a_multi_bind_leaves_the_general_binding_and_a_map_there_is_of_the_buffer_bound_before)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  constexpr GLenum   uniform = 0x8A11u, storage = 0x90D2u;
  const GLuint       several[] = {8u, 9u};
  const GLintptr     offsets[] = {0, 0};
  const GLsizeiptr   sizes[] = {16, 16};
  const std::uint8_t data[8] = {4, 4, 4, 4, 2, 2, 2, 2};
  gen::Wrap_glBindBuffer(uniform, 7u);
  gen::Wrap_glBindBuffersBase(uniform, 0u, 2, several);
  gen::Wrap_glBindBuffersRange(uniform, 0u, 2, several, offsets, sizes);
  gen::Wrap_glBindBuffersBase(uniform, 0u, 2, nullptr);
  CHECK_EQ(current.context().arrays().bound_buffer(uniform), 7u);
  known_storage(current, 7u, gl_read_write);
  answer_size(host, sizeof data);
  host.gl_bytes(data, sizeof data);
  auto *const mapped = static_cast<std::uint8_t *>(gen::Wrap_glMapBuffer(uniform, gl_read_write));
  CHECK(mapped != nullptr && std::memcmp(mapped, data, sizeof data) == 0);
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK_EQ(current.sent(), 6u);
  CHECK_EQ(current.sent_since(4u), ids::kCmd_glGetNamedBufferParameteri64v);
  CHECK_EQ(current.argument_since(4u, 0u), 7u);
  CHECK(current.context().shadows().trusted());
  gen::Wrap_glBindBuffer(storage, 5u);
  gen::Wrap_glBindBuffersBase(storage, 0u, 2, several);
  CHECK_EQ(current.context().arrays().bound_buffer(storage), 5u);
  CHECK(!current.context().shadows().trusted()); }

TEST(manual_calls, a_binding_asked_of_a_host_that_never_answers_maps_nothing_and_sends_nothing_more)
{ Current current;
  constexpr GLenum feedback_buffer = 0x8C8Eu;
  gen::Wrap_glBindBuffer(feedback_buffer, 9u);
  gen::Wrap_glBindTransformFeedback(0x8E22u, 3u);
  current.rig().kmt().withhold_answer_at(1u);
  CHECK(gen::Wrap_glMapBuffer(feedback_buffer, gl_read_write) == nullptr);
  const std::uint32_t sent = current.sent();
  CHECK_EQ(current.sent_since(sent - 1u), ids::kCmd_glGetIntegerv);
  CHECK_EQ(current.context().arrays().bound_buffer(feedback_buffer), av::glicd::ClientArrayState::unknown);
  CHECK_EQ(current.context().mappings().held(), 0u);
  CHECK(gen::Wrap_glMapBuffer(feedback_buffer, gl_read_write) == nullptr);
  CHECK_EQ(current.sent(), sent); }

TEST(manual_calls, map_refusals_are_recorded)
{ Current current;
  void *pointer = reinterpret_cast<void *>(0x1u);
  gen::Wrap_glBindBuffer(array_buffer, 7u);
  CHECK(gen::Wrap_glMapBuffer(array_buffer, 0x1234u) == nullptr);
  CHECK_EQ(current.error(), gl_invalid_enum);
  CHECK(gen::Wrap_glMapNamedBuffer(7u, 0x1234u) == nullptr);
  CHECK_EQ(current.error(), gl_invalid_enum);
  CHECK(gen::Wrap_glMapBufferRange(array_buffer, 0, -1, 1u) == nullptr);
  CHECK_EQ(current.error(), gl_invalid_value);
  CHECK(gen::Wrap_glMapNamedBufferRange(7u, 0, -1, 1u) == nullptr);
  CHECK_EQ(current.error(), gl_invalid_value);
  CHECK_EQ(current.sent(), 1u);
  gen::Wrap_glBindBuffer(array_buffer, 0u);
  gen::Wrap_glGetBufferPointerv(array_buffer, gl_buffer_map_pointer, &pointer);
  CHECK_EQ(current.error(), gl_invalid_operation);
  gen::Wrap_glGetBufferPointerv(array_buffer, 0x1234u, &pointer);
  CHECK_EQ(current.error(), gl_invalid_enum);
  gen::Wrap_glGetBufferPointerv(array_buffer, gl_buffer_map_pointer, nullptr);
  gen::Wrap_glGetNamedBufferPointerv(7u, 0x1234u, &pointer);
  CHECK_EQ(current.error(), gl_invalid_enum);
  gen::Wrap_glGetNamedBufferPointerv(7u, gl_buffer_map_pointer, nullptr);
  pointer = reinterpret_cast<void *>(0x1u);
  gen::Wrap_glGetNamedBufferPointerv(7u, gl_buffer_map_pointer, &pointer);
  CHECK(pointer == nullptr);
  CHECK(!gen::Wrap_glUnmapNamedBuffer(7u));
  CHECK_EQ(current.error(), gl_invalid_operation);
  gen::Wrap_glFlushMappedNamedBufferRange(7u, 0, 1);
  CHECK_EQ(current.error(), gl_invalid_operation);
  CHECK_EQ(current.sent(), 2u);
  const GLuint several[] = {7u};
  gen::Wrap_glBindBuffersBase(0x8A11u, 0u, 1, several);
  CHECK(!gen::Wrap_glUnmapBuffer(0x8A11u));
  CHECK_EQ(current.error(), gl_invalid_operation);
  CHECK_EQ(current.sent(), 3u);
  CHECK_EQ(current.sent_since(2u), ids::kCmd_glBindBuffersBase); }

TEST(manual_calls, the_ext_direct_state_calls_are_refused_without_a_host_call)
{ Current current;
  CHECK(gen::Wrap_glMapNamedBufferEXT(1u, 0x88B8u) == nullptr);
  CHECK_EQ(current.error(), gl_invalid_operation);
  CHECK(gen::Wrap_glMapNamedBufferRangeEXT(1u, 0, 4, 1u) == nullptr);
  CHECK(!gen::Wrap_glUnmapNamedBufferEXT(1u));
  gen::Wrap_glFlushMappedNamedBufferRangeEXT(1u, 0, 4);
  void *pointer = nullptr;
  gen::Wrap_glGetNamedBufferPointervEXT(1u, 0x88BDu, &pointer);
  CHECK_EQ(current.error(), gl_invalid_operation);
  gen::Wrap_glGetPointerIndexedvEXT(0u, 0u, &pointer);
  CHECK_EQ(current.error(), gl_invalid_operation);
  gen::Wrap_glGetPointeri_vEXT(0u, 0u, &pointer);
  CHECK_EQ(current.error(), gl_invalid_operation);
  gen::Wrap_glGetVertexArrayPointervEXT(1u, 0u, &pointer);
  CHECK_EQ(current.error(), gl_invalid_operation);
  gen::Wrap_glGetVertexArrayPointeri_vEXT(1u, 0u, 0u, &pointer);
  CHECK_EQ(current.error(), gl_invalid_operation);
  CHECK_EQ(current.sent(), 0u); }

TEST(manual_calls, the_debug_callback_is_kept_for_the_pointer_query)
{ Current current;
  int user = 0;
  gen::Wrap_glDebugMessageCallback(reinterpret_cast<GLDEBUGPROC>(0x4000u), &user);
  void *answer = nullptr;
  gen::Wrap_glGetPointerv(0x8244u, &answer);
  CHECK(answer == reinterpret_cast<void *>(0x4000u));
  gen::Wrap_glGetPointerv(0x8245u, &answer);
  CHECK(answer == &user);
  gen::Wrap_glGetPointerv(0x1234u, &answer);
  CHECK_EQ(current.error(), gl_invalid_enum);
  gen::Wrap_glGetPointerv(0x8244u, nullptr);
  CHECK_EQ(current.sent(), 0u); }

TEST(manual_calls, a_bindless_handle_is_used_only_after_this_share_group_was_given_it)
{ Current current;
  const GLuint64 stranger = 0x77u;
  gen::Wrap_glUniformHandleui64ARB(3, stranger);
  CHECK_EQ(current.error(), gl_invalid_operation);
  gen::Wrap_glMakeTextureHandleResidentARB(stranger);
  CHECK_EQ(current.error(), gl_invalid_operation);
  gen::Wrap_glProgramUniformHandleui64ARB(2u, 3, stranger);
  CHECK_EQ(current.error(), gl_invalid_operation);
  CHECK_EQ(current.sent(), 0u);
  current.rig().host().gl_varint(0x1234u);
  const GLuint64 handle = gen::Wrap_glGetTextureHandleARB(9u);
  CHECK_EQ(handle, 0x1234u);
  const std::uint32_t before = current.sent();
  gen::Wrap_glUniformHandleui64ARB(3, handle);
  CHECK_EQ(current.sent() - before, 1u);
  gen::Wrap_glMakeImageHandleResidentARB(handle, 0x88B9u);
  CHECK_EQ(current.error(), gl_invalid_operation);
  const std::uint32_t resident = current.sent();
  gen::Wrap_glMakeTextureHandleResidentARB(handle);
  CHECK_EQ(current.sent() - resident, 1u);
  const GLuint64 two[2] = {handle, stranger};
  gen::Wrap_glUniformHandleui64vARB(3, 2, two);
  CHECK_EQ(current.error(), gl_invalid_operation);
  const GLuint deleted = 9u;
  gen::Wrap_glDeleteTextures(1, &deleted);
  gen::Wrap_glUniformHandleui64ARB(3, handle);
  CHECK_EQ(current.error(), gl_invalid_operation); }

TEST(manual_calls, legacy_client_arrays_are_kept_by_the_guest_and_sent_with_the_draw_that_reads_them)
{ Current current;
  const float positions[8] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
  gen::Wrap_glEnableClientState(0x8074u);
  gen::Wrap_glVertexPointer(2, gl_float, 0, positions);
  CHECK_EQ(current.sent(), 0u);
  const GLuint scratch = 7u;
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&scratch), sizeof scratch);
  gen::Wrap_glDrawArrays(gl_triangles, 1, 3);
  const std::uint32_t first[] = {ids::kCmd_glGenBuffers,    ids::kCmd_glBindBuffer,       ids::kCmd_glBufferData,
                                 ids::kCmd_glBufferSubData, ids::kCmd_glVertexPointer,    ids::kCmd_glEnableClientState,
                                 ids::kCmd_glBindBuffer,    ids::kCmd_glDrawArrays};
  CHECK_EQ(current.sent(), 8u);
  for (std::uint32_t index = 0u; index < 8u; index++) CHECK_EQ(current.sent_since(index), first[index]);
  CHECK_EQ(current.argument_since(1u, 1u), 7u);
  CHECK_EQ(current.argument_since(3u, 1u), 16u);
  CHECK_EQ(current.argument_since(3u, 2u), 24u);
  gen::Wrap_glDrawArrays(gl_triangles, 0, 4);
  CHECK_EQ(current.sent(), 14u);
  CHECK_EQ(current.sent_since(8u), ids::kCmd_glBindBuffer);
  CHECK_EQ(current.sent_since(12u), ids::kCmd_glBindBuffer);
  CHECK_EQ(current.sent_since(13u), ids::kCmd_glDrawArrays);
  gen::Wrap_glDisableClientState(0x8074u);
  CHECK_EQ(current.sent_since(14u), ids::kCmd_glDisableClientState);
  gen::Wrap_glDrawArrays(gl_triangles, 0, 4);
  CHECK_EQ(current.sent(), 16u);
  CHECK_EQ(current.sent_since(15u), ids::kCmd_glDrawArrays); }

TEST(manual_calls, client_indices_are_staged_with_the_arrays_and_the_element_binding_is_restored)
{ Current current;
  const float positions[8] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
  const std::uint16_t indices[] = {0, 1, 2, 2, 3, 0};
  gen::Wrap_glEnableClientState(0x8074u);
  gen::Wrap_glVertexPointer(2, gl_float, 0, positions);
  const GLuint scratch = 7u;
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&scratch), sizeof scratch);
  gen::Wrap_glDrawElements(gl_triangles, 6, gl_unsigned_short, indices);
  const std::uint32_t expected[] = {ids::kCmd_glGenBuffers,    ids::kCmd_glBindBuffer,    ids::kCmd_glBufferData,
                                    ids::kCmd_glBufferSubData, ids::kCmd_glVertexPointer, ids::kCmd_glEnableClientState,
                                    ids::kCmd_glBufferSubData, ids::kCmd_glBindBuffer,    ids::kCmd_glBindBuffer,
                                    ids::kCmd_glDrawElements,  ids::kCmd_glBindBuffer};
  CHECK_EQ(current.sent(), 11u);
  for (std::uint32_t index = 0u; index < 11u; index++) CHECK_EQ(current.sent_since(index), expected[index]);
  CHECK_EQ(current.argument_since(8u, 0u), element_array_buffer);
  CHECK_EQ(current.argument_since(8u, 1u), 7u);
  CHECK_EQ(current.argument_since(10u, 0u), element_array_buffer);
  CHECK_EQ(current.argument_since(10u, 1u), 0u);
  CHECK_EQ(current.error(), 0u); }

TEST(manual_calls, client_indices_without_client_arrays_are_staged_alone)
{ Current current;
  const std::uint16_t indices[] = {0, 1, 2};
  const GLuint        scratch = 7u;
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&scratch), sizeof scratch);
  gen::Wrap_glDrawElements(gl_triangles, 3, gl_unsigned_short, indices);
  const std::uint32_t expected[] = {ids::kCmd_glGenBuffers,    ids::kCmd_glBindBuffer,   ids::kCmd_glBufferData,
                                    ids::kCmd_glBufferSubData, ids::kCmd_glBindBuffer,   ids::kCmd_glBindBuffer,
                                    ids::kCmd_glDrawElements,  ids::kCmd_glBindBuffer};
  CHECK_EQ(current.sent(), 8u);
  for (std::uint32_t index = 0u; index < 8u; index++) CHECK_EQ(current.sent_since(index), expected[index]);
  CHECK_EQ(current.error(), 0u); }

TEST(manual_calls, an_array_in_a_buffer_is_sent_at_once_and_a_client_array_is_dropped_from_the_host_at_begin)
{ Current current;
  const float colors[12] = {};
  gen::Wrap_glBindBuffer(array_buffer, 4u);
  gen::Wrap_glColorPointer(3, gl_float, 0, reinterpret_cast<const void *>(0x20u));
  gen::Wrap_glEnableClientState(0x8076u);
  const std::uint32_t expected[] = {ids::kCmd_glBindBuffer, ids::kCmd_glColorPointer, ids::kCmd_glEnableClientState};
  CHECK_EQ(current.sent(), 3u);
  for (std::uint32_t index = 0u; index < 3u; index++) CHECK_EQ(current.sent_since(index), expected[index]);
  gen::Wrap_glBindBuffer(array_buffer, 0u);
  gen::Wrap_glColorPointer(3, gl_float, 0, colors);
  gen::Wrap_glEnableClientState(0x8078u);
  CHECK_EQ(current.sent(), 4u);
  gen::Wrap_glTexCoordPointer(2, gl_float, 0, colors);
  CHECK_EQ(current.sent(), 4u);
  const GLuint scratch = 7u;
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&scratch), sizeof scratch);
  gen::Wrap_glDrawArrays(gl_triangles, 0, 2);
  const std::uint32_t before = current.sent();
  gen::Wrap_glBegin(gl_triangles);
  CHECK_EQ(current.sent(), before + 3u);
  CHECK_EQ(current.sent_since(before), ids::kCmd_glDisableClientState);
  CHECK_EQ(current.sent_since(before + 2u), ids::kCmd_glBegin);
  gen::Wrap_glArrayElement(1);
  CHECK_EQ(current.sent(), before + 5u);
  CHECK_EQ(current.sent_since(before + 3u), ids::kCmd_glMultiTexCoord4fv);
  CHECK_EQ(current.sent_since(before + 4u), ids::kCmd_glColor4fv); }

TEST(manual_calls, client_array_errors_are_recorded_without_a_host_call)
{ Current current;
  const float data[4] = {};
  gen::Wrap_glVertexPointer(2, gl_float, -1, data);
  CHECK_EQ(current.error(), gl_invalid_value);
  gen::Wrap_glVertexPointer(1, gl_float, 0, data);
  CHECK_EQ(current.error(), gl_invalid_value);
  gen::Wrap_glVertexPointer(2, 0x1401u, 0, data);
  CHECK_EQ(current.error(), gl_invalid_enum);
  gen::Wrap_glEnableClientState(0x1234u);
  CHECK_EQ(current.error(), gl_invalid_enum);
  gen::Wrap_glClientActiveTexture(0x1234u);
  CHECK_EQ(current.error(), gl_invalid_enum);
  gen::Wrap_glInterleavedArrays(0x1234u, 0, data);
  CHECK_EQ(current.error(), gl_invalid_enum);
  gen::Wrap_glInterleavedArrays(0x2A20u, -1, data);
  CHECK_EQ(current.error(), gl_invalid_value);
  gen::Wrap_glDrawArraysIndirect(gl_triangles, nullptr);
  CHECK_EQ(current.sent(), 1u);
  gen::Wrap_glEnableClientState(0x8074u);
  gen::Wrap_glVertexPointer(2, gl_float, 0, data);
  gen::Wrap_glDrawArraysIndirect(gl_triangles, nullptr);
  CHECK_EQ(current.error(), gl_invalid_operation);
  CHECK_EQ(current.sent(), 1u); }

TEST(manual_calls, interleaved_arrays_set_every_array_of_the_format)
{ Current current;
  const float data[12] = {};
  const GLuint scratch = 7u;
  gen::Wrap_glInterleavedArrays(0x2A26u, 0, data);
  CHECK_EQ(current.sent(), 0u);
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&scratch), sizeof scratch);
  gen::Wrap_glDrawArrays(gl_triangles, 0, 1);
  std::uint32_t enables = 0u, pointers = 0u;
  const std::uint32_t total = current.sent();
  for (std::uint32_t index = 0u; index < total; index++) {
    const std::uint32_t id = current.sent_since(index);
    enables += id == ids::kCmd_glEnableClientState ? 1u : 0u;
    pointers += id == ids::kCmd_glVertexPointer || id == ids::kCmd_glColorPointer || id == ids::kCmd_glNormalPointer ? 1u : 0u;
  }
  CHECK_EQ(enables, 3u);
  CHECK_EQ(pointers, 3u); }

TEST(manual_calls, client_array_calls_keep_the_arrays_in_the_guest_and_refuse_what_gl_refuses_without_the_host)
{ Current current;
  ManualCalls &calls = current.rig().root().manual();
  const float positions[8] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
  calls.client_state(0x8074u, true);
  calls.array_pointer(av::glicd::ClientVertexState::vertex_slot, 2, gl_float, 0, positions);
  CHECK(current.context().vertex().client_active());
  CHECK_EQ(current.sent(), 0u);
  calls.client_state(0x1234u, true);
  CHECK_EQ(current.error(), gl_invalid_enum);
  calls.array_pointer(av::glicd::ClientVertexState::vertex_slot, 1, gl_float, 0, positions);
  CHECK_EQ(current.error(), gl_invalid_value);
  calls.client_active_texture(0x1234u);
  CHECK_EQ(current.error(), gl_invalid_enum);
  calls.interleaved_arrays(0x1234u, 0, positions);
  CHECK_EQ(current.error(), gl_invalid_enum);
  calls.array_element(-1);
  CHECK_EQ(current.error(), gl_invalid_value);
  CHECK_EQ(current.sent(), 0u);
  calls.client_active_texture(0x84C1u);
  CHECK_EQ(current.context().vertex().texcoord_unit(), 1u);
  CHECK_EQ(current.sent(), 1u);
  CHECK_EQ(current.sent_since(0u), ids::kCmd_glClientActiveTexture);
  const GLuint scratch = 7u;
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&scratch), sizeof scratch);
  CHECK(calls.stage_arrays(0, 4));
  std::uint32_t subdata = 0u;
  for (std::uint32_t index = 1u; index < current.sent(); index++)
    if (current.sent_since(index) == ids::kCmd_glBufferSubData) {
      subdata++;
      CHECK_EQ(current.argument_since(index, 2u), 32u);
    }
  CHECK_EQ(subdata, 1u);
  const std::uint32_t staged = current.sent();
  calls.finish_client_draw();
  CHECK_EQ(current.sent(), staged); }

TEST(manual_calls, immediate_mode_reads_each_client_array_by_element_and_turns_off_what_a_draw_turned_on)
{ Current current;
  ManualCalls &calls = current.rig().root().manual();
  const float data[8] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
  calls.interleaved_arrays(0x2A20u, 0, data);
  CHECK_EQ(current.context().vertex().client_slots(),
           std::uint64_t{1} << av::glicd::ClientVertexState::vertex_slot);
  CHECK_EQ(current.sent(), 0u);
  calls.array_element(2);
  CHECK_EQ(current.sent(), 1u);
  CHECK_EQ(current.sent_since(0u), ids::kCmd_glVertex4fv);
  calls.begin_primitives();
  CHECK_EQ(current.sent(), 1u);
  const GLuint scratch = 7u;
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&scratch), sizeof scratch);
  CHECK(calls.stage_arrays(0, 4));
  calls.finish_client_draw();
  const std::uint32_t before = current.sent();
  calls.begin_primitives();
  CHECK_EQ(current.sent(), before + 1u);
  CHECK_EQ(current.sent_since(before), ids::kCmd_glDisableClientState);
  CHECK_EQ(current.argument_since(before, 0u), 0x8074u); }

TEST(manual_calls, client_indices_are_staged_into_the_scratch_buffer_whose_binding_the_finished_draw_lets_go_of)
{ Current current;
  ManualCalls &calls = current.rig().root().manual();
  CHECK(!calls.refuse_indirect_draw());
  const std::uint16_t indices[] = {0, 1, 2};
  const void        *at = indices;
  const GLuint       scratch = 7u;
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&scratch), sizeof scratch);
  CHECK(calls.stage_elements(gl_unsigned_short, 3, at, 0));
  CHECK(at != static_cast<const void *>(indices));
  CHECK(current.context().vertex().indexed());
  const std::uint32_t before = current.sent();
  calls.finish_client_draw();
  CHECK_EQ(current.sent(), before + 1u);
  CHECK_EQ(current.sent_since(before), ids::kCmd_glBindBuffer);
  CHECK_EQ(current.argument_since(before, 0u), element_array_buffer);
  CHECK_EQ(current.argument_since(before, 1u), 0u);
  CHECK(!current.context().vertex().indexed());
  calls.finish_client_draw();
  CHECK_EQ(current.sent(), before + 1u);
  const float positions[8] = {};
  calls.client_state(0x8074u, true);
  calls.array_pointer(av::glicd::ClientVertexState::vertex_slot, 2, gl_float, 0, positions);
  CHECK(calls.refuse_indirect_draw());
  CHECK_EQ(current.error(), gl_invalid_operation);
  const GLint firsts[] = {0, 2}, counts[] = {2, 2};
  CHECK(calls.stage_multi_arrays(firsts, counts, 2));
  const void *wrong = indices;
  CHECK(!calls.stage_elements(gl_float, 3, wrong, 0));
  CHECK_EQ(current.error(), gl_invalid_enum);
  CHECK(wrong == static_cast<const void *>(indices)); }

TEST(manual_calls, a_texture_handle_is_usable_once_given_and_forgotten_when_its_texture_is_deleted)
{ Current current;
  ManualCalls      &calls = current.rig().root().manual();
  av::ScriptedHost &host = current.rig().host();
  const GLuint64    stranger = 0x77u;
  CHECK(!calls.handle_resident(stranger, false));
  CHECK_EQ(current.error(), gl_invalid_operation);
  calls.make_handle_resident(stranger, false, true, 0u);
  CHECK_EQ(current.error(), gl_invalid_operation);
  CHECK_EQ(current.sent(), 0u);
  host.gl_varint(0x1234u);
  const GLuint64 handle = calls.texture_handle(9u, 0u, false);
  CHECK_EQ(handle, 0x1234u);
  CHECK_EQ(current.sent_since(0u), ids::kCmd_glGetTextureHandleARB);
  host.gl_varint(0x5678u);
  CHECK_EQ(calls.texture_handle(9u, 3u, true), 0x5678u);
  CHECK_EQ(current.sent_since(1u), ids::kCmd_glGetTextureSamplerHandleARB);
  calls.make_handle_resident(handle, false, true, 0u);
  CHECK_EQ(current.sent_since(2u), ids::kCmd_glMakeTextureHandleResidentARB);
  host.gl_varint(1u);
  CHECK(calls.handle_resident(handle, false));
  CHECK_EQ(current.sent_since(3u), ids::kCmd_glIsTextureHandleResidentARB);
  calls.make_handle_resident(handle, false, false, 0u);
  CHECK_EQ(current.sent_since(4u), ids::kCmd_glMakeTextureHandleNonResidentARB);
  calls.make_handle_resident(handle, true, true, 0x88B9u);
  CHECK_EQ(current.error(), gl_invalid_operation);
  CHECK_EQ(current.sent(), 5u);
  const GLuint deleted = 9u;
  calls.delete_textures(1, &deleted);
  CHECK_EQ(current.sent_since(5u), ids::kCmd_glDeleteTextures);
  CHECK(!calls.handle_resident(handle, false));
  CHECK_EQ(current.error(), gl_invalid_operation);
  CHECK_EQ(current.sent(), 6u); }

TEST(manual_calls, a_program_string_is_read_into_as_many_bytes_as_the_host_says_the_program_has)
{ Current current;
  ManualCalls      &calls = current.rig().root().manual();
  av::ScriptedHost &host = current.rig().host();
  const char text[] = "!!ARBvp1.0";
  host.gl_integer(static_cast<std::int32_t>(sizeof text));
  host.gl_bytes(reinterpret_cast<const std::uint8_t *>(text), sizeof text);
  char program[32] = {};
  calls.program_string(0x8620u, 0x8628u, program);
  CHECK(std::strcmp(program, text) == 0);
  CHECK_EQ(current.context().vertex().program_length(), sizeof text);
  CHECK_EQ(current.sent(), 2u);
  CHECK_EQ(current.sent_since(0u), ids::kCmd_glGetProgramivARB);
  CHECK_EQ(current.argument_since(0u, 1u), 0x8627u);
  CHECK_EQ(current.sent_since(1u), ids::kCmd_glGetProgramStringARB);
  CHECK_EQ(current.argument_since(1u, 3u), sizeof text); }

TEST(manual_calls, a_program_replaced_without_a_link_asks_for_its_locations_again_and_sends_nothing_itself)
{ Current current;
  ManualCalls      &calls = current.rig().root().manual();
  av::ScriptedHost &host = current.rig().host();
  host.gl_varint(4u);
  CHECK_EQ(calls.uniform_location(5u, "transform"), 4);
  const std::uint32_t sent = current.sent();
  calls.program_replaced(5u);
  CHECK_EQ(current.sent(), sent);
  host.gl_varint(6u);
  CHECK_EQ(calls.uniform_location(5u, "transform"), 6);
  CHECK_EQ(current.sent(), sent + 1u);
  calls.program_replaced(8u);
  CHECK_EQ(calls.uniform_location(5u, "transform"), 6);
  CHECK_EQ(current.sent(), sent + 1u); }

TEST(manual_calls, with_nothing_current_nothing_is_sent_or_answered)
{ GlIcdRig rig;
  rig.load_with_format();
  ManualCalls &calls = rig.root().manual();
  GLuint name = 0u;
  void  *pointer = reinterpret_cast<void *>(0x1u);
  GLint  value = 7;
  calls.pixel_store(0x0D05u, 1);
  calls.pixel_store(0x0D05u, 1.0f);
  calls.bind_buffer(array_buffer, 1u);
  calls.delete_buffers(1, &name);
  calls.gen_buffers(1, &name);
  calls.gen_textures(1, &name);
  calls.gen_vertex_arrays(1, &name);
  calls.bind_vertex_array(1u);
  calls.delete_vertex_arrays(1, &name);
  calls.buffer_data(array_buffer, 0, nullptr, 0u);
  calls.buffer_storage(array_buffer, 0, nullptr, 0u);
  calls.named_buffer_data(1u, 0, nullptr, 0u);
  calls.named_buffer_storage(1u, 0, nullptr, 0u);
  calls.vertex_attrib_pointer(0u, 1, gl_float, 0u, 0, nullptr);
  calls.enable_vertex_attrib_array(0u, true);
  calls.draw_arrays(gl_triangles, 0, 3, -1);
  calls.draw_elements(gl_triangles, 3, gl_unsigned_short, nullptr, -1);
  calls.draw_range_elements(gl_triangles, 0u, 2u, 3, gl_unsigned_short, nullptr);
  calls.flush();
  CHECK_EQ(calls.client_wait_sync(nullptr, 0u, 0u), 0x911Du);
  calls.debug_message_callback(nullptr, nullptr);
  calls.link_program(1u);
  calls.delete_program(1u);
  CHECK_EQ(calls.attrib_location(1u, "a"), -1);
  CHECK_EQ(calls.uniform_location(1u, "a"), -1);
  calls.integers(0x0BA2u, &value);
  CHECK_EQ(value, 7);
  CHECK(calls.string(0x1F00u) == nullptr);
  CHECK(calls.string_i(0x1F03u, 0u) == nullptr);
  CHECK(calls.map_buffer(array_buffer, 0x88B8u) == nullptr);
  CHECK(calls.map_buffer_range(array_buffer, 0, 1, 1u) == nullptr);
  CHECK(calls.map_named_buffer(1u, 0x88B8u) == nullptr);
  CHECK(calls.map_named_buffer_range(1u, 0, 1, 1u) == nullptr);
  CHECK(!calls.unmap_buffer(array_buffer));
  CHECK(!calls.unmap_named_buffer(1u));
  calls.flush_mapped_range(array_buffer, 0, 1);
  calls.flush_mapped_named_range(1u, 0, 1);
  calls.refuse();
  calls.buffer_pointer(array_buffer, 0x88BDu, &pointer);
  calls.named_buffer_pointer(1u, 0x88BDu, &pointer);
  std::int64_t state = 7;
  CHECK(!calls.buffer_map_state(array_buffer, 0x9120u, state));
  CHECK(!calls.named_buffer_map_state(1u, 0x9120u, state));
  CHECK_EQ(state, 7);
  calls.attribute_pointer(0u, 0x8645u, &pointer);
  calls.pointer(0x8244u, &pointer);
  CHECK(pointer == reinterpret_cast<void *>(0x1u));
  calls.buffer_sub_data(array_buffer, 0, 1, &value);
  calls.named_buffer_sub_data(1u, 0, 1, &value);
  calls.named_buffer_sub_data_ext(1u, 0, 1, &value);
  calls.get_buffer_sub_data(array_buffer, 0, 1, &value);
  calls.get_named_buffer_sub_data(1u, 0, 1, &value);
  calls.get_named_buffer_sub_data_ext(1u, 0, 1, &value);
  calls.named_buffer_data_ext(1u, 1, &value, 0x88E4u);
  calls.named_buffer_storage_ext(1u, 1, &value, 0u);
  CHECK(!calls.stage_upload(&value, std::size_t{1} << 20u));
  CHECK(!calls.stage_download(&value, std::size_t{1} << 20u));
  calls.finish_upload();
  calls.finish_download(&value, 1u);
  calls.host_writes_target(array_buffer);
  calls.host_writes_buffer(1u);
  calls.bind_buffer_indexed(0x90D2u, 1u);
  calls.bind_buffers_indexed(0x90D2u);
  calls.shaders_write_buffers();
  calls.client_attributes_popped();
  char program[4] = {};
  calls.program_string(0x8620u, 0x8628u, program);
  calls.array_pointer(av::glicd::ClientVertexState::vertex_slot, 2, gl_float, 0, &value);
  calls.client_state(0x8074u, true);
  calls.client_active_texture(0x84C1u);
  calls.interleaved_arrays(0x2A20u, 0, &value);
  calls.array_element(0);
  calls.begin_primitives();
  const void *indices = &value;
  const GLint firsts[1] = {0}, counts[1] = {1};
  CHECK(calls.stage_arrays(0, 1));
  CHECK(calls.stage_elements(gl_unsigned_short, 1, indices, 0));
  CHECK(indices == &value);
  CHECK(calls.stage_multi_arrays(firsts, counts, 1));
  CHECK(!calls.refuse_indirect_draw());
  calls.finish_client_draw();
  CHECK_EQ(calls.texture_handle(1u, 0u, false), 0u);
  calls.make_handle_resident(1u, false, true, 0u);
  CHECK(!calls.handle_resident(1u, false));
  calls.delete_textures(1, &name);
  calls.program_replaced(1u);
  CHECK_EQ(rig.kmt().commands(), 0u); }

TEST(manual_calls, a_lost_context_sends_nothing_but_still_answers_what_it_kept)
{ Current current;
  current.rig().kmt().withhold_answer_at(1u);
  GLint value = 0;
  gen::Wrap_glGetIntegerv(0x0BA2u, &value);
  const std::uint32_t sent = current.sent();
  gen::Wrap_glDrawArrays(gl_triangles, 0, 3);
  gen::Wrap_glBindBuffer(array_buffer, 3u);
  CHECK_EQ(current.context().arrays().bound_buffer(array_buffer), 0u);
  gen::Wrap_glDebugMessageCallback(reinterpret_cast<GLDEBUGPROC>(0x4000u), nullptr);
  void *answer = nullptr;
  gen::Wrap_glGetPointerv(0x8244u, &answer);
  CHECK(answer == reinterpret_cast<void *>(0x4000u));
  CHECK(std::strcmp(reinterpret_cast<const char *>(gen::Wrap_glGetString(0x1F01u)), "host gpu") == 0);
  CHECK_EQ(current.sent(), sent); }

TEST(gl_error_query, asks_the_host_and_answers_no_error_when_the_call_fails)
{ Current current;
  av::ClientTransport &wire = *current.context().wire();
  current.rig().host().gl_varint(0x0505u);
  CHECK_EQ(av::glicd::GlErrorQuery(wire).ask(), 0x0505u);
  const std::uint8_t nothing[1] = {0};
  current.rig().kmt().queue_answer(nothing, 0u);
  CHECK_EQ(av::glicd::GlErrorQuery(wire).ask(), 0u);
  current.rig().kmt().withhold_answer_at(1u);
  CHECK_EQ(av::glicd::GlErrorQuery(wire).ask(), 0u);
  CHECK_EQ(av::glicd::GlErrorQuery(wire).ask(), 0u); }

TEST(manual_calls, the_extension_count_is_answered_without_the_host)
{ Current current;
  GLint count = 9;
  av::glicd::entry::get_integerv(0x821Du , &count);
  CHECK_EQ(count, 0);
  av::glicd::entry::get_integerv(0x821Du, nullptr);
  CHECK_EQ(current.sent(), 0u); }

TEST(manual_calls, the_extensions_answered_are_the_context_s_list)
{ static constexpr av::glicd::GlExtensionPolicy::Row rows[] = {
      {"GL_ARB_debug_output", 1u, "manual_calls.the_extensions_answered_are_the_context_s_list"}};
  const av::glicd::GlExtensionPolicy policy(rows, 1u, nullptr, 0u);
  Bare bare(policy);
  av::GlContextRig &rig = bare.rig;
  av::glicd::CurrentContexts &currents = bare.currents;
  ManualCalls &calls = bare.calls;
  av::glicd::GuestGlContext context(rig.connection(), rig.platform(), rig.send_lock(), rig.groups(), rig.lines(),
                                    policy, rig.handles(), 1, av::GlContextOptions());
  CHECK(calls.string_i(0x1F03u, 0u) == nullptr);
  rig.host().gl_make("host gpu", "4.6");
  rig.host().gl_integer(2);
  rig.host().gl_string("GL_EXT_host_only");
  rig.host().gl_string("GL_ARB_debug_output");
  rig.host().gl_slices();
  CHECK_STATUS(context.make(), av::Status::ok);
  CHECK(currents.make_current(context));
  const std::uint32_t commands = rig.kmt().commands();
  GLint count = 0;
  calls.integers(0x821Du, &count);
  CHECK_EQ(count, 1);
  CHECK(std::strcmp(reinterpret_cast<const char *>(calls.string(0x1F03u)), "GL_ARB_debug_output") == 0);
  CHECK(std::strcmp(reinterpret_cast<const char *>(calls.string_i(0x1F03u, 0u)), "GL_ARB_debug_output") == 0);
  CHECK_EQ(context.take_error(), 0u);
  CHECK_EQ(rig.kmt().commands(), commands);
  CHECK(calls.string_i(0x1F03u, 1u) == nullptr);
  CHECK_EQ(context.take_error(), gl_invalid_value);
  CHECK(calls.string_i(0x1F00u, 0u) == nullptr);
  CHECK_EQ(context.take_error(), gl_invalid_enum);
  currents.release(); }

TEST(manual_calls, the_window_is_translated_on_the_way_to_the_host_and_back)
{ Current current;
  constexpr GLenum gl_framebuffer = 0x8D40u, gl_draw_framebuffer = 0x8CA9u, gl_back = 0x0405u;
  constexpr GLenum gl_color_attachment0 = 0x8CE0u, gl_draw_framebuffer_binding = 0x8CA6u, gl_draw_buffer = 0x0C01u;
  gen::Wrap_glBindFramebuffer(gl_framebuffer, 0u);
  gen::Wrap_glDrawBuffer(gl_back);
  gen::Wrap_glReadBuffer(gl_back);
  gen::Wrap_glBindFramebuffer(gl_draw_framebuffer, 7u);
  gen::Wrap_glDrawBuffer(gl_back);
  gen::Wrap_glReadBuffer(gl_back);
  CHECK_EQ(current.sent(), 6u);
  CHECK_EQ(current.sent_since(0u), ids::kCmd_glBindFramebuffer);
  CHECK_EQ(current.argument_since(0u, 1u), 100u);
  CHECK_EQ(current.sent_since(1u), ids::kCmd_glDrawBuffer);
  CHECK_EQ(current.argument_since(1u, 0u), gl_color_attachment0);
  CHECK_EQ(current.sent_since(2u), ids::kCmd_glReadBuffer);
  CHECK_EQ(current.argument_since(2u, 0u), gl_color_attachment0);
  CHECK_EQ(current.argument_since(3u, 1u), 7u);
  CHECK_EQ(current.argument_since(4u, 0u), gl_back);
  CHECK_EQ(current.argument_since(5u, 0u), gl_color_attachment0);
  current.rig().host().gl_integer(7);
  GLint answer = -1;
  av::glicd::entry::get_integerv(gl_draw_framebuffer_binding, &answer);
  CHECK_EQ(answer, 7);
  gen::Wrap_glBindFramebuffer(gl_framebuffer, 0u);
  const std::uint32_t bound = current.sent();
  av::glicd::entry::get_integerv(gl_draw_framebuffer_binding, &answer);
  CHECK_EQ(answer, 0);
  CHECK_EQ(current.sent(), bound);
  current.rig().host().gl_integer(static_cast<std::int32_t>(gl_color_attachment0));
  av::glicd::entry::get_integerv(gl_draw_buffer, &answer);
  CHECK_EQ(answer, static_cast<GLint>(gl_back));
  current.rig().host().gl_integer(0);
  av::glicd::entry::get_integerv(gl_draw_buffer, nullptr);
  CHECK_EQ(current.rig().kmt().queued_answers(), 0u);
  current.rig().host().gl_varint(0u);
  CHECK_EQ(current.error(), 0u); }

TEST(manual_calls, window_calls_with_nothing_current_send_nothing)
{ GlIcdRig rig;
  rig.load_with_format();
  gen::Wrap_glBindFramebuffer(0x8D40u, 0u);
  gen::Wrap_glDrawBuffer(0x0405u);
  gen::Wrap_glReadBuffer(0x0405u);
  CHECK_EQ(rig.kmt().commands(), 0u); }

TEST(manual_calls, a_level_download_is_sized_by_the_hosts_level)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  host.gl_integer(3);
  host.gl_integer(2);
  const std::uint32_t before = current.sent();
  std::uint8_t pixels[24] = {};
  host.gl_bytes(nullptr, 0u);
  gen::Wrap_glGetTexImage(0x0DE1u, 1, 0x1908u , 0x1401u, pixels);
  CHECK_EQ(current.sent() - before, 3u);
  CHECK_EQ(current.sent_since(before), ids::kCmd_glGetTexLevelParameteriv);
  CHECK_EQ(current.argument_since(before, 1u), 1u);
  CHECK_EQ(current.argument_since(before, 2u), 0x1000u);
  CHECK_EQ(current.argument_since(before + 1u, 2u), 0x1001u);
  CHECK_EQ(current.sent_since(before + 2u), ids::kCmd_glGetTexImage);
  CHECK_EQ(current.context().arrays().pixel_bytes(0x1908u, 0x1401u, 3, 2, 1, true), 24u);
  host.gl_integer(4);
  host.gl_integer(-1);
  CHECK_EQ(current.rig().root().manual().level_bytes(0x0DE1u, 0, 0x1908u, 0x1401u), 0u);
  host.gl_integer(77);
  CHECK_EQ(current.rig().root().manual().compressed_level_bytes(0x0DE1u, 2), 77u);
  host.gl_integer(-5);
  CHECK_EQ(current.rig().root().manual().compressed_level_bytes(0x0DE1u, 2), 0u);
  host.gl_integer(16);
  host.gl_bytes(nullptr, 0u);
  gen::Wrap_glGetCompressedTexImage(0x0DE1u, 0, pixels);
  CHECK_EQ(current.sent_since(current.sent() - 1u), ids::kCmd_glGetCompressedTexImage);
  CHECK_EQ(current.error(), 0u); }

TEST(manual_calls, a_level_is_asked_only_for_the_sizes_its_target_can_have)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  std::uint32_t sent = current.sent();
  host.gl_integer(5);
  CHECK_EQ(current.rig().root().manual().level_bytes(0x0DE0u, 0, 0x1908u, 0x1401u), 20u);
  CHECK_EQ(current.sent(), sent + 1u);
  const std::uint32_t faces[] = {0x84F5u, 0x8C18u, 0x8515u, 0x851Au};
  for (const std::uint32_t target : faces) {
      sent = current.sent();
      host.gl_integer(2);
      host.gl_integer(3);
      CHECK_EQ(current.rig().root().manual().level_bytes(target, 0, 0x1908u, 0x1401u), 24u);
      CHECK_EQ(current.sent(), sent + 2u);
  }
  const std::uint32_t volumes[] = {0x806Fu, 0x8C1Au, 0x9009u, 0x8513u};
  for (const std::uint32_t target : volumes) {
      sent = current.sent();
      host.gl_integer(2);
      host.gl_integer(2);
      host.gl_integer(3);
      CHECK_EQ(current.rig().root().manual().level_bytes(target, 0, 0x1908u, 0x1401u), 48u);
      CHECK_EQ(current.sent(), sent + 3u);
      CHECK_EQ(current.argument_since(sent + 2u, 2u), 0x8071u);
  }
  sent = current.sent();
  host.gl_integer(0);
  CHECK_EQ(current.rig().root().manual().level_bytes(0x0DE0u, 9, 0x1908u, 0x1401u), 0u);
  CHECK_EQ(current.sent(), sent + 1u); }

TEST(manual_calls, a_pixel_store_value_the_context_set_is_answered_without_the_host)
{ Current current;
  gen::Wrap_glPixelStorei(0x0CF5u, 2);
  gen::Wrap_glPixelStorei(0x0CF5u, 3);
  gen::Wrap_glPixelStorei(0x0D02u, 64);
  const std::uint32_t sent = current.sent();
  GLint value = 0;
  av::glicd::entry::get_integerv(0x0CF5u, &value);
  CHECK_EQ(value, 2);
  av::glicd::entry::get_integerv(0x0D02u, &value);
  CHECK_EQ(value, 64);
  av::glicd::entry::get_integerv(0x0D05u, &value);
  CHECK_EQ(value, 4);
  av::glicd::entry::get_integerv(0x0CF2u, &value);
  CHECK_EQ(value, 0);
  CHECK_EQ(current.sent(), sent);
  gen::Wrap_glPixelStoref(0x0D05u, 8.0f);
  av::glicd::entry::get_integerv(0x0D05u, &value);
  CHECK_EQ(value, 8);
  CHECK_EQ(current.sent(), sent + 1u); }

TEST(manual_calls, a_pixel_store_set_from_a_fraction_is_asked_of_the_host_from_then_on)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  gen::Wrap_glPixelStoref(0x0CF5u, 2.5f);
  const std::uint32_t sent = current.sent();
  GLint value = 0;
  host.gl_integer(2);
  av::glicd::entry::get_integerv(0x0CF5u, &value);
  CHECK_EQ(value, 2);
  host.gl_integer(0);
  av::glicd::entry::get_integerv(0x0D02u, &value);
  CHECK_EQ(value, 0);
  CHECK_EQ(current.sent(), sent + 2u);
  CHECK_EQ(current.sent_since(sent), ids::kCmd_glGetIntegerv); }

TEST(manual_calls, the_window_framebuffer_binding_is_answered_without_the_host_while_the_window_is_bound)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  std::uint32_t sent = current.sent();
  GLint value = -1;
  av::glicd::entry::get_integerv(0x8CA6u, &value);
  CHECK_EQ(value, 0);
  value = -1;
  av::glicd::entry::get_integerv(0x8CAAu, &value);
  CHECK_EQ(value, 0);
  CHECK_EQ(current.sent(), sent);
  gen::Wrap_glBindFramebuffer(0x8CA9u, 7u);
  sent = current.sent();
  host.gl_integer(7);
  av::glicd::entry::get_integerv(0x8CA6u, &value);
  CHECK_EQ(value, 7);
  value = -1;
  av::glicd::entry::get_integerv(0x8CAAu, &value);
  CHECK_EQ(value, 0);
  CHECK_EQ(current.sent(), sent + 1u); }

TEST(manual_calls, a_level_download_with_nothing_current_is_sized_nothing)
{ GlIcdRig rig;
  rig.load_with_format();
  CHECK_EQ(rig.root().manual().level_bytes(0x0DE1u, 0, 0x1908u, 0x1401u), 0u);
  CHECK_EQ(rig.root().manual().compressed_level_bytes(0x0DE1u, 0), 0u);
  CHECK_EQ(rig.kmt().commands(), 0u); }

TEST(manual_calls, every_map_access_enum_and_refusal_reaches_the_mapping)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  gen::Wrap_glBindBuffer(array_buffer, 7u);
  answer_size(host, 4);
  host.gl_bytes(nullptr, 0u);
  known_storage(current, 7u, gl_read_write);
  known_storage(current, 8u, gl_read_write);
  CHECK(gen::Wrap_glMapBuffer(array_buffer, 0x88B8u) != nullptr);
  CHECK_EQ(current.context().mappings().held(), 1u);
  answer_size(host, 4);
  host.gl_bytes(nullptr, 0u);
  CHECK(gen::Wrap_glMapNamedBuffer(8u, 0x88B9u) != nullptr);
  CHECK_EQ(current.sent(), 5u);
  CHECK_EQ(current.sent_since(3u), ids::kCmd_glGetNamedBufferParameteri64v);
  CHECK_EQ(current.sent_since(4u), ids::kCmd_glGetNamedBufferSubData);
  host.gl_integer(0);
  CHECK(gen::Wrap_glMapBufferRange(0x1234u, 0, 4, 1u) == nullptr);
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK_EQ(current.sent_since(5u), ids::kCmd_glGetBufferParameteriv);
  CHECK(gen::Wrap_glMapNamedBufferRange(9u, 0, 4, 0u) == nullptr);
  CHECK_EQ(current.error(), gl_invalid_operation);
  gen::Wrap_glBindBuffer(array_buffer, 10u);
  CHECK(!gen::Wrap_glUnmapBuffer(array_buffer));
  CHECK_EQ(current.error(), gl_invalid_operation);
  CHECK_EQ(current.sent(), 7u);
  CHECK_EQ(current.context().mappings().held(), 2u); }

TEST(manual_calls, the_generated_entries_hooks_follow_the_current_context)
{ { GlIcdRig rig;
    rig.load_with_format();
    CHECK_EQ(gen::Wrap_glCheckNamedFramebufferStatus(0u, 0x8D40u), 0u);
    const GLenum buffers[] = {0x8CE0u};
    gen::Wrap_glDrawBuffers(1, buffers);
    CHECK_EQ(rig.kmt().commands(), 0u); }
  Current current;
  av::ScriptedHost &host = current.rig().host();
  host.gl_varint(0x8CD5u);
  CHECK_EQ(gen::Wrap_glCheckNamedFramebufferStatus(0u, 0x8D40u), 0x8CD5u);
  CHECK_EQ(current.sent_since(0u), ids::kCmd_glCheckNamedFramebufferStatus);
  CHECK_EQ(current.argument_since(0u, 0u), 100u);
  answer_size(host, 4);
  host.gl_bytes(nullptr, 0u);
  known_storage(current, 3u, 0x0002u | 0x0040u);
  auto *const mapped = static_cast<std::uint8_t *>(gen::Wrap_glMapNamedBufferRange(3u, 0, 4, 0x0002u | 0x0040u));
  CHECK(mapped != nullptr);
  mapped[0] = 1u;
  gen::Wrap_glMemoryBarrier(0x00004000u);
  CHECK_EQ(current.sent(), 5u);
  CHECK_EQ(current.sent_since(3u), ids::kCmd_glNamedBufferSubData);
  CHECK_EQ(current.sent_since(4u), ids::kCmd_glMemoryBarrier);
  current.rig().kmt().withhold_answer_at(1u);
  GLint value = 0;
  gen::Wrap_glGetIntegerv(0x0BA2u, &value);
  const std::uint32_t lost = current.sent();
  gen::Wrap_glMemoryBarrier(0x00004000u);
  CHECK_EQ(current.sent(), lost); }

TEST(manual_calls, an_imported_objects_name_is_the_hosts_by_the_time_it_crosses)
{ const av::glicd::GlExtensionPolicy policy(nullptr, 0u, nullptr, 0u);
  Bare bare(policy);
  av::GlContextRig &rig = bare.rig;
  av::glicd::CurrentContexts &currents = bare.currents;
  ManualCalls &calls = bare.calls;
  av::glicd::GuestGlContext context(rig.connection(), rig.platform(), rig.send_lock(), rig.groups(), rig.lines(),
                                    policy, rig.handles(), 1, av::GlContextOptions());
  rig.host().gl_made("host gpu", "4.6");
  CHECK_STATUS(context.make(), av::Status::ok);
  CHECK(currents.make_current(context));

  const std::uint32_t quiet = rig.kmt().commands();
  GLuint              memory = 0u;
  calls.create_memory_objects(1, &memory);
  CHECK(memory != 0u);
  CHECK_EQ(rig.kmt().commands(), quiet);
  CHECK_EQ(context.take_error(), 0u);

  calls.buffer_storage_mem(0x8892u, 4096, memory, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  calls.buffer_storage_mem(0x8892u, 4096, 0u, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_value});
  calls.texture_storage_mem_2d(1u, 1, 0x8058u, 4, 4, 0u, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_value});
  calls.named_buffer_storage_mem(1u, 4096, memory + 0x1000u, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  CHECK_EQ(rig.kmt().commands(), quiet);

  calls.import_memory_win32(memory, 4096u, 0x9587u, reinterpret_cast<void *>(0xDEADu));
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  CHECK_EQ(rig.kmt().commands(), quiet);

  GLuint semaphore = 0u;
  calls.gen_semaphores(1, &semaphore);
  CHECK(semaphore != 0u);
  calls.wait_semaphore(semaphore, 0u, nullptr, 0u, nullptr, nullptr);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  calls.signal_semaphore(memory, 0u, nullptr, 0u, nullptr, nullptr);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_value});
  calls.wait_semaphore(0u, 0u, nullptr, 0u, nullptr, nullptr);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_value});
  CHECK_EQ(rig.kmt().commands(), quiet);

  calls.delete_memory_objects(1, &memory);
  calls.delete_semaphores(1, &semaphore);
  CHECK_EQ(rig.kmt().commands(), quiet);
  CHECK_EQ(context.take_error(), 0u); }

TEST(manual_calls, the_external_object_entries_do_nothing_with_no_context)
{ Bare bare;
  ManualCalls &calls = bare.calls;
  GLuint names[1] = {9u};
  calls.create_memory_objects(1, names);
  CHECK_EQ(names[0], 9u);
  calls.gen_semaphores(1, names);
  CHECK_EQ(names[0], 9u);
  calls.import_memory_win32(1u, 4096u, 0x9587u, nullptr);
  calls.import_semaphore_win32(1u, 0x9587u, nullptr);
  calls.delete_memory_objects(1, names);
  calls.delete_semaphores(1, names);
  calls.buffer_storage_mem(0x8892u, 4096, 1u, 0u);
  calls.texture_storage_mem_2d(1u, 1, 0x8058u, 4, 4, 1u, 0u);
  calls.signal_semaphore(1u, 0u, nullptr, 0u, nullptr, nullptr);
  calls.wait_semaphore(1u, 0u, nullptr, 0u, nullptr, nullptr);
  CHECK(!calls.is_memory_object(1u));
  CHECK(!calls.is_semaphore(1u));
  const GLint value = 1;
  const GLuint64 wide = 1u;
  GLint read = 7;
  GLuint64 got = 7u;
  calls.memory_object_parameter(1u, av::glicd::GlExternalObjects::dedicated, &value);
  calls.get_memory_object_parameter(1u, av::glicd::GlExternalObjects::dedicated, &read);
  CHECK_EQ(read, 7);
  calls.semaphore_parameter(1u, av::glicd::GlExternalObjects::d3d12_fence_value, &wide);
  calls.get_semaphore_parameter(1u, av::glicd::GlExternalObjects::d3d12_fence_value, &got);
  CHECK_EQ(got, 7u);
  calls.import_memory_win32_name(1u, 4096u, 0x9587u, "shared");
  calls.import_semaphore_win32_name(1u, 0x9587u, "shared");
  calls.named_buffer_storage_mem(1u, 4096, 1u, 0u);
  calls.tex_storage_mem_1d(0x0DE0u, 1, 0x8058u, 4, 1u, 0u);
  calls.tex_storage_mem_2d(0x0DE1u, 1, 0x8058u, 4, 4, 1u, 0u);
  calls.tex_storage_mem_2d_multisample(0x9100u, 4, 0x8058u, 4, 4, true, 1u, 0u);
  calls.tex_storage_mem_3d(0x806Fu, 1, 0x8058u, 4, 4, 2, 1u, 0u);
  calls.tex_storage_mem_3d_multisample(0x9102u, 4, 0x8058u, 4, 4, 2, true, 1u, 0u);
  calls.texture_storage_mem_1d(1u, 1, 0x8058u, 4, 1u, 0u);
  calls.texture_storage_mem_2d_multisample(1u, 4, 0x8058u, 4, 4, false, 1u, 0u);
  calls.texture_storage_mem_3d(1u, 1, 0x8058u, 4, 4, 2, 1u, 0u);
  calls.texture_storage_mem_3d_multisample(1u, 4, 0x8058u, 4, 4, 2, false, 1u, 0u); }

TEST(manual_calls, an_import_puts_the_hosts_name_on_the_wire_and_a_delete_releases_the_object)
{ const av::glicd::GlExtensionPolicy policy(nullptr, 0u, nullptr, 0u);
  Bare bare(policy);
  av::GlContextRig &rig = bare.rig;
  av::glicd::CurrentContexts &currents = bare.currents;
  ManualCalls &calls = bare.calls;
  av::glicd::GuestGlContext context(rig.connection(), rig.platform(), rig.send_lock(), rig.groups(), rig.lines(),
                                    policy, rig.handles(), 1, av::GlContextOptions());
  rig.host().gl_made("host gpu", "4.6");
  CHECK_STATUS(context.make(), av::Status::ok);
  CHECK(currents.make_current(context));

  std::uint32_t adapter = 0u;
  std::uint32_t found = 0u;
  CHECK_STATUS(rig.kmt().enumerate_adapters(&adapter, 1u, found), av::Status::ok);
  std::uint32_t elsewhere = 0u;
  CHECK_STATUS(rig.kmt().create_device(adapter, elsewhere), av::Status::ok);
  const av::AllocationDescriptor carrier(av::AllocationKind::client, true, av::SurfaceLayout(), 4096u,
                                         av::ScanoutTarget());
  std::uint8_t bytes[av::AllocationDescriptor::encoded_size + av::SharedObjectRecord::encoded_size] = {};
  CHECK_STATUS(carrier.encode(bytes, av::AllocationDescriptor::encoded_size), av::Status::ok);
  const av::SharedObjectRecord asking(0u, av::SharedObjectKind(av::SharedObjectKind::memory), 0u, 4096u);
  CHECK_STATUS(asking.encode(bytes + av::AllocationDescriptor::encoded_size,
                             av::SharedObjectRecord::encoded_size),
               av::Status::ok);
  std::uint32_t allocation = 0u;
  CHECK_STATUS(rig.kmt().create_shared_allocation(elsewhere, bytes, sizeof bytes, allocation), av::Status::ok);
  std::uint64_t sent = 0u;
  CHECK_STATUS(rig.kmt().share_object(elsewhere, allocation, sent), av::Status::ok);

  GLuint memory = 0u;
  calls.create_memory_objects(1, &memory);
  constexpr std::uint32_t host_name = 0x77u;
  rig.host().shared_object(0u, host_name);
  calls.import_memory_win32(memory, 4096u, 0x9587u, reinterpret_cast<void *>(static_cast<std::uintptr_t>(sent)));
  CHECK_EQ(context.take_error(), 0u);
  CHECK_EQ(rig.kmt().command_id(rig.kmt().commands() - 1u), av::CommandHeader::open_shared_object_id);

  constexpr std::uint32_t read_write = 0x0001u | 0x0002u;
  calls.bind_buffer(0x8892u, 3u);
  context.mappings().keep_mutable(3u);
  context.mappings().keep_mutable(5u);
  answer_size(rig.host(), 16);
  rig.host().gl_bytes(nullptr, 0u);
  CHECK(calls.map_named_buffer_range(3u, 0, 16, read_write) != nullptr);
  answer_size(rig.host(), 16);
  rig.host().gl_bytes(nullptr, 0u);
  CHECK(calls.map_named_buffer_range(5u, 0, 16, read_write) != nullptr);
  CHECK_EQ(context.mappings().held(), 2u);
  context.flush();
  std::uint32_t before = rig.kmt().commands();
  calls.buffer_storage_mem(0x8892u, 0, memory, 0u);
  calls.named_buffer_storage_mem(5u, -4096, memory, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_value});
  context.flush();
  CHECK_EQ(rig.kmt().commands(), before);
  rig.host().gl_errors_since_mark(ManualCalls::gl_invalid_value);
  calls.buffer_storage_mem(0x8892u, 8192, memory, 0u);
  rig.host().gl_errors_since_mark(ManualCalls::gl_invalid_operation);
  calls.named_buffer_storage_mem(5u, 4096, memory, 0u);
  CHECK_EQ(context.take_error(), 0u);
  CHECK_EQ(context.mappings().held(), 2u);
  context.flush();
  CHECK_EQ(rig.kmt().commands() - before, 6u);
  rig.host().gl_errors_since_mark(0u);
  calls.buffer_storage_mem(0x8892u, 4096, memory, 0u);
  CHECK_EQ(context.take_error(), 0u);
  CHECK_EQ(context.mappings().held(), 1u);
  context.flush();
  CHECK_EQ(rig.kmt().command_id(rig.kmt().commands() - 1u), static_cast<std::uint32_t>(glmem::kCmd_ErrorsSinceMark));
  CHECK_EQ(rig.kmt().command_id(rig.kmt().commands() - 2u),
           static_cast<std::uint32_t>(ids::kCmd_glBufferStorageMemEXT));
  { av::WireReader body(rig.kmt().command_bytes(rig.kmt().commands() - 2u) + av::CommandHeader::encoded_size,
                        av::MockKmt::journal_bytes - av::CommandHeader::encoded_size);
    std::uint64_t target = 0u;
    std::uint64_t size = 0u;
    std::uint64_t named = 0u;
    CHECK(body.read_varint(target));
    CHECK(body.read_varint(size));
    CHECK(body.read_varint(named));
    CHECK_EQ(named, host_name);
    CHECK(named != memory); }
  rig.host().gl_errors_since_mark(0u);
  calls.named_buffer_storage_mem(5u, 4096, memory, 0u);
  CHECK_EQ(context.take_error(), 0u);
  CHECK_EQ(context.mappings().held(), 0u);
  CHECK(!calls.unmap_named_buffer(5u));
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});

  rig.host().shared_object(0u, 0u);
  calls.delete_memory_objects(1, &memory);
  CHECK_EQ(rig.kmt().command_id(rig.kmt().commands() - 1u), av::CommandHeader::release_shared_object_id);
  calls.buffer_storage_mem(0x8892u, 4096, memory, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation}); }

namespace {
void *openable_handle(av::GlContextRig &rig)
{
    std::uint32_t adapter = 0u;
    std::uint32_t found = 0u;
    CHECK_STATUS(rig.kmt().enumerate_adapters(&adapter, 1u, found), av::Status::ok);
    std::uint32_t device = 0u;
    CHECK_STATUS(rig.kmt().create_device(adapter, device), av::Status::ok);
    const av::AllocationDescriptor descriptor(av::AllocationKind::client, true, av::SurfaceLayout(),
                                              av::SharedObjectRecord::page_size, av::ScanoutTarget());
    std::uint8_t bytes[av::AllocationDescriptor::encoded_size + av::SharedObjectRecord::encoded_size] = {};
    CHECK_STATUS(descriptor.encode(bytes, av::AllocationDescriptor::encoded_size), av::Status::ok);
    const av::SharedObjectRecord asking(0u, av::SharedObjectKind(av::SharedObjectKind::memory), 0u, 4096u);
    CHECK_STATUS(asking.encode(bytes + av::AllocationDescriptor::encoded_size,
                               av::SharedObjectRecord::encoded_size),
                 av::Status::ok);
    std::uint32_t allocation = 0u;
    CHECK_STATUS(rig.kmt().create_shared_allocation(device, bytes, sizeof bytes, allocation), av::Status::ok);
    std::uint64_t named = 0u;
    CHECK_STATUS(rig.kmt().share_object(device, allocation, named), av::Status::ok);
    return reinterpret_cast<void *>(static_cast<std::uintptr_t>(named));
}

}

TEST(manual_calls, an_imported_name_crosses_as_the_hosts_own_on_every_command_that_takes_one)
{ const av::glicd::GlExtensionPolicy policy(nullptr, 0u, nullptr, 0u);
  Bare bare(policy);
  av::GlContextRig &rig = bare.rig;
  av::glicd::CurrentContexts &currents = bare.currents;
  ManualCalls &calls = bare.calls;
  av::glicd::GuestGlContext context(rig.connection(), rig.platform(), rig.send_lock(), rig.groups(), rig.lines(),
                                    policy, rig.handles(), 1, av::GlContextOptions());
  rig.host().gl_made("host gpu", "4.6");
  CHECK_STATUS(context.make(), av::Status::ok);
  CHECK(currents.make_current(context));

  constexpr std::uint32_t host_memory = 0x4200u;
  constexpr std::uint32_t host_semaphore = 0x4300u;
  constexpr std::uint32_t opaque_win32 = av::glicd::GlExternalObjects::opaque_win32;

  GLuint memory = 0u;
  calls.create_memory_objects(1, &memory);
  CHECK(memory != 0u);
  rig.host().shared_object(0u, host_memory);
  calls.import_memory_win32(memory, 4096u, opaque_win32, openable_handle(rig));
  CHECK_EQ(context.take_error(), 0u);

  GLuint semaphore = 0u;
  calls.gen_semaphores(1, &semaphore);
  CHECK(semaphore != 0u);
  rig.host().shared_object(0u, host_semaphore);
  calls.import_semaphore_win32(semaphore, opaque_win32, openable_handle(rig));
  CHECK_EQ(context.take_error(), 0u);

  context.flush();
  std::uint32_t before = rig.kmt().commands();
  CHECK(context.shadows().trusted());
  calls.buffer_storage_mem(array_buffer, 4096, memory, 0u);
  CHECK_EQ(context.take_error(), 0u);
  CHECK(!context.shadows().trusted());
  context.flush();
  CHECK(rig.kmt().commands() > before);

  context.flush();
  before = rig.kmt().commands();
  calls.texture_storage_mem_2d(1u, 1, 0x8058u, 16, 16, memory, 0u);
  CHECK_EQ(context.take_error(), 0u);
  context.flush();
  CHECK(rig.kmt().commands() > before);

  context.flush();
  before = rig.kmt().commands();
  calls.wait_semaphore(semaphore, 0u, nullptr, 0u, nullptr, nullptr);
  CHECK_EQ(context.take_error(), 0u);
  context.flush();
  CHECK(rig.kmt().commands() > before);

  context.flush();
  before = rig.kmt().commands();
  calls.signal_semaphore(semaphore, 0u, nullptr, 0u, nullptr, nullptr);
  CHECK_EQ(context.take_error(), 0u);
  context.flush();
  CHECK(rig.kmt().commands() > before); }

TEST(manual_calls, every_storage_command_names_the_hosts_memory_object)
{ const av::glicd::GlExtensionPolicy policy(nullptr, 0u, nullptr, 0u);
  Bare bare(policy);
  av::GlContextRig &rig = bare.rig;
  av::glicd::CurrentContexts &currents = bare.currents;
  ManualCalls &calls = bare.calls;
  av::glicd::GuestGlContext context(rig.connection(), rig.platform(), rig.send_lock(), rig.groups(), rig.lines(),
                                    policy, rig.handles(), 1, av::GlContextOptions());
  rig.host().gl_made("host gpu", "4.6");
  CHECK_STATUS(context.make(), av::Status::ok);
  CHECK(currents.make_current(context));
  const auto sent_id = [&](std::uint32_t at) {
      context.flush();
      return rig.kmt().command_id(at);
  };

  constexpr std::uint32_t host_memory = 0x4200u;
  GLuint memory = 0u;
  calls.create_memory_objects(1, &memory);
  rig.host().shared_object(0u, host_memory);
  calls.import_memory_win32(memory, 4096u, av::glicd::GlExternalObjects::opaque_win32,
                            openable_handle(rig));
  CHECK_EQ(context.take_error(), 0u);
  const GLuint stranger = memory + 0x1000u;

  struct Sent {
    const char *what;
    std::uint32_t id;
  };
  std::uint32_t before = 0u;
  const std::uint32_t named_at = rig.kmt().commands();
  CHECK(context.shadows().trusted());
  calls.named_buffer_storage_mem(1u, 4096, memory, 0u);
  CHECK_EQ(context.take_error(), 0u);
  CHECK(!context.shadows().trusted());
  CHECK_EQ(sent_id(named_at), static_cast<std::uint32_t>(ids::kCmd_glNamedBufferStorageMemEXT));

  before = rig.kmt().commands();
  calls.tex_storage_mem_1d(0x0DE0u, 1, 0x8058u, 16, memory, 0u);
  CHECK_EQ(sent_id(before), static_cast<std::uint32_t>(ids::kCmd_glTexStorageMem1DEXT));
  before = rig.kmt().commands();
  calls.tex_storage_mem_2d(0x0DE1u, 1, 0x8058u, 16, 16, memory, 0u);
  CHECK_EQ(sent_id(before), static_cast<std::uint32_t>(ids::kCmd_glTexStorageMem2DEXT));
  before = rig.kmt().commands();
  calls.tex_storage_mem_2d_multisample(0x9100u, 4, 0x8058u, 16, 16, true, memory, 0u);
  CHECK_EQ(sent_id(before),
           static_cast<std::uint32_t>(ids::kCmd_glTexStorageMem2DMultisampleEXT));
  before = rig.kmt().commands();
  calls.tex_storage_mem_3d(0x806Fu, 1, 0x8058u, 16, 16, 4, memory, 0u);
  CHECK_EQ(sent_id(before), static_cast<std::uint32_t>(ids::kCmd_glTexStorageMem3DEXT));
  before = rig.kmt().commands();
  calls.tex_storage_mem_3d_multisample(0x9102u, 4, 0x8058u, 16, 16, 4, true, memory, 0u);
  CHECK_EQ(sent_id(before),
           static_cast<std::uint32_t>(ids::kCmd_glTexStorageMem3DMultisampleEXT));
  before = rig.kmt().commands();
  calls.texture_storage_mem_1d(2u, 1, 0x8058u, 16, memory, 0u);
  CHECK_EQ(sent_id(before), static_cast<std::uint32_t>(ids::kCmd_glTextureStorageMem1DEXT));
  before = rig.kmt().commands();
  calls.texture_storage_mem_2d_multisample(3u, 4, 0x8058u, 16, 16, false, memory, 0u);
  CHECK_EQ(sent_id(before),
           static_cast<std::uint32_t>(ids::kCmd_glTextureStorageMem2DMultisampleEXT));
  before = rig.kmt().commands();
  calls.texture_storage_mem_3d(4u, 1, 0x8058u, 16, 16, 4, memory, 0u);
  CHECK_EQ(sent_id(before), static_cast<std::uint32_t>(ids::kCmd_glTextureStorageMem3DEXT));
  before = rig.kmt().commands();
  calls.texture_storage_mem_3d_multisample(5u, 4, 0x8058u, 16, 16, 4, false, memory, 0u);
  CHECK_EQ(sent_id(before),
           static_cast<std::uint32_t>(ids::kCmd_glTextureStorageMem3DMultisampleEXT));
  CHECK_EQ(context.take_error(), 0u);

  context.flush();
  { av::WireReader body(rig.kmt().command_bytes(named_at) + av::CommandHeader::encoded_size,
                        av::MockKmt::journal_bytes - av::CommandHeader::encoded_size);
    std::uint64_t buffer = 0u;
    std::uint64_t size = 0u;
    std::uint64_t named = 0u;
    CHECK(body.read_varint(buffer));
    CHECK(body.read_varint(size));
    CHECK(body.read_varint(named));
    CHECK_EQ(named, static_cast<std::uint64_t>(host_memory));
    CHECK(named != memory); }

  const std::uint32_t quiet = rig.kmt().commands();
  calls.named_buffer_storage_mem(1u, 4096, stranger, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  calls.tex_storage_mem_1d(0x0DE0u, 1, 0x8058u, 16, stranger, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  calls.tex_storage_mem_2d(0x0DE1u, 1, 0x8058u, 16, 16, stranger, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  calls.tex_storage_mem_2d_multisample(0x9100u, 4, 0x8058u, 16, 16, true, stranger, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  calls.tex_storage_mem_3d(0x806Fu, 1, 0x8058u, 16, 16, 4, stranger, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  calls.tex_storage_mem_3d_multisample(0x9102u, 4, 0x8058u, 16, 16, 4, true, stranger, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  calls.texture_storage_mem_1d(2u, 1, 0x8058u, 16, stranger, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  calls.texture_storage_mem_2d_multisample(3u, 4, 0x8058u, 16, 16, false, stranger, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  calls.texture_storage_mem_3d(4u, 1, 0x8058u, 16, 16, 4, stranger, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  calls.texture_storage_mem_3d_multisample(5u, 4, 0x8058u, 16, 16, 4, false, stranger, 0u);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  CHECK_EQ(rig.kmt().commands(), quiet); }

TEST(manual_calls, the_queries_and_parameters_are_answered_without_the_host)
{ const av::glicd::GlExtensionPolicy policy(nullptr, 0u, nullptr, 0u);
  Bare bare(policy);
  av::GlContextRig &rig = bare.rig;
  av::glicd::CurrentContexts &currents = bare.currents;
  ManualCalls &calls = bare.calls;
  av::glicd::GuestGlContext context(rig.connection(), rig.platform(), rig.send_lock(), rig.groups(), rig.lines(),
                                    policy, rig.handles(), 1, av::GlContextOptions());
  rig.host().gl_made("host gpu", "4.6");
  CHECK_STATUS(context.make(), av::Status::ok);
  CHECK(currents.make_current(context));

  GLuint memory = 0u;
  GLuint semaphore = 0u;
  calls.create_memory_objects(1, &memory);
  calls.gen_semaphores(1, &semaphore);
  const std::uint32_t quiet = rig.kmt().commands();

  CHECK(calls.is_memory_object(memory));
  CHECK(calls.is_semaphore(semaphore));
  CHECK(!calls.is_memory_object(semaphore));
  CHECK(!calls.is_semaphore(memory));
  CHECK(!calls.is_memory_object(memory + 0x1000u));

  const GLint dedicated = 1;
  calls.memory_object_parameter(memory, av::glicd::GlExternalObjects::dedicated, &dedicated);
  CHECK_EQ(context.take_error(), 0u);
  GLint read = 0;
  calls.get_memory_object_parameter(memory, av::glicd::GlExternalObjects::dedicated, &read);
  CHECK_EQ(context.take_error(), 0u);
  CHECK_EQ(read, 1);
  calls.memory_object_parameter(memory, av::glicd::GlExternalObjects::protected_memory, &dedicated);
  CHECK_EQ(context.take_error(), 0u);
  calls.import_memory_win32(memory, 4096u, av::glicd::GlExternalObjects::opaque_win32,
                            openable_handle(rig));
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});

  const GLuint64 value = 7u;
  calls.semaphore_parameter(semaphore, av::glicd::GlExternalObjects::d3d12_fence_value, &value);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_enum});
  GLuint64 got = 0u;
  calls.get_semaphore_parameter(semaphore, av::glicd::GlExternalObjects::d3d12_fence_value, &got);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_enum});
  calls.get_semaphore_parameter(semaphore, av::glicd::GlExternalObjects::d3d12_fence_value, nullptr);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_value});
  calls.memory_object_parameter(memory, 0x1234u, &dedicated);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_enum});
  calls.get_memory_object_parameter(memory, av::glicd::GlExternalObjects::dedicated, nullptr);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_value});
  calls.memory_object_parameter(memory, av::glicd::GlExternalObjects::dedicated, nullptr);
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_value});

  calls.import_memory_win32_name(memory, 4096u, av::glicd::GlExternalObjects::opaque_win32, "shared");
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});
  calls.import_semaphore_win32_name(semaphore, av::glicd::GlExternalObjects::opaque_win32, "shared");
  CHECK_EQ(context.take_error(), std::uint32_t{ManualCalls::gl_invalid_operation});

  CHECK_EQ(rig.kmt().commands(), quiet); }

TEST(manual_calls, a_count_no_call_can_have_is_kept_as_an_error_on_each_entry)
{ const av::glicd::GlExtensionPolicy policy(nullptr, 0u, nullptr, 0u);
  Bare bare(policy);
  av::GlContextRig &rig = bare.rig;
  av::glicd::CurrentContexts &currents = bare.currents;
  ManualCalls &calls = bare.calls;
  av::glicd::GuestGlContext context(rig.connection(), rig.platform(), rig.send_lock(), rig.groups(), rig.lines(),
                                    policy, rig.handles(), 1, av::GlContextOptions());
  rig.host().gl_made("host gpu", "4.6");
  CHECK_STATUS(context.make(), av::Status::ok);
  CHECK(currents.make_current(context));

  const std::uint32_t quiet = rig.kmt().commands();
  GLuint              names[1] = {};
  calls.create_memory_objects(-1, names);
  CHECK_EQ(context.take_error(), std::uint32_t{gl_invalid_value});
  calls.gen_semaphores(-1, names);
  CHECK_EQ(context.take_error(), std::uint32_t{gl_invalid_value});
  calls.delete_memory_objects(-1, names);
  CHECK_EQ(context.take_error(), std::uint32_t{gl_invalid_value});
  calls.delete_semaphores(-1, names);
  CHECK_EQ(context.take_error(), std::uint32_t{gl_invalid_value});
  calls.import_semaphore_win32(1u, av::glicd::GlExternalObjects::opaque_win32,
                               reinterpret_cast<void *>(0xDEADu));
  CHECK_EQ(context.take_error(), std::uint32_t{gl_invalid_value});
  CHECK_EQ(rig.kmt().commands(), quiet); }

TEST(manual_calls, a_command_the_host_runs_forgets_the_copy_of_the_buffer_it_writes)
{ Current                   current;
  ManualCalls              &calls = current.rig().root().manual();
  av::glicd::BufferShadows &shadows = current.context().shadows();
  constexpr GLenum          copy_read = 0x8F36u, copy_write = 0x8F37u, uniform = 0x8A11u;
  constexpr GLenum          rgba8 = 0x8058u, rgba = 0x1908u, ubyte = 0x1401u;
  std::uint8_t              bytes[16] = {};
  for (std::uint32_t buffer = 1u; buffer <= 9u; buffer++) shadows.keep(buffer, 0u, sizeof bytes, bytes);
  const auto kept = [&](std::uint32_t buffer) { return shadows.covering(buffer, 0u, 1u) != nullptr; };
  calls.bind_buffer(copy_write, 2u);
  gen::Wrap_glCopyBufferSubData(copy_read, copy_write, 0, 0, 4);
  CHECK(!kept(2u));
  CHECK(kept(1u));
  gen::Wrap_glCopyNamedBufferSubData(1u, 3u, 0, 0, 4);
  CHECK(!kept(3u));
  CHECK(kept(1u));
  gen::Wrap_glClearNamedBufferData(4u, rgba8, rgba, ubyte, nullptr);
  CHECK(!kept(4u));
  gen::Wrap_glInvalidateBufferData(5u);
  CHECK(!kept(5u));
  gen::Wrap_glGetQueryBufferObjectiv(1u, 6u, 0x8866u , 0);
  CHECK(!kept(6u));
  calls.bind_buffer(pixel_pack_buffer, 7u);
  current.rig().host().gl_bytes(nullptr, 0u);
  calls.read_pixels(0, 0, 1, 1, rgba, ubyte, nullptr);
  CHECK(!kept(7u));
  shadows.keep(7u, 0u, sizeof bytes, bytes);
  current.rig().host().gl_bytes(nullptr, 0u);
  gen::Wrap_glGetCompressedTexImage(0x0DE1u, 0, nullptr);
  CHECK(!kept(7u));
  calls.bind_buffer(0x9192u , 9u);
  current.rig().host().gl_bytes(nullptr, 0u);
  gen::Wrap_glGetQueryObjectiv(1u, 0x8866u, nullptr);
  CHECK(!kept(9u));
  CHECK(kept(1u));
  CHECK(kept(8u));
  const GLuint several[] = {9u};
  calls.bind_buffer(uniform, 8u);
  gen::Wrap_glBindBuffersBase(uniform, 0u, 1, several);
  CHECK(shadows.trusted());
  gen::Wrap_glClearBufferData(uniform, rgba8, rgba, ubyte, nullptr);
  CHECK(!kept(8u));
  CHECK(kept(1u));
  CHECK(shadows.trusted()); }

TEST(manual_calls, buffer_sub_data_goes_into_the_copy_of_the_buffer_bound_or_named)
{ Current                   current;
  ManualCalls              &calls = current.rig().root().manual();
  av::glicd::BufferShadows &shadows = current.context().shadows();
  constexpr GLenum          uniform = 0x8A11u;
  std::uint8_t              zeros[16] = {};
  const std::uint8_t        data[4] = {1u, 2u, 3u, 4u};
  for (std::uint32_t buffer = 3u; buffer <= 5u; buffer++) shadows.keep(buffer, 0u, sizeof zeros, zeros);
  calls.bind_buffer(uniform, 3u);
  gen::Wrap_glBufferSubData(uniform, 4, sizeof data, data);
  CHECK(std::memcmp(shadows.covering(3u, 4u, 4u), data, sizeof data) == 0);
  gen::Wrap_glNamedBufferSubData(4u, 8, sizeof data, data);
  CHECK(std::memcmp(shadows.covering(4u, 8u, 4u), data, sizeof data) == 0);
  gen::Wrap_glBufferSubData(uniform, -1, sizeof data, data);
  gen::Wrap_glBufferSubData(uniform, 0, -1, data);
  gen::Wrap_glNamedBufferSubData(4u, -1, sizeof data, data);
  gen::Wrap_glNamedBufferSubData(4u, 0, -1, data);
  CHECK_EQ(shadows.covering(3u, 0u, 1u)[0], 0u);
  CHECK_EQ(shadows.covering(4u, 0u, 1u)[0], 0u);
  gen::Wrap_glBindBufferRange(uniform, 0u, 5u, 0, 16);
  CHECK_EQ(current.context().arrays().bound_buffer(uniform), 5u);
  gen::Wrap_glBufferSubData(uniform, 0, sizeof data, data);
  CHECK(std::memcmp(shadows.covering(5u, 0u, 4u), data, sizeof data) == 0);
  CHECK_EQ(shadows.covering(3u, 0u, 1u)[0], 0u);
  const GLuint     several[] = {3u};
  const GLintptr   offsets[] = {0};
  const GLsizeiptr sizes[] = {16};
  const std::uint8_t later[4] = {5u, 6u, 7u, 8u};
  gen::Wrap_glBindBuffersRange(uniform, 0u, 1, several, offsets, sizes);
  const std::uint32_t before = current.sent();
  gen::Wrap_glBufferSubData(uniform, 0, sizeof later, later);
  CHECK_EQ(current.sent(), before + 1u);
  CHECK_EQ(current.sent_since(before), ids::kCmd_glBufferSubData);
  CHECK(std::memcmp(shadows.covering(5u, 0u, 4u), later, sizeof later) == 0);
  CHECK_EQ(shadows.covering(3u, 0u, 1u)[0], 0u); }

TEST(manual_calls, a_binding_a_shader_writes_through_ends_the_copies)
{ constexpr GLenum storage = 0x90D2u, atomic = 0x92C0u, feedback = 0x8C8Eu, uniform = 0x8A11u;
  {
    Current      current;
    const GLuint none[] = {0u};
    gen::Wrap_glBindBufferBase(uniform, 0u, 5u);
    gen::Wrap_glBindBufferBase(storage, 0u, 0u);
    gen::Wrap_glBindBuffersBase(uniform, 0u, 1, none);
    CHECK(current.context().shadows().trusted());
    gen::Wrap_glBindBufferRange(atomic, 0u, 5u, 0, 4);
    CHECK(!current.context().shadows().trusted());
  }
  {
    Current      current;
    const GLuint some[] = {5u};
    gen::Wrap_glBindBuffersBase(feedback, 0u, 1, some);
    CHECK(!current.context().shadows().trusted());
  }
  {
    Current current;
    gen::Wrap_glBindImageTexture(0u, 1u, 0, 0u, 0, 0x88B9u , 0x8058u);
    CHECK(!current.context().shadows().trusted());
  }
  {
    Current current;
    gen::Wrap_glBeginTransformFeedback(0x0000u );
    CHECK(!current.context().shadows().trusted());
  }
  {
    Current current;
    gen::Wrap_glTransformFeedbackBufferBase(1u, 0u, 5u);
    CHECK(!current.context().shadows().trusted());
  } }

TEST(manual_calls, new_storage_is_fresh_and_a_deleted_buffer_has_no_copy)
{ Current                   current;
  ManualCalls              &calls = current.rig().root().manual();
  av::glicd::BufferShadows &shadows = current.context().shadows();
  constexpr GLenum          uniform = 0x8A11u, stream_draw = 0x88E0u;
  std::uint8_t              data[16] = {};
  calls.bind_buffer(array_buffer, 3u);
  shadows.keep(3u, 0u, sizeof data, data);
  calls.buffer_data(array_buffer, sizeof data, nullptr, stream_draw);
  CHECK(shadows.covering(3u, 0u, 1u) == nullptr);
  CHECK(shadows.fresh(3u));
  calls.buffer_data(array_buffer, sizeof data, data, stream_draw);
  CHECK(!shadows.fresh(3u));
  calls.buffer_storage(array_buffer, sizeof data, nullptr, 0u);
  CHECK(shadows.fresh(3u));
  calls.named_buffer_data(4u, sizeof data, nullptr, stream_draw);
  calls.named_buffer_storage(5u, sizeof data, nullptr, 0u);
  CHECK(shadows.fresh(4u));
  CHECK(shadows.fresh(5u));
  current.rig().host().gl_errors_since_mark(ManualCalls::gl_invalid_operation);
  calls.named_buffer_storage(5u, sizeof data, data, 0u);
  CHECK(shadows.fresh(5u));
  calls.named_buffer_data(9u, sizeof data, nullptr, stream_draw);
  CHECK(shadows.fresh(9u));
  calls.named_buffer_storage(9u, sizeof data, data, 0u);
  CHECK(!shadows.fresh(9u));
  const GLuint several[] = {6u};
  calls.bind_buffer(uniform, 4u);
  gen::Wrap_glBindBuffersBase(uniform, 0u, 1, several);
  calls.buffer_data(uniform, sizeof data, data, stream_draw);
  CHECK(!shadows.fresh(4u));
  CHECK(shadows.fresh(3u));
  CHECK(!shadows.fresh(6u));
  const GLuint deleted[] = {7u};
  shadows.keep(7u, 0u, sizeof data, data);
  calls.delete_buffers(1, deleted);
  CHECK(shadows.covering(7u, 0u, 1u) == nullptr);
  shadows.keep(8u, 0u, sizeof data, data);
  calls.client_attributes_popped();
  CHECK_EQ(shadows.held(), 0u);
  CHECK(shadows.trusted()); }

namespace {

using av::glicd::BufferPieces;

std::uint8_t bulk[std::size_t{1} << 20u];

bool sent_as(Current &current, std::uint32_t first, const std::uint32_t *expected, std::uint32_t count)
{
    if (current.sent() != first + count) return false;
    for (std::uint32_t index = 0u; index < count; index++)
        if (current.sent_since(first + index) != expected[index]) return false;
    return true;
}

}

TEST(manual_calls, without_an_arena_a_buffers_bytes_cross_in_pieces_each_way)
{ Current current(no_arena);
  CHECK(!current.context().wire()->blobs().ready());
  ManualCalls        &calls = current.rig().root().manual();
  const std::size_t   write_room = current.context().wire()->room().inline_write();
  const std::size_t   read_room = current.context().wire()->room().inline_read();
  const intptr_t      over = static_cast<intptr_t>(write_room) + 1;
  calls.buffer_sub_data(array_buffer, 0, over, bulk);
  calls.named_buffer_sub_data(4u, 0, over, bulk);
  calls.named_buffer_sub_data_ext(4u, 0, over, bulk);
  const std::uint32_t writes[] = {ids::kCmd_glBufferSubData,           ids::kCmd_glBufferSubData,
                                  ids::kCmd_glNamedBufferSubData,      ids::kCmd_glNamedBufferSubData,
                                  ids::kCmd_glNamedBufferSubDataEXT,   ids::kCmd_glNamedBufferSubDataEXT};
  CHECK(sent_as(current, 0u, writes, 6u));
  CHECK_EQ(current.argument_since(1u, 1u), write_room);
  CHECK_EQ(current.argument_since(1u, 2u), 1u);
  for (std::uint32_t verdict = 0u; verdict < 6u; verdict++) current.rig().host().gl_errors_since_mark(0u);
  calls.buffer_data(array_buffer, over, bulk, 0x88E4u);
  calls.buffer_storage(array_buffer, over, bulk, 0u);
  calls.named_buffer_data(4u, over, bulk, 0x88E4u);
  calls.named_buffer_storage(4u, over, bulk, 0u);
  calls.named_buffer_data_ext(4u, over, bulk, 0x88E4u);
  calls.named_buffer_storage_ext(4u, over, bulk, 0u);
  constexpr std::uint32_t mark = glmem::kCmd_MarkGlErrors, since = glmem::kCmd_ErrorsSinceMark;
  const std::uint32_t storage[] = {
      mark, ids::kCmd_glBufferData,            since, ids::kCmd_glBufferSubData,         ids::kCmd_glBufferSubData,
      mark, ids::kCmd_glBufferStorage,         since, ids::kCmd_glBufferSubData,         ids::kCmd_glBufferSubData,
      mark, ids::kCmd_glNamedBufferData,       since, ids::kCmd_glNamedBufferSubData,    ids::kCmd_glNamedBufferSubData,
      mark, ids::kCmd_glNamedBufferStorage,    since, ids::kCmd_glNamedBufferSubData,    ids::kCmd_glNamedBufferSubData,
      mark, ids::kCmd_glNamedBufferDataEXT,    since, ids::kCmd_glNamedBufferSubDataEXT, ids::kCmd_glNamedBufferSubDataEXT,
      mark, ids::kCmd_glNamedBufferStorageEXT, since, ids::kCmd_glNamedBufferSubDataEXT, ids::kCmd_glNamedBufferSubDataEXT};
  CHECK(sent_as(current, 6u, storage, 30u));
  const intptr_t read = 2 * static_cast<intptr_t>(read_room) + 1;
  for (std::uint32_t answer = 0u; answer < 9u; answer++) current.rig().host().gl_bytes(nullptr, 0u);
  calls.get_buffer_sub_data(array_buffer, 8, read, bulk);
  calls.get_named_buffer_sub_data(4u, 0, read, bulk);
  calls.get_named_buffer_sub_data_ext(4u, 0, read, bulk);
  CHECK_EQ(current.sent(), 45u);
  CHECK_EQ(current.sent_since(36u), ids::kCmd_glGetBufferSubData);
  CHECK_EQ(current.sent_since(38u), ids::kCmd_glGetBufferSubData);
  CHECK_EQ(current.argument_since(38u, 1u), 8u + 2u * read_room);
  CHECK_EQ(current.sent_since(39u), ids::kCmd_glGetNamedBufferSubData);
  CHECK_EQ(current.sent_since(44u), ids::kCmd_glGetNamedBufferSubDataEXT);
  current.rig().host().gl_bytes(nullptr, 0u);
  calls.get_buffer_sub_data(array_buffer, 0, static_cast<intptr_t>(read_room), bulk);
  calls.buffer_sub_data(array_buffer, 0, -1, bulk);
  CHECK_EQ(current.sent(), 46u); }

TEST(manual_calls, a_store_the_host_refuses_sends_none_of_the_pieces_its_data_was_cut_into)
{ Current       current(no_arena);
  ManualCalls  &calls = current.rig().root().manual();
  const intptr_t over = static_cast<intptr_t>(current.context().wire()->room().inline_write()) + 1;
  for (std::uint32_t verdict = 0u; verdict < 6u; verdict++)
    current.rig().host().gl_errors_since_mark(verdict % 2u == 0u ? gl_out_of_memory : gl_invalid_operation);
  const std::uint32_t start = current.sent();
  calls.buffer_data(array_buffer, over, bulk, static_draw);
  calls.buffer_storage(array_buffer, over, bulk, 0u);
  calls.named_buffer_data(4u, over, bulk, static_draw);
  calls.named_buffer_storage(4u, over, bulk, 0u);
  calls.named_buffer_data_ext(4u, over, bulk, static_draw);
  calls.named_buffer_storage_ext(4u, over, bulk, 0u);
  constexpr std::uint32_t mark = glmem::kCmd_MarkGlErrors, since = glmem::kCmd_ErrorsSinceMark;
  const std::uint32_t refused[] = {mark, ids::kCmd_glBufferData,            since,
                                   mark, ids::kCmd_glBufferStorage,         since,
                                   mark, ids::kCmd_glNamedBufferData,       since,
                                   mark, ids::kCmd_glNamedBufferStorage,    since,
                                   mark, ids::kCmd_glNamedBufferDataEXT,    since,
                                   mark, ids::kCmd_glNamedBufferStorageEXT, since};
  CHECK_EQ(current.sent() - start, 18u);
  CHECK(sent_as(current, start, refused, 18u));
  CHECK_EQ(current.context().take_error(), 0u); }

TEST(manual_calls, with_an_arena_a_large_write_is_lent_whole)
{ Current current;
  CHECK(current.context().wire()->blobs().ready());
  const std::size_t write_room = current.context().wire()->room().inline_write();
  current.rig().root().manual().buffer_sub_data(array_buffer, 0, static_cast<intptr_t>(write_room) + 1, bulk);
  CHECK_EQ(current.sent(), 1u); }

TEST(manual_calls, without_an_arena_a_large_read_pixels_goes_through_the_staging_buffer)
{ Current current(no_arena);
  ManualCalls &calls = current.rig().root().manual();
  const GLuint staged = 21u;
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&staged), sizeof staged);
  for (std::uint32_t answer = 0u; answer < 3u; answer++) current.rig().host().gl_bytes(nullptr, 0u);
  calls.read_pixels(0, 0, 200, 100, 0x1908u, 0x1401u, bulk);
  const std::uint32_t read[] = {ids::kCmd_glGenBuffers,       ids::kCmd_glBindBuffer,       ids::kCmd_glBufferData,
                                ids::kCmd_glReadPixels,       ids::kCmd_glGetBufferSubData, ids::kCmd_glGetBufferSubData,
                                ids::kCmd_glBindBuffer};
  CHECK(sent_as(current, 0u, read, 7u));
  CHECK_EQ(current.argument_since(1u, 0u), pixel_pack_buffer);
  CHECK_EQ(current.argument_since(1u, 1u), staged);
  CHECK_EQ(current.argument_since(6u, 1u), 0u);
  CHECK_EQ(current.context().staging().name(), staged);
  CHECK(!current.context().arrays().pixel_buffer_bound(true));
  CHECK(current.context().invariants_hold());
  CHECK(current.rig().opengl32().make_current(nullptr, nullptr));
  CHECK(current.rig().opengl32().delete_context(current.handle()));
  bool deleted = false;
  for (std::uint32_t index = 7u; index < current.rig().kmt().commands() - 0u; index++)
      deleted = deleted || current.rig().kmt().command_id(index) == ids::kCmd_glDeleteBuffers;
  CHECK(deleted); }

TEST(manual_calls, without_an_arena_a_large_generated_upload_is_staged)
{ Current current(no_arena);
  const GLuint staged = 22u;
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&staged), sizeof staged);
  gen::Wrap_glTexSubImage2D(0x0DE1u, 0, 0, 0, 512, 256, 0x1908u, 0x1401u, bulk);
  const std::uint32_t upload[] = {ids::kCmd_glGenBuffers,    ids::kCmd_glBindBuffer,    ids::kCmd_glBufferData,
                                  ids::kCmd_glBufferSubData, ids::kCmd_glBufferSubData, ids::kCmd_glBufferSubData,
                                  ids::kCmd_glTexSubImage2D, ids::kCmd_glBindBuffer};
  CHECK(sent_as(current, 0u, upload, 8u));
  CHECK_EQ(current.argument_since(1u, 0u), 0x88ECu);
  gen::Wrap_glTexSubImage2D(0x0DE1u, 0, 0, 0, 16, 16, 0x1908u, 0x1401u, bulk);
  CHECK_EQ(current.sent(), 9u);
  CHECK_EQ(current.sent_since(8u), ids::kCmd_glTexSubImage2D);
  CHECK(current.context().invariants_hold()); }

namespace {

constexpr GLenum pixel_unpack_buffer = 0x88ECu, transform_feedback_buffer = 0x8C8Eu;
constexpr std::uint32_t sliced_buffer = 5u, plain_buffer = 6u, sliced_bytes = 4096u;

class SlicedCurrent {
public:
    SlicedCurrent()
    {
        rig_.kmt().open_host_window(av::MockKmt::rig_window_bytes);
        rig_.load_with_format();
        void *const handle = rig_.opengl32().create_context(rig_.dc());
        CHECK(handle != nullptr);
        rig_.host().gl_make("host gpu", "4.6");
        rig_.host().gl_integer(0);
        rig_.host().gl_slices(1u);
        rig_.host().gl_window(1u, 1u);
        CHECK(rig_.opengl32().make_current(rig_.dc(), handle));
        av::glicd::GuestGlContext &made = context();
        rig_.host().blob_import(0u, 0x0000700000000100ull);
        rig_.host().gl_slices(1u);
        CHECK_STATUS(made.slices().place(*made.wire(), sliced_buffer, sliced_bytes,
                                         av::glicd::BufferMapping::map_persistent | av::glicd::BufferMapping::map_write,
                                         nullptr),
                     av::Status::ok);
        made.flush();
        commands_ = rig_.kmt().commands();
    }

    GlIcdRig                  &rig() { return rig_; }
    std::uint32_t              error() { return context().take_error(); }
    ManualCalls               &calls() { return rig_.root().manual(); }
    av::glicd::GuestGlContext &context() { return *rig_.root().current(); }
    std::uint32_t              sent()
    {
        context().flush();
        std::uint32_t count = 0u;
        for (std::uint32_t at = commands_; at < rig_.kmt().commands(); at++)
            count += rig_.kmt().command_id(at) == av::CommandHeader::channel_stats_id ? 0u : 1u;
        return count;
    }
    std::uint32_t id(std::uint32_t index)
    {
        context().flush();
        std::uint32_t seen = 0u;
        for (std::uint32_t at = commands_; at < rig_.kmt().commands(); at++) {
            if (rig_.kmt().command_id(at) == av::CommandHeader::channel_stats_id) continue;
            if (seen++ == index) return rig_.kmt().command_id(at);
        }
        return 0u;
    }
    std::uint64_t argument(std::uint32_t index, std::uint32_t nth)
    {
        context().flush();
        std::uint32_t seen = 0u;
        for (std::uint32_t at = commands_; at < rig_.kmt().commands(); at++) {
            if (rig_.kmt().command_id(at) == av::CommandHeader::channel_stats_id) continue;
            if (seen++ != index) continue;
            av::WireReader reader(rig_.kmt().command_bytes(at) + av::CommandHeader::encoded_size,
                                  av::MockKmt::journal_bytes - av::CommandHeader::encoded_size);
            std::uint64_t  value = 0u;
            for (std::uint32_t arg = 0u; arg <= nth; arg++) CHECK(reader.read_varint(value));
            return value;
        }
        return 0u;
    }

private:
    GlIcdRig      rig_;
    std::uint32_t commands_ = 0u;
};

}

TEST(manual_calls_slices, a_pixel_buffer_binding_is_sliced_only_when_a_slice_is_bound_to_it)
{ SlicedCurrent current;
  ManualCalls  &calls = current.calls();
  CHECK(!calls.unpack_slice_bound());
  CHECK(!calls.pack_slice_bound());
  calls.bind_buffer(pixel_unpack_buffer, sliced_buffer);
  CHECK(calls.unpack_slice_bound());
  CHECK(!calls.pack_slice_bound());
  calls.bind_buffer(pixel_unpack_buffer, plain_buffer);
  CHECK(!calls.unpack_slice_bound());
  calls.bind_buffer(pixel_pack_buffer, sliced_buffer);
  CHECK(calls.pack_slice_bound());
  CHECK(!calls.unpack_slice_bound());
  calls.bind_buffer(pixel_pack_buffer, 0u);
  CHECK(!calls.pack_slice_bound()); }

TEST(manual_calls_slices, no_context_current_has_no_sliced_binding_and_refuses_nothing)
{ GlIcdRig rig;
  rig.load_with_format();
  ManualCalls &calls = rig.root().manual();
  const void  *pixels = reinterpret_cast<const void *>(8u);
  void        *target = reinterpret_cast<void *>(8u);
  CHECK(!calls.unpack_slice_bound());
  CHECK(!calls.pack_slice_bound());
  CHECK(!calls.refuse_sliced_unpack());
  CHECK(!calls.refuse_sliced_pack());
  CHECK(!calls.slice_unpack_pixels(pixels, 4u));
  CHECK(!calls.slice_pack_pixels(target, 4u));
  calls.unpack_slice_done();
  calls.pack_slice_done();
  CHECK(!calls.invalidate_named_buffer(sliced_buffer));
  CHECK(!calls.invalidate_named_buffer_range(sliced_buffer, 0, 4));
  CHECK_EQ(rig.kmt().commands(), 0u); }

TEST(manual_calls_slices, an_unpack_from_a_slice_reads_the_slices_memory_with_the_host_binding_dropped_around_it)
{ SlicedCurrent current;
  ManualCalls  &calls = current.calls();
  calls.bind_buffer(pixel_unpack_buffer, sliced_buffer);
  const std::uint32_t before = current.sent();
  const void         *pixels = reinterpret_cast<const void *>(64u);
  CHECK(calls.slice_unpack_pixels(pixels, 32u));
  const std::uint8_t *expected = nullptr;
  CHECK_EQ(current.context().slices().unpack_source(sliced_buffer, 64u, 32u, expected),
           av::glicd::SlicedBuffers::gl_no_error);
  CHECK(pixels == expected);
  CHECK_EQ(current.sent() - before, 1u);
  CHECK_EQ(current.id(before), ids::kCmd_glBindBuffer);
  CHECK_EQ(current.argument(before, 0u), pixel_unpack_buffer);
  CHECK_EQ(current.argument(before, 1u), 0u);
  calls.unpack_slice_done();
  CHECK_EQ(current.sent() - before, 2u);
  CHECK_EQ(current.id(before + 1u), ids::kCmd_glBindBuffer);
  CHECK_EQ(current.argument(before + 1u, 0u), pixel_unpack_buffer);
  CHECK_EQ(current.argument(before + 1u, 1u), sliced_buffer);
  CHECK_EQ(current.error(), 0u); }

TEST(manual_calls_slices, an_unpack_past_the_slice_is_refused_with_an_error_and_sends_nothing)
{ SlicedCurrent current;
  ManualCalls  &calls = current.calls();
  calls.bind_buffer(pixel_unpack_buffer, sliced_buffer);
  const std::uint32_t before = current.sent();
  const void         *pixels = reinterpret_cast<const void *>(sliced_bytes - 8u);
  CHECK(!calls.slice_unpack_pixels(pixels, 32u));
  CHECK(pixels == reinterpret_cast<const void *>(sliced_bytes - 8u));
  CHECK_EQ(current.sent(), before);
  CHECK_EQ(current.error(), gl_invalid_operation); }

TEST(manual_calls_slices, a_pack_into_a_slice_writes_the_slices_memory_with_the_host_binding_dropped_around_it)
{ SlicedCurrent current;
  ManualCalls  &calls = current.calls();
  calls.bind_buffer(pixel_pack_buffer, sliced_buffer);
  const std::uint32_t before = current.sent();
  void               *pixels = reinterpret_cast<void *>(128u);
  CHECK(calls.slice_pack_pixels(pixels, 16u));
  std::uint8_t *expected = nullptr;
  CHECK_EQ(current.context().slices().pack_target(sliced_buffer, 128u, 16u, expected),
           av::glicd::SlicedBuffers::gl_no_error);
  CHECK(pixels == expected);
  static_cast<std::uint8_t *>(pixels)[0] = 0x66u;
  std::uint8_t seen = 0u;
  CHECK_EQ(current.context().slices().read(sliced_buffer, 128, 1, &seen), av::glicd::SlicedBuffers::gl_no_error);
  CHECK_EQ(seen, 0x66u);
  CHECK_EQ(current.id(before), ids::kCmd_glBindBuffer);
  CHECK_EQ(current.argument(before, 0u), pixel_pack_buffer);
  CHECK_EQ(current.argument(before, 1u), 0u);
  calls.pack_slice_done();
  CHECK_EQ(current.argument(before + 1u, 0u), pixel_pack_buffer);
  CHECK_EQ(current.argument(before + 1u, 1u), sliced_buffer);
  void *beyond = reinterpret_cast<void *>(sliced_bytes);
  CHECK(!calls.slice_pack_pixels(beyond, 1u));
  CHECK_EQ(current.error(), gl_invalid_operation); }

TEST(manual_calls_slices, a_sliced_pixel_binding_is_refused_where_the_call_cannot_use_it)
{ SlicedCurrent current;
  ManualCalls  &calls = current.calls();
  CHECK(!calls.refuse_sliced_unpack());
  CHECK(!calls.refuse_sliced_pack());
  CHECK_EQ(current.error(), 0u);
  calls.bind_buffer(pixel_unpack_buffer, sliced_buffer);
  CHECK(calls.refuse_sliced_unpack());
  CHECK_EQ(current.error(), gl_invalid_operation);
  CHECK(!calls.refuse_sliced_pack());
  CHECK_EQ(current.error(), 0u);
  calls.bind_buffer(pixel_pack_buffer, sliced_buffer);
  CHECK(calls.refuse_sliced_pack());
  CHECK_EQ(current.error(), gl_invalid_operation);
  calls.bind_buffer(pixel_pack_buffer, plain_buffer);
  CHECK(!calls.refuse_sliced_pack());
  CHECK_EQ(current.error(), 0u); }

TEST(manual_calls_slices, invalidating_a_sliced_buffer_is_answered_here_and_any_other_is_left_to_the_host)
{ SlicedCurrent current;
  ManualCalls  &calls = current.calls();
  const std::uint32_t before = current.sent();
  CHECK(calls.invalidate_named_buffer(sliced_buffer));
  CHECK(!calls.invalidate_named_buffer(plain_buffer));
  CHECK(calls.invalidate_named_buffer_range(sliced_buffer, 16, 64));
  CHECK_EQ(current.error(), 0u);
  CHECK(!calls.invalidate_named_buffer_range(plain_buffer, 16, 64));
  CHECK(calls.invalidate_named_buffer_range(sliced_buffer, sliced_bytes - 4, 64));
  CHECK_EQ(current.error(), gl_invalid_value);
  CHECK(calls.invalidate_named_buffer_range(sliced_buffer, -1, 64));
  CHECK_EQ(current.error(), gl_invalid_value);
  CHECK_EQ(current.sent(), before); }

TEST(manual_calls_slices, a_write_whose_binding_the_host_never_answers_sends_nothing_after_the_question)
{ SlicedCurrent current;
  ManualCalls  &calls = current.calls();
  const std::uint32_t deleted[] = {3u};
  const std::uint8_t  data[4] = {1u, 2u, 3u, 4u};
  calls.bind_buffer(transform_feedback_buffer, 9u);
  calls.delete_transform_feedbacks(1, deleted);
  const std::uint32_t before = current.sent();
  current.rig().kmt().withhold_answer_at(1u);
  calls.buffer_sub_data(transform_feedback_buffer, 0, sizeof data, data);
  CHECK_EQ(current.sent(), before + 1u);
  CHECK_EQ(current.id(before), ids::kCmd_glGetIntegerv);
  CHECK_EQ(current.context().arrays().bound_buffer(transform_feedback_buffer),
           av::glicd::ClientArrayState::unknown);
  CHECK_EQ(current.error(), 0x0505u); }

TEST(manual_calls_slices, deleting_transform_feedbacks_forgets_what_was_bound_to_their_target)
{ SlicedCurrent current;
  ManualCalls  &calls = current.calls();
  const std::uint32_t ids_deleted[] = {3u, 4u};
  calls.bind_buffer(transform_feedback_buffer, 9u);
  CHECK_EQ(current.context().arrays().bound_buffer(transform_feedback_buffer), 9u);
  calls.delete_transform_feedbacks(0, ids_deleted);
  calls.delete_transform_feedbacks(2, nullptr);
  CHECK_EQ(current.context().arrays().bound_buffer(transform_feedback_buffer), 9u);
  calls.delete_transform_feedbacks(2, ids_deleted);
  CHECK_EQ(current.context().arrays().bound_buffer(transform_feedback_buffer),
           av::glicd::ClientArrayState::unknown);
  CHECK_EQ(current.id(current.sent() - 1u), ids::kCmd_glDeleteTransformFeedbacks); }

TEST(manual_calls_window, the_window_framebuffer_and_buffers_are_translated_to_the_hosts_when_the_window_is_bound)
{ Current current;
  constexpr GLenum gl_framebuffer = 0x8D40u, gl_back = 0x0405u, gl_color_attachment0 = 0x8CE0u;
  ManualCalls     &calls = current.rig().root().manual();
  calls.bind_framebuffer(gl_framebuffer, 0u);
  calls.draw_buffer(gl_back);
  CHECK_EQ(current.sent_since(0u), ids::kCmd_glBindFramebuffer);
  CHECK_EQ(current.argument_since(0u, 1u), 100u);
  CHECK_EQ(current.sent_since(1u), ids::kCmd_glDrawBuffer);
  CHECK_EQ(current.argument_since(1u, 0u), gl_color_attachment0);
  calls.bind_framebuffer(gl_framebuffer, 7u);
  calls.draw_buffer(gl_back);
  CHECK_EQ(current.argument_since(2u, 1u), 7u);
  CHECK_EQ(current.argument_since(3u, 0u), gl_back);
  CHECK(current.context().invariants_hold()); }

namespace {

struct WaitSent {
    std::uint64_t sync = 0u;
    std::uint64_t flags = 0u;
    std::uint64_t timeout = 0u;
};

WaitSent wait_sent(Current &current, std::uint32_t index)
{
    WaitSent sent;
    CHECK_EQ(current.sent_since(index), ids::kCmd_glClientWaitSync);
    av::WireReader reader(current.command_since(index) + av::CommandHeader::encoded_size,
                          av::MockKmt::journal_bytes - av::CommandHeader::encoded_size);
    CHECK(reader.read_pod(sent.sync));
    CHECK(reader.read_varint(sent.flags));
    CHECK(reader.read_varint(sent.timeout));
    return sent;
}

}

TEST(sync_wait_probe, a_wait_the_host_answers_signaled_is_done_with_that_answer)
{ Current current;
  current.rig().host().gl_varint(SyncWaitProbe::gl_already_signaled);
  SyncWaitProbe probe(*current.context().wire(), 0x77u, SyncWaitProbe::gl_sync_flush_commands_bit);
  CHECK(probe.ask(1000u));
  CHECK_EQ(probe.result(), SyncWaitProbe::gl_already_signaled);
  const WaitSent sent = wait_sent(current, 0u);
  CHECK_EQ(sent.sync, 0x77u);
  CHECK_EQ(sent.flags, SyncWaitProbe::gl_sync_flush_commands_bit);
  CHECK_EQ(sent.timeout, 1000u); }

TEST(sync_wait_probe, a_wait_that_timed_out_asks_again_without_flushing_and_a_signal_after_it_is_a_satisfied_condition)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  SyncWaitProbe     probe(*current.context().wire(), 0x77u, SyncWaitProbe::gl_sync_flush_commands_bit | 0x4u);
  CHECK_EQ(probe.result(), SyncWaitProbe::gl_timeout_expired);
  host.gl_varint(SyncWaitProbe::gl_timeout_expired);
  CHECK(!probe.ask(500u));
  CHECK_EQ(probe.result(), SyncWaitProbe::gl_timeout_expired);
  host.gl_varint(SyncWaitProbe::gl_already_signaled);
  CHECK(probe.ask(500u));
  CHECK_EQ(probe.result(), SyncWaitProbe::gl_condition_satisfied);
  CHECK_EQ(wait_sent(current, 0u).flags, SyncWaitProbe::gl_sync_flush_commands_bit | 0x4u);
  CHECK_EQ(wait_sent(current, 1u).flags, 0x4u);
  probe.pause(500u);
  CHECK_EQ(probe.result(), SyncWaitProbe::gl_condition_satisfied); }

TEST(sync_wait_probe, a_condition_the_host_satisfies_is_reported_as_it_came)
{ Current current;
  current.rig().host().gl_varint(SyncWaitProbe::gl_condition_satisfied);
  SyncWaitProbe probe(*current.context().wire(), 0x77u, 0u);
  CHECK(probe.ask(0u));
  CHECK_EQ(probe.result(), SyncWaitProbe::gl_condition_satisfied);
  CHECK_EQ(wait_sent(current, 0u).flags, 0u); }

TEST(sync_wait_probe, an_answer_after_a_timeout_other_than_signaled_is_reported_as_it_came)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  SyncWaitProbe     probe(*current.context().wire(), 0x77u, 0u);
  host.gl_varint(SyncWaitProbe::gl_timeout_expired);
  CHECK(!probe.ask(500u));
  host.gl_varint(0x911Du);
  CHECK(probe.ask(500u));
  CHECK_EQ(probe.result(), 0x911Du); }

TEST(manual_calls_slices, writes_into_a_sliced_buffer_are_refused_and_reads_come_from_its_memory)
{ SlicedCurrent current;
  ManualCalls  &calls = current.calls();
  calls.bind_buffer(array_buffer, sliced_buffer);
  std::uint8_t *target = nullptr;
  CHECK_EQ(current.context().slices().pack_target(sliced_buffer, 0u, 4u, target), av::glicd::SlicedBuffers::gl_no_error);
  const std::uint8_t kept[4] = {9u, 8u, 7u, 6u};
  std::memcpy(target, kept, sizeof kept);
  const std::uint32_t before = current.sent();
  const std::uint8_t  data[4] = {1u, 2u, 3u, 4u};
  calls.buffer_sub_data(array_buffer, 0, sizeof data, data);
  CHECK_EQ(current.error(), gl_invalid_operation);
  calls.named_buffer_sub_data(sliced_buffer, 0, sizeof data, data);
  CHECK_EQ(current.error(), gl_invalid_operation);
  calls.named_buffer_sub_data_ext(sliced_buffer, 0, sizeof data, data);
  CHECK_EQ(current.error(), gl_invalid_operation);
  std::uint8_t seen[4] = {};
  calls.get_buffer_sub_data(array_buffer, 0, sizeof seen, seen);
  CHECK(std::memcmp(seen, kept, sizeof kept) == 0);
  std::memset(seen, 0, sizeof seen);
  calls.get_named_buffer_sub_data(sliced_buffer, 0, sizeof seen, seen);
  CHECK(std::memcmp(seen, kept, sizeof kept) == 0);
  std::memset(seen, 0, sizeof seen);
  calls.get_named_buffer_sub_data_ext(sliced_buffer, 0, sizeof seen, seen);
  CHECK(std::memcmp(seen, kept, sizeof kept) == 0);
  CHECK_EQ(current.error(), 0u);
  CHECK_EQ(current.sent(), before); }

TEST(manual_calls_slices, a_sliced_buffer_is_cleared_in_place_and_any_other_is_left_to_the_host)
{ SlicedCurrent current;
  ManualCalls  &calls = current.calls();
  constexpr std::uint32_t gl_r8 = 0x8229u, gl_red = 0x1903u, gl_unsigned_byte = 0x1401u;
  const std::uint8_t      fill = 0x5Au;
  calls.bind_buffer(array_buffer, sliced_buffer);
  const std::uint32_t before = current.sent();
  CHECK(calls.clear_bound_buffer(array_buffer, gl_r8, gl_red, gl_unsigned_byte, &fill));
  std::uint8_t seen[4] = {};
  calls.get_named_buffer_sub_data(sliced_buffer, 0, sizeof seen, seen);
  CHECK_EQ(seen[0], 0x5Au);
  CHECK_EQ(seen[3], 0x5Au);
  CHECK(calls.clear_bound_buffer_range(array_buffer, gl_r8, 1, 2, gl_red, gl_unsigned_byte, &fill));
  CHECK(calls.clear_named_buffer(sliced_buffer, gl_r8, gl_red, gl_unsigned_byte, &fill));
  CHECK(calls.clear_named_buffer_range(sliced_buffer, gl_r8, 0, 4, gl_red, gl_unsigned_byte, &fill));
  CHECK_EQ(current.error(), 0u);
  CHECK(calls.clear_named_buffer(sliced_buffer, 0u, gl_red, gl_unsigned_byte, &fill));
  CHECK_EQ(current.error(), 0x0500u);
  CHECK(calls.clear_named_buffer_range(sliced_buffer, gl_r8, -1, 2, gl_red, gl_unsigned_byte, &fill));
  CHECK_EQ(current.error(), gl_invalid_value);
  CHECK(!calls.clear_named_buffer(plain_buffer, gl_r8, gl_red, gl_unsigned_byte, &fill));
  CHECK(!calls.clear_named_buffer_range(plain_buffer, gl_r8, 0, 4, gl_red, gl_unsigned_byte, &fill));
  calls.bind_buffer(array_buffer, plain_buffer);
  CHECK(!calls.clear_bound_buffer(array_buffer, gl_r8, gl_red, gl_unsigned_byte, &fill));
  CHECK(!calls.clear_bound_buffer_range(array_buffer, gl_r8, 0, 4, gl_red, gl_unsigned_byte, &fill));
  CHECK(!calls.clear_bound_buffer(0x1234u, gl_r8, gl_red, gl_unsigned_byte, &fill));
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK(!calls.clear_bound_buffer_range(0x1234u, gl_r8, 0, 4, gl_red, gl_unsigned_byte, &fill));
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK_EQ(current.sent(), before + 1u); }

TEST(manual_calls, the_pinned_buffer_target_binds_a_name_here_and_pins_the_memory_a_data_call_gives)
{ Current      current;
  ManualCalls &calls = current.rig().root().manual();
  constexpr GLenum pinned_target = av::glicd::PinnedBuffers::target;
  alignas(4096) static std::uint8_t pages[2u * 4096u];
  const std::uint32_t before = current.sent();
  calls.buffer_data(pinned_target, 64, pages, 0x88E4u);
  CHECK_EQ(current.error(), gl_invalid_operation);
  calls.bind_buffer(pinned_target, 7u);
  CHECK_EQ(current.context().pinned().bound(), 7u);
  CHECK_EQ(current.sent(), before);
  calls.buffer_data(pinned_target, 0, pages, 0x88E4u);
  CHECK_EQ(current.error(), gl_invalid_value);
  calls.buffer_data(pinned_target, 64, nullptr, 0x88E4u);
  CHECK_EQ(current.error(), gl_invalid_value);
  CHECK_EQ(current.sent(), before);
  current.rig().host().blob_import(0u, 0x0000700000000300ull);
  current.rig().host().gl_errors_since_mark(gl_invalid_operation);
  const std::uint32_t refused_at = current.sent();
  calls.buffer_data(pinned_target, 64, pages + 100, 0x88E4u);
  CHECK_EQ(current.sent_since(refused_at + 1u), glmem::kCmd_MarkGlErrors);
  CHECK_EQ(current.sent_since(refused_at + 5u), glmem::kCmd_ErrorsSinceMark);
  CHECK_EQ(current.context().take_error(), 0u);
  current.rig().host().blob_import(0u, 0x0000700000000400ull);
  current.rig().host().gl_errors_since_mark(0u);
  const std::uint32_t pinned_at = current.sent();
  calls.buffer_data(pinned_target, 64, pages + 100, 0x88E4u);
  CHECK_EQ(current.sent_since(pinned_at + 1u), glmem::kCmd_MarkGlErrors);
  CHECK_EQ(current.sent_since(pinned_at + 2u), ids::kCmd_glBindBuffer);
  CHECK_EQ(current.argument_since(pinned_at + 2u, 0u), 0x8F37u);
  CHECK_EQ(current.argument_since(pinned_at + 2u, 1u), 7u);
  CHECK_EQ(current.sent_since(pinned_at + 3u), ids::kCmd_glNamedBufferStorageMemEXT);
  CHECK_EQ(current.argument_since(pinned_at + 3u, 0u), 7u);
  CHECK_EQ(current.sent_since(pinned_at + 4u), ids::kCmd_glBindBuffer);
  CHECK_EQ(current.argument_since(pinned_at + 4u, 1u), 0u);
  CHECK_EQ(current.sent_since(pinned_at + 5u), glmem::kCmd_ErrorsSinceMark);
  CHECK_EQ(current.context().take_error(), 0u);
  const std::uint32_t pinned = current.sent();
  calls.buffer_data(pinned_target, 64, pages + 100, 0x88E4u);
  CHECK_EQ(current.sent(), pinned);
  CHECK_EQ(current.error(), gl_invalid_operation); }

TEST(manual_calls, an_atomic_counter_binding_distrusts_the_copies_of_buffers_a_shader_may_write)
{ Current                   current;
  ManualCalls              &calls = current.rig().root().manual();
  constexpr GLenum          atomic = 0x92C0u;
  av::glicd::BufferShadows &shadows = current.context().shadows();
  CHECK(shadows.trusted());
  calls.bind_buffer_indexed(atomic, 0u);
  CHECK(shadows.trusted());
  calls.bind_buffer_indexed(atomic, 3u);
  CHECK(!shadows.trusted()); }

TEST(manual_calls, the_client_attribute_stack_and_vertex_array_elements_follow_the_calls_of_the_current_context)
{ Current                    current;
  ManualCalls               &calls = current.rig().root().manual();
  av::glicd::ClientArrayState &arrays = current.context().arrays();
  constexpr std::uint32_t     vertex_bit = av::glicd::ClientArrayState::client_vertex_array_bit;
  calls.bind_buffer(array_buffer, 5u);
  calls.client_attributes_pushed(vertex_bit);
  calls.bind_buffer(array_buffer, 9u);
  calls.client_attributes_popped();
  CHECK_EQ(arrays.bound_buffer(array_buffer), 5u);
  calls.client_attributes_pushed(vertex_bit);
  calls.client_attributes_reset(av::glicd::ClientArrayState::client_pixel_store_bit);
  calls.bind_buffer(pixel_pack_buffer, 4u);
  calls.client_attributes_reset(av::glicd::ClientArrayState::client_pixel_store_bit);
  CHECK_EQ(arrays.bound_buffer(pixel_pack_buffer), 0u);
  calls.bind_vertex_array(3u);
  calls.vertex_array_elements(3u, 8u);
  CHECK_EQ(arrays.bound_buffer(element_array_buffer), 8u);
  CHECK(current.context().invariants_hold()); }

TEST(manual_calls, with_nothing_current_a_clear_a_staging_a_finish_and_the_attribute_stack_do_nothing)
{ GlIcdRig rig;
  rig.load_with_format();
  ManualCalls &calls = rig.root().manual();
  constexpr std::uint32_t gl_r8 = 0x8229u, gl_red = 0x1903u, gl_unsigned_byte = 0x1401u;
  const std::uint8_t      fill = 1u;
  std::uint8_t            pixels[4] = {};
  const std::uint32_t     ids_deleted[] = {3u};
  CHECK(!calls.clear_bound_buffer(array_buffer, gl_r8, gl_red, gl_unsigned_byte, &fill));
  CHECK(!calls.clear_bound_buffer_range(array_buffer, gl_r8, 0, 4, gl_red, gl_unsigned_byte, &fill));
  CHECK(!calls.clear_named_buffer(1u, gl_r8, gl_red, gl_unsigned_byte, &fill));
  CHECK(!calls.clear_named_buffer_range(1u, gl_r8, 0, 4, gl_red, gl_unsigned_byte, &fill));
  CHECK(!calls.stage_download(pixels, std::size_t{1} << 20u));
  calls.finish_download(pixels, sizeof pixels);
  calls.client_attributes_pushed(1u);
  calls.client_attributes_reset(1u);
  calls.vertex_array_elements(1u, 2u);
  calls.delete_transform_feedbacks(1, ids_deleted);
  calls.finish();
  CHECK_EQ(rig.kmt().commands(), 0u); }

TEST(manual_calls, without_an_arena_a_large_download_is_staged_and_finished_through_the_wrappers)
{ Current current(no_arena);
  ManualCalls &calls = current.rig().root().manual();
  const GLuint staged = 23u;
  current.rig().host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&staged), sizeof staged);
  CHECK(calls.stage_download(bulk, 200u * 100u * 4u));
  CHECK_EQ(current.context().staging().name(), staged);
  for (std::uint32_t answer = 0u; answer < 2u; answer++) current.rig().host().gl_bytes(nullptr, 0u);
  calls.finish_download(bulk, 200u * 100u * 4u);
  CHECK_EQ(current.sent_since(current.sent() - 1u), ids::kCmd_glBindBuffer);
  CHECK(current.context().invariants_hold()); }

TEST(manual_calls, the_ext_buffer_calls_send_small_data_whole_and_keep_what_they_can_of_it)
{ Current                   current;
  ManualCalls              &calls = current.rig().root().manual();
  av::glicd::BufferShadows &shadows = current.context().shadows();
  std::uint8_t              zeros[16] = {};
  shadows.keep(4u, 0u, sizeof zeros, zeros);
  const std::uint8_t data[4] = {1u, 2u, 3u, 4u};
  const std::uint32_t before = current.sent();
  calls.named_buffer_sub_data_ext(4u, 4, sizeof data, data);
  CHECK(std::memcmp(shadows.covering(4u, 4u, 4u), data, sizeof data) == 0);
  calls.named_buffer_sub_data_ext(4u, -1, sizeof data, data);
  calls.named_buffer_sub_data_ext(4u, 0, -1, data);
  CHECK_EQ(shadows.covering(4u, 0u, 1u)[0], 0u);
  calls.named_buffer_data_ext(4u, sizeof data, data, 0x88E4u);
  calls.named_buffer_storage_ext(4u, sizeof data, data, 0u);
  const std::uint32_t expected[] = {ids::kCmd_glNamedBufferSubDataEXT, ids::kCmd_glNamedBufferSubDataEXT,
                                    ids::kCmd_glNamedBufferSubDataEXT, ids::kCmd_glNamedBufferDataEXT,
                                    ids::kCmd_glNamedBufferStorageEXT};
  CHECK_EQ(current.sent(), before + 5u);
  for (std::uint32_t index = 0u; index < 5u; index++) CHECK_EQ(current.sent_since(before + index), expected[index]);
  std::uint8_t seen[4] = {};
  current.rig().host().gl_bytes(data, sizeof data);
  calls.get_named_buffer_sub_data(4u, 0, sizeof seen, seen);
  CHECK(std::memcmp(seen, data, sizeof data) == 0);
  std::memset(seen, 0, sizeof seen);
  current.rig().host().gl_bytes(data, sizeof data);
  calls.get_named_buffer_sub_data_ext(4u, 0, sizeof seen, seen);
  CHECK(std::memcmp(seen, data, sizeof data) == 0);
  CHECK_EQ(current.sent_since(before + 5u), ids::kCmd_glGetNamedBufferSubData);
  CHECK_EQ(current.sent_since(before + 6u), ids::kCmd_glGetNamedBufferSubDataEXT); }

TEST(manual_calls_slices, a_slice_is_placed_by_storage_calls_and_a_plain_storage_call_leaves_the_slice_alone)
{ SlicedCurrent current;
  ManualCalls  &calls = current.calls();
  constexpr std::uint32_t storage_flags = av::glicd::BufferMapping::map_persistent | av::glicd::BufferMapping::map_write;
  constexpr std::uint32_t new_buffer = 8u, ext_buffer = 9u, named_buffer = 10u;
  calls.bind_buffer(array_buffer, new_buffer);
  current.rig().host().gl_slices(1u);
  calls.buffer_storage(array_buffer, 4096, nullptr, storage_flags);
  CHECK(current.context().slices().holds(new_buffer));
  current.rig().host().gl_slices(1u);
  calls.named_buffer_storage(named_buffer, 4096, nullptr, storage_flags);
  CHECK(current.context().slices().holds(named_buffer));
  current.rig().host().gl_slices(1u);
  calls.named_buffer_storage_ext(ext_buffer, 4096, nullptr, storage_flags);
  CHECK(current.context().slices().holds(ext_buffer));
  const std::uint32_t before = current.sent();
  calls.bind_buffer(array_buffer, plain_buffer);
  calls.buffer_storage(array_buffer, 4096, nullptr, 0u);
  CHECK(!current.context().slices().holds(plain_buffer));
  CHECK_EQ(current.sent(), before + 2u);
  calls.bind_buffer(0x1234u, 11u);
  calls.buffer_storage(0x1234u, 4096, nullptr, storage_flags);
  CHECK(!current.context().slices().holds(11u));
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK(current.context().invariants_hold()); }

TEST(manual_calls, vertex_buffer_offsets_cross_as_eight_byte_elements)
{ Current current;
  const GLuint   buffers[2] = {4u, 5u};
  const GLintptr offsets[2] = {16, 32};
  const GLsizei  strides[2] = {12, 12};
  gen::Wrap_glBindVertexBuffers(0u, 2, buffers, offsets, strides);
  gen::Wrap_glBindBuffersRange(array_buffer, 0u, 2, buffers, offsets, offsets);
  gen::Wrap_glVertexArrayVertexBuffers(3u, 0u, 2, buffers, offsets, strides);
  CHECK_EQ(current.sent(), 3u);
  CHECK_EQ(current.sent_since(0u), ids::kCmd_glBindVertexBuffers);
  CHECK_EQ(current.sent_since(1u), ids::kCmd_glBindBuffersRange);
  CHECK_EQ(current.sent_since(2u), ids::kCmd_glVertexArrayVertexBuffers); }

TEST(manual_calls, a_negative_buffer_size_is_an_error_without_a_host_call)
{ Current current;
  const std::uint8_t data[4] = {};
  const std::uint32_t before = current.sent();
  gen::Wrap_glBufferData(array_buffer, -1, data, 0x88E4u);
  CHECK_EQ(current.error(), gl_invalid_value);
  gen::Wrap_glNamedBufferData(3u, -8, data, 0x88E4u);
  CHECK_EQ(current.error(), gl_invalid_value);
  gen::Wrap_glNamedBufferStorage(3u, -8, data, 0u);
  CHECK_EQ(current.error(), gl_invalid_value);
  gen::Wrap_glBufferStorage(array_buffer, -8, data, 0u);
  CHECK_EQ(current.error(), gl_invalid_value);
  CHECK_EQ(current.sent(), before); }

TEST(manual_calls, storage_without_dynamic_storage_refuses_subdata_and_reports_only_the_flags_the_application_gave)
{ Current current;
  const std::uint8_t data[8] = {};
  gen::Wrap_glBindBuffer(array_buffer, 4u);
  gen::Wrap_glBufferStorage(array_buffer, sizeof data, data, 0x0002u);
  const std::uint32_t before = current.sent();
  current.rig().host().gl_storage_state(storage_immutable, 0x0002u | 0x0100u);
  gen::Wrap_glBufferSubData(array_buffer, 0, 4, data);
  CHECK_EQ(current.error(), gl_invalid_operation);
  gen::Wrap_glNamedBufferSubData(4u, 0, 4, data);
  CHECK_EQ(current.error(), gl_invalid_operation);
  CHECK_EQ(current.sent(), before + 1u);
  CHECK_EQ(current.sent_since(before), glmem::kCmd_BufferStorageState);
  GLint flags = -1;
  gen::Wrap_glGetBufferParameteriv(array_buffer, 0x8220u, &flags);
  CHECK_EQ(flags, 0x0002);
  gen::Wrap_glBindBuffer(array_buffer, 5u);
  gen::Wrap_glBufferStorage(array_buffer, sizeof data, data, 0x0100u);
  gen::Wrap_glBufferSubData(array_buffer, 0, 4, data);
  const GLuint deleted[] = {4u};
  gen::Wrap_glDeleteBuffers(1, deleted);
  gen::Wrap_glBindBuffer(array_buffer, 4u);
  gen::Wrap_glBufferSubData(array_buffer, 0, 4, data);
  CHECK_EQ(current.sent(), before + 7u); }

TEST(manual_calls, a_negative_name_count_is_an_invalid_value_without_a_host_call)
{ Current current;
  GLuint names[2] = {};
  const std::uint32_t before = current.sent();
  gen::Wrap_glGenTextures(-1, names);
  CHECK_EQ(current.error(), gl_invalid_value);
  gen::Wrap_glGenBuffers(-1, names);
  CHECK_EQ(current.error(), gl_invalid_value);
  gen::Wrap_glGenVertexArrays(-1, names);
  CHECK_EQ(current.error(), gl_invalid_value);
  CHECK_EQ(current.sent(), before); }

TEST(manual_calls, a_framebuffer_name_is_the_hosts_to_answer_and_zero_is_never_one)
{ Current current;
  const std::uint32_t before = current.sent();
  CHECK_EQ(gen::Wrap_glIsFramebuffer(0u), 0u);
  CHECK_EQ(current.sent(), before);
  current.rig().host().gl_varint(0u);
  CHECK_EQ(gen::Wrap_glIsFramebuffer(5u), 0u);
  CHECK_EQ(current.sent(), before + 1u);
  CHECK_EQ(current.argument_since(before, 0u), 5u);
  current.rig().host().gl_varint(1u);
  CHECK_EQ(gen::Wrap_glIsFramebuffer(5u), 1u); }

TEST(manual_calls, a_map_asking_for_access_its_storage_was_made_without_is_refused_and_maps_nothing)
{ Current current;
  av::ScriptedHost &host = current.rig().host();
  constexpr GLbitfield write_only = 0x0002u, read_only = 0x0001u, persistent = 0x0040u, coherent = 0x0080u;
  gen::Wrap_glNamedBufferStorage(4u, 16, nullptr, write_only);
  std::uint32_t mark = current.sent();
  host.gl_storage_state(storage_immutable, write_only | 0x0100u);
  CHECK(gen::Wrap_glMapNamedBufferRange(4u, 0, 16, write_only | persistent) == nullptr);
  CHECK_EQ(current.context().take_error(), gl_invalid_operation);
  CHECK_EQ(current.sent() - mark, 1u);
  CHECK_EQ(current.sent_since(mark), glmem::kCmd_BufferStorageState);
  CHECK(gen::Wrap_glMapNamedBufferRange(4u, 0, 16, read_only) == nullptr);
  CHECK_EQ(current.context().take_error(), gl_invalid_operation);
  gen::Wrap_glBindBuffer(array_buffer, 4u);
  CHECK(gen::Wrap_glMapBuffer(array_buffer, gl_read_write) == nullptr);
  CHECK_EQ(current.context().take_error(), gl_invalid_operation);
  gen::Wrap_glNamedBufferStorage(5u, 16, nullptr, write_only | persistent);
  host.gl_storage_state(storage_immutable, write_only | persistent | 0x0100u);
  CHECK(gen::Wrap_glMapNamedBufferRange(5u, 0, 16, write_only | persistent | coherent) == nullptr);
  CHECK_EQ(current.context().take_error(), gl_invalid_operation);
  CHECK_EQ(current.sent() - mark, 4u);
  CHECK_EQ(current.context().mappings().held(), 0u);
  gen::Wrap_glNamedBufferData(6u, 16, nullptr, static_draw);
  mark = current.sent();
  CHECK(gen::Wrap_glMapNamedBufferRange(6u, 0, 16, write_only | persistent) == nullptr);
  CHECK_EQ(current.context().take_error(), gl_invalid_operation);
  CHECK(gen::Wrap_glMapNamedBufferRange(6u, 0, 16, write_only | 0x0004u) != nullptr);
  CHECK_EQ(current.context().take_error(), 0u);
  CHECK_EQ(current.sent(), mark);
  CHECK(gen::Wrap_glUnmapNamedBuffer(6u) == 1u);
  CHECK(current.context().mappings().invariants_hold()); }

TEST(manual_calls, pinned_memory_has_the_storage_flags_buffer_data_gives_whatever_the_hosts_store_holds)
{ Current current;
  pinned_data(current, 0u);
  CHECK_EQ(current.context().take_error(), 0u);
  const std::uint32_t mark = current.sent();
  CHECK(gen::Wrap_glMapNamedBufferRange(written_buffer, 0, 64, 0x0002u | 0x0040u) == nullptr);
  CHECK_EQ(current.context().take_error(), gl_invalid_operation);
  GLint flags = 0;
  gen::Wrap_glGetNamedBufferParameteriv(written_buffer, 0x8220u, &flags);
  CHECK_EQ(flags, 0x0103);
  CHECK_EQ(current.sent(), mark);
  CHECK(current.context().mappings().invariants_hold()); }
