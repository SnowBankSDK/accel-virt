#include "harness/executor/recording_gl.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/opengl/gl_command_names.h"
#include "proto/generated/opengl/gl_dispatch_server.h"
#include "proto/generated/opengl/gl_protocol_ids.h"
#include "proto/wire/guest_bytes.hpp"
#include "proto/wire/wire_arena.hpp"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

#include <cstdint>
#include <cstring>

using av::RecordingGl;
using av::WireArena;
using av::WireReader;
using av::WireWriter;

namespace {

constexpr std::size_t block_bytes = 1u << 16;
constexpr std::size_t frame_bytes = 128u;
constexpr std::size_t reply_bytes = 1u << 17;

constexpr std::uint64_t rgba = 0x1908u;
constexpr std::uint64_t rgb = 0x1907u;
constexpr std::uint64_t unsigned_byte = 0x1401u;
constexpr std::uint64_t floating = 0x1406u;
constexpr std::uint64_t pack_alignment = 0x0D05u;
constexpr std::uint64_t pack_skip_rows = 0x0D03u;
constexpr std::uint64_t pixel_pack_buffer = 0x88EBu;
constexpr std::uint32_t invalid_enum = 0x0500u;
constexpr std::uint32_t invalid_value = 0x0501u;
constexpr std::uint8_t  inline_bytes = 1u;
constexpr std::uint8_t  buffer_offset = 2u;

class GlSession {
public:
    GlSession() : block_{}, arena_(block_, sizeof block_), gl_(block_, arena_), reply_{}, answered_(0u) {}

    bool run(std::uint32_t command, const WireWriter &frame, const std::uint8_t *bytes)
    {
        return run_on(gl_.table(), command, frame, bytes);
    }

    bool run_on(const av::glproto::RealGl &table, std::uint32_t command, const WireWriter &frame,
                const std::uint8_t *bytes)
    {
        arena_.reset();
        WireReader payload(bytes, frame.offset());
        WireWriter answer(reply_, sizeof reply_);
        const bool ran = av::glproto::dispatch_command(table, command, payload, answer, arena_);
        answered_ = answer.offset();
        return ran;
    }

    std::size_t answered() const { return answered_; }
    const std::uint8_t *reply() const { return reply_; }

    bool read(std::int64_t width, std::int64_t height, std::uint64_t format, std::uint64_t type,
              std::uint64_t room)
    {
        std::uint8_t bytes[frame_bytes];
        WireWriter frame(bytes, sizeof bytes);
        frame.write_varint(0u);
        frame.write_varint(0u);
        frame.write_varint(static_cast<std::uint64_t>(width));
        frame.write_varint(static_cast<std::uint64_t>(height));
        frame.write_varint(format);
        frame.write_varint(type);
        frame.write_pod<std::uint8_t>(inline_bytes);
        frame.write_varint(room);
        return run(av::glproto::kCmd_glReadPixels, frame, bytes);
    }

    void set(std::uint32_t command, std::uint64_t first, std::uint64_t second)
    {
        std::uint8_t bytes[frame_bytes];
        WireWriter frame(bytes, sizeof bytes);
        frame.write_varint(first);
        frame.write_varint(second);
        CHECK(run(command, frame, bytes));
    }

    RecordingGl &gl() { return gl_; }
    const std::uint8_t *block() const { return block_; }
    std::size_t         arena_used() const { return arena_.used(); }

private:
    alignas(16) std::uint8_t block_[block_bytes];
    WireArena    arena_;
    RecordingGl  gl_;
    std::uint8_t reply_[reply_bytes];
    std::size_t  answered_;
};

}

TEST(opengl_dispatch, a_read_into_less_room_than_its_pixels_is_refused_before_the_driver)
{ GlSession session;
  CHECK(!session.read(16, 16, rgba, unsigned_byte, 1023u));
  CHECK(!session.read(16, 16, rgba, floating, 1024u));
  CHECK_EQ(session.gl().reads(), 0u);
  CHECK(session.read(16, 16, rgba, unsigned_byte, 1024u));
  CHECK(session.read(16, 16, rgba, floating, 4096u));
  CHECK_EQ(session.gl().reads(), 2u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, the_pack_store_counts_toward_what_a_read_needs)
{ GlSession session;
  session.set(av::glproto::kCmd_glPixelStorei, pack_alignment, 8u);
  CHECK(!session.read(3, 4, rgb, unsigned_byte, 36u));
  CHECK(!session.read(3, 4, rgb, unsigned_byte, 56u));
  CHECK(session.read(3, 4, rgb, unsigned_byte, 57u));
  session.set(av::glproto::kCmd_glPixelStorei, pack_skip_rows, 2u);
  CHECK(!session.read(3, 4, rgb, unsigned_byte, 57u));
  CHECK(session.read(3, 4, rgb, unsigned_byte, 89u));
  CHECK_EQ(session.gl().reads(), 2u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_read_it_cannot_size_is_refused_and_an_empty_one_runs)
{ GlSession session;
  CHECK(!session.read(0x7FFFFFFF, 0x7FFFFFFF, rgba, floating, 64u));
  CHECK(!session.read(4, 4, 0x1A00u, unsigned_byte, 64u));
  CHECK(!session.read(4, 4, rgba, 0x140Au, 1024u));
  CHECK_EQ(session.gl().reads(), 0u);
  CHECK(session.read(0, 4, rgba, unsigned_byte, 0u));
  CHECK_EQ(session.gl().reads(), 1u); }

TEST(opengl_dispatch, a_read_of_a_negative_extent_is_an_invalid_value_the_context_survives)
{ GlSession session;
  CHECK(session.read(-1, 4, rgba, unsigned_byte, 64u));
  CHECK(session.read(4, -1, rgba, unsigned_byte, 64u));
  CHECK_EQ(session.gl().errors(), 2u);
  CHECK_EQ(session.gl().last_error(), invalid_value);
  CHECK_EQ(session.gl().reads(), 0u);
  CHECK(session.read(4, 4, rgba, unsigned_byte, 64u));
  CHECK_EQ(session.gl().reads(), 1u); }

TEST(opengl_dispatch, a_host_without_state_queries_reads_nothing_inline)
{ GlSession session;
  session.gl().forget_state_queries();
  CHECK(!session.read(1, 1, rgba, unsigned_byte, 4u));
  CHECK_EQ(session.gl().reads(), 0u); }

TEST(opengl_dispatch, an_offset_read_needs_a_pack_buffer_bound)
{ GlSession session;
  std::uint8_t bytes[frame_bytes];
  WireWriter frame(bytes, sizeof bytes);
  frame.write_varint(0u);
  frame.write_varint(0u);
  frame.write_varint(4u);
  frame.write_varint(4u);
  frame.write_varint(rgba);
  frame.write_varint(unsigned_byte);
  frame.write_pod<std::uint8_t>(buffer_offset);
  frame.write_varint(0x7F0000001000u);
  CHECK(!session.run(av::glproto::kCmd_glReadPixels, frame, bytes));
  CHECK_EQ(session.gl().reads(), 0u);
  session.set(av::glproto::kCmd_glBindBuffer, pixel_pack_buffer, 5u);
  CHECK(session.run(av::glproto::kCmd_glReadPixels, frame, bytes));
  CHECK_EQ(session.gl().reads(), 1u); }

TEST(opengl_dispatch, a_bounded_read_whose_bound_exceeds_its_room_is_refused)
{ GlSession session;
  struct Case { std::int64_t bound; std::uint64_t room; bool runs; };
  constexpr Case cases[] = {{65, 64u, false}, {-1, 64u, false}, {64, 64u, true}, {0, 0u, true}};
  std::uint32_t ran = 0u;
  for (const Case &item : cases) {
      std::uint8_t bytes[frame_bytes];
      WireWriter frame(bytes, sizeof bytes);
      const std::uint64_t leading[] = {0u, 0u, 4u, 4u, rgba, unsigned_byte};
      for (const std::uint64_t value : leading) frame.write_varint(value);
      frame.write_varint(static_cast<std::uint64_t>(item.bound));
      frame.write_pod<std::uint8_t>(inline_bytes);
      frame.write_varint(item.room);
      CHECK_EQ(session.run(av::glproto::kCmd_glReadnPixels, frame, bytes), item.runs || item.bound < 0);
      if (item.runs) ran++;
  }
  CHECK_EQ(session.gl().errors(), 1u);
  CHECK_EQ(session.gl().last_error(), invalid_value);
  CHECK_EQ(session.gl().reads(), ran);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_texture_read_is_sized_by_the_level_the_driver_reports)
{ GlSession session;
  session.gl().set_level_extent(8, 8, 2);
  const std::uint64_t rooms[] = {511u, 512u};
  for (const std::uint64_t room : rooms) {
      std::uint8_t bytes[frame_bytes];
      WireWriter frame(bytes, sizeof bytes);
      frame.write_varint(0x806Fu);
      frame.write_varint(0u);
      frame.write_varint(rgba);
      frame.write_varint(unsigned_byte);
      frame.write_pod<std::uint8_t>(inline_bytes);
      frame.write_varint(room);
      CHECK_EQ(session.run(av::glproto::kCmd_glGetTexImage, frame, bytes), room == 512u);
  }
  CHECK_EQ(session.gl().reads(), 1u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_compressed_read_into_client_memory_is_sized_by_the_level_image_size)
{ GlSession session;
  session.gl().set_compressed_size(256);
  const std::uint64_t rooms[] = {255u, 256u, 4096u};
  for (const std::uint64_t room : rooms) {
      std::uint8_t bytes[frame_bytes];
      WireWriter frame(bytes, sizeof bytes);
      frame.write_varint(0x0DE1u);
      frame.write_varint(0u);
      frame.write_pod<std::uint8_t>(inline_bytes);
      frame.write_varint(room);
      CHECK_EQ(session.run(av::glproto::kCmd_glGetCompressedTexImage, frame, bytes), room >= 256u);
  }
  CHECK_EQ(session.gl().reads(), 2u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_query_needs_one_value)
{ GlSession session;
  std::uint8_t bytes[frame_bytes];
  const std::uint64_t rooms[] = {3u, 4u};
  for (const std::uint64_t room : rooms) {
      WireWriter frame(bytes, sizeof bytes);
      frame.write_varint(1u);
      frame.write_varint(0x8866u);
      frame.write_pod<std::uint8_t>(inline_bytes);
      frame.write_varint(room);
      CHECK_EQ(session.run(av::glproto::kCmd_glGetQueryObjectiv, frame, bytes), room == 4u);
  }
  CHECK_EQ(session.gl().reads(), 1u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_state_query_with_no_destination_is_answered_into_the_block_and_not_sent)
{ GlSession session;
  std::uint8_t bytes[frame_bytes];
  { WireWriter frame(bytes, sizeof bytes);
    frame.write_varint(pack_alignment);
    frame.write_pod<std::uint8_t>(0u);
    CHECK(session.run(av::glproto::kCmd_glGetIntegerv, frame, bytes)); }
  CHECK_EQ(session.answered(), 0u);
  { WireWriter frame(bytes, sizeof bytes);
    frame.write_varint(pack_alignment);
    frame.write_pod<std::uint8_t>(inline_bytes);
    frame.write_varint(sizeof(GLint));
    CHECK(session.run(av::glproto::kCmd_glGetIntegerv, frame, bytes)); }
  CHECK_EQ(session.answered(), 1u + sizeof(GLint)); }

namespace {

constexpr std::uint64_t unsigned_short = 0x1403u;
constexpr std::uint64_t texture_2d = 0x0DE1u;
constexpr std::uint64_t unpack_alignment = 0x0CF5u;
constexpr std::uint64_t unpack_skip_rows = 0x0CF3u;
constexpr std::uint64_t unpack_compressed_block_size = 0x912Au;
constexpr std::uint64_t pixel_unpack_buffer = 0x88ECu;
constexpr std::uint64_t array_buffer = 0x8892u;
constexpr std::uint64_t element_array_buffer = 0x8893u;
constexpr std::uint64_t texture_border_color = 0x1004u;
constexpr std::uint64_t texture_min_filter = 0x2801u;
constexpr std::uint64_t compressed_texture_formats = 0x86A3u;
constexpr std::uint64_t active_uniform_indices = 0x8A43u;
constexpr std::uint64_t vertex_array = 0x8074u;
constexpr std::uint64_t texture_coord_array = 0x8078u;
constexpr std::uint64_t texture1 = 0x84C1u;
constexpr std::uint64_t map1_vertex_3 = 0x0D97u;
constexpr std::uint64_t map_coefficients = 0x0A00u;
constexpr std::uint64_t triangles = 0x0004u;
constexpr std::uint8_t  absent = 0u;
constexpr std::uint8_t  via_blob = 3u;
constexpr std::size_t   big_frame_bytes = 512u;

class Frame {
public:
    Frame() : bytes_{}, writer_(bytes_, sizeof bytes_) {}

    Frame &varint(std::uint64_t value) { writer_.write_varint(value); return *this; }
    Frame &pod64(std::uint64_t value) { writer_.write_pod<std::uint64_t>(value); return *this; }
    Frame &real(GLfloat value) { writer_.write_pod<GLfloat>(value); return *this; }
    Frame &none() { writer_.write_pod<std::uint8_t>(absent); return *this; }
    Frame &run(std::uint64_t length)
    {
        writer_.write_pod<std::uint8_t>(inline_bytes);
        writer_.write_varint(length);
        for (std::uint64_t i = 0u; i < length; i++) writer_.write_pod<std::uint8_t>(static_cast<std::uint8_t>(i));
        return *this;
    }
    Frame &text(const char *characters, std::size_t length)
    {
        writer_.write_pod<std::uint8_t>(inline_bytes);
        writer_.write_varint(length);
        writer_.write(characters, length);
        return *this;
    }
    Frame &room(std::uint64_t length)
    {
        writer_.write_pod<std::uint8_t>(inline_bytes);
        writer_.write_varint(length);
        return *this;
    }
    Frame &offset(std::uint64_t value)
    {
        writer_.write_pod<std::uint8_t>(buffer_offset);
        writer_.write_varint(value);
        return *this;
    }
    Frame &tag(std::uint8_t value) { writer_.write_pod<std::uint8_t>(value); return *this; }

    const WireWriter &writer() const { return writer_; }
    const std::uint8_t *bytes() const { return bytes_; }

private:
    std::uint8_t bytes_[big_frame_bytes];
    WireWriter   writer_;
};

bool send(GlSession &session, std::uint32_t command, const Frame &frame)
{
    return session.run(command, frame.writer(), frame.bytes());
}

bool send_to(GlSession &session, const av::glproto::RealGl &table, std::uint32_t command, const Frame &frame)
{
    return session.run_on(table, command, frame.writer(), frame.bytes());
}

std::uint32_t driver_buffer_calls = 0u;

void counted_bind(GLenum, GLuint) { driver_buffer_calls++; }
void counted_data(GLenum, GLsizeiptr, const void *, GLenum) { driver_buffer_calls++; }
void counted_storage(GLenum, GLsizeiptr, const void *, GLbitfield) { driver_buffer_calls++; }
void counted_copy(GLenum, GLenum, GLintptr, GLintptr, GLsizeiptr) { driver_buffer_calls++; }

std::uint32_t driver_binary_calls = 0u;

void counted_program_binary(GLuint, GLenum, const void *, GLsizei) { driver_binary_calls++; }
void counted_shader_binary(GLsizei, const GLuint *, GLenum, const void *, GLsizei) { driver_binary_calls++; }
void counted_get_program_binary(GLuint, GLsizei, GLsizei *, GLenum *, void *) { driver_binary_calls++; }
void indexed_boolean(GLenum, GLuint, GLboolean *data) { driver_buffer_calls++; data[0] = 1u; }

constexpr std::uint32_t first_fill = 0xA5A5A5A5u;

void uniform_floats(GLuint, GLint location, GLfloat *params)
{
    const std::uint32_t written = location == 1 ? 16u : (location == 2 ? 0u : 1u);
    for (std::uint32_t at = 0u; at < written; at++) params[at] = static_cast<GLfloat>(at + 1u);
    if (location == 3) std::memcpy(params, &first_fill, sizeof first_fill);
}

void uniform_doubles(GLuint, GLint, GLdouble *params)
{
    for (std::uint32_t at = 0u; at < 9u; at++) params[at] = static_cast<GLdouble>(at) * 0.5;
}

std::uint64_t answered_bytes(const GlSession &session)
{
    WireReader reader(session.reply(), session.answered());
    std::uint64_t bytes = 0u;
    CHECK(reader.read_varint(bytes));
    CHECK_EQ(session.answered() - reader.offset(), bytes);
    return bytes;
}

Frame upload(bool specifies, std::int64_t width, std::int64_t height)
{
    Frame frame;
    frame.varint(texture_2d).varint(0u);
    if (specifies) frame.varint(rgb);
    else frame.varint(0u).varint(0u);
    frame.varint(static_cast<std::uint64_t>(width)).varint(static_cast<std::uint64_t>(height));
    if (specifies) frame.varint(0u);
    frame.varint(rgb).varint(unsigned_byte);
    return frame;
}

}

TEST(opengl_dispatch, a_count_sized_output_gets_room_for_the_count_the_driver_writes)
{ GlSession session;
  CHECK(send(session, av::glproto::kCmd_glGenBuffers, Frame().varint(64u).room(4u)));
  CHECK_EQ(session.answered(), 1u + 4u);
  CHECK(send(session, av::glproto::kCmd_glGenBuffers, Frame().varint(8u).none()));
  CHECK_EQ(session.answered(), 0u);
  CHECK_EQ(session.gl().calls(), 2u);
  CHECK(send(session, av::glproto::kCmd_glGenBuffers, Frame().varint(static_cast<std::uint32_t>(-1)).room(4u)));
  CHECK_EQ(session.answered(), 1u);
  CHECK_EQ(session.gl().errors(), 1u);
  CHECK_EQ(session.gl().last_error(), invalid_value);
  CHECK(!send(session, av::glproto::kCmd_glGenBuffers, Frame().varint(1u << 28).room(4u)));
  CHECK_EQ(session.gl().calls(), 2u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_negative_count_generates_nothing_and_answers_no_bytes)
{ GlSession session;
  CHECK(send(session, av::glproto::kCmd_glGenTextures, Frame().varint(static_cast<std::uint32_t>(-1)).room(4u)));
  CHECK_EQ(session.answered(), 1u);
  CHECK_EQ(session.gl().errors(), 1u);
  CHECK_EQ(session.gl().last_error(), invalid_value);
  CHECK_EQ(session.gl().calls(), 0u);
  CHECK(send(session, av::glproto::kCmd_glGenTextures, Frame().varint(1u).room(4u)));
  CHECK_EQ(session.gl().errors(), 1u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_string_output_gets_its_stated_room_and_is_never_null)
{ GlSession session;
  const std::uint32_t log = av::glproto::kCmd_glGetShaderInfoLog;
  CHECK(send(session, log, Frame().varint(1u).varint(256u).room(4u).room(8u)));
  CHECK(send(session, log, Frame().varint(1u).varint(256u).none().none()));
  CHECK_EQ(session.gl().calls(), 2u);
  CHECK(send(session, log, Frame().varint(1u).varint(static_cast<std::uint32_t>(-1)).none().room(8u)));
  CHECK_EQ(session.gl().errors(), 1u);
  CHECK_EQ(session.gl().last_error(), invalid_value);
  CHECK_EQ(session.gl().calls(), 2u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, an_input_array_shorter_than_its_count_or_null_is_refused)
{ GlSession session;
  const std::uint32_t uniform = av::glproto::kCmd_glUniform4fv;
  struct Case { std::int64_t count; bool present; std::uint64_t bytes; bool runs; };
  constexpr Case cases[] = {{4, true, 64u, true},  {4, true, 63u, false}, {4, false, 0u, false},
                            {-1, true, 64u, false}, {0, false, 0u, true}};
  std::uint32_t ran = 0u;
  for (const Case &item : cases) {
      Frame frame;
      frame.varint(0u).varint(static_cast<std::uint64_t>(static_cast<std::uint32_t>(item.count)));
      if (item.present) frame.run(item.bytes);
      else frame.none();
      CHECK_EQ(send(session, uniform, frame), item.runs || item.count < 0);
      if (item.runs) ran++;
  }
  CHECK_EQ(session.gl().calls(), ran);
  CHECK_EQ(session.gl().errors(), 1u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_parameter_list_is_held_to_what_its_enum_takes)
{ GlSession session;
  const std::uint32_t parameter = av::glproto::kCmd_glTexParameteriv;
  CHECK(!send(session, parameter, Frame().varint(texture_2d).varint(texture_border_color).run(12u)));
  CHECK(!send(session, parameter, Frame().varint(texture_2d).varint(texture_border_color).tag(via_blob).varint(16u).varint(0u)));
  CHECK_EQ(session.gl().calls(), 0u);
  CHECK(send(session, parameter, Frame().varint(texture_2d).varint(texture_border_color).run(16u)));
  CHECK(send(session, parameter, Frame().varint(texture_2d).varint(texture_min_filter).run(4u)));
  CHECK_EQ(session.gl().calls(), 2u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, an_upload_is_held_to_the_unpack_store_and_an_offset_to_a_bound_buffer)
{ GlSession session;
  const std::uint32_t sub = av::glproto::kCmd_glTexSubImage2D;
  session.set(av::glproto::kCmd_glPixelStorei, unpack_alignment, 8u);
  CHECK(!send(session, sub, upload(false, 3, 4).run(56u)));
  CHECK(send(session, sub, upload(false, 3, 4).run(57u)));
  session.set(av::glproto::kCmd_glPixelStorei, unpack_skip_rows, 2u);
  CHECK(!send(session, sub, upload(false, 3, 4).run(57u)));
  CHECK(send(session, sub, upload(false, 3, 4).run(89u)));
  CHECK(!send(session, sub, upload(false, 3, 4).none()));
  CHECK(!send(session, sub, upload(false, 3, 4).offset(0x7F0000001000u)));
  CHECK(send(session, sub, upload(false, -1, 4).run(89u)));
  CHECK_EQ(session.gl().errors(), 1u);
  CHECK_EQ(session.gl().calls(), 2u);
  CHECK(send(session, av::glproto::kCmd_glTexImage2D, upload(true, 3, 4).none()));
  session.set(av::glproto::kCmd_glBindBuffer, pixel_unpack_buffer, 7u);
  CHECK(send(session, sub, upload(false, 3, 4).none()));
  CHECK(send(session, sub, upload(false, 3, 4).offset(64u)));
  CHECK_EQ(session.gl().calls(), 5u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_compressed_upload_is_held_to_its_size_and_its_start)
{ GlSession session;
  const std::uint32_t compressed = av::glproto::kCmd_glCompressedTexImage2D;
  const auto image = [](std::int64_t size) {
      Frame frame;
      frame.varint(texture_2d).varint(0u).varint(0x83F0u).varint(4u).varint(4u).varint(0u)
           .varint(static_cast<std::uint64_t>(static_cast<std::uint32_t>(size)));
      return frame;
  };
  CHECK(!send(session, compressed, image(64).run(63u)));
  CHECK(send(session, compressed, image(-1).run(64u)));
  CHECK_EQ(session.gl().errors(), 1u);
  CHECK(send(session, compressed, image(64).run(64u)));
  CHECK(send(session, compressed, image(64).none()));
  session.set(av::glproto::kCmd_glPixelStorei, unpack_skip_rows, 1u);
  CHECK(send(session, compressed, image(64).run(64u)));
  session.set(av::glproto::kCmd_glPixelStorei, unpack_compressed_block_size, 8u);
  CHECK(!send(session, compressed, image(64).run(64u)));
  CHECK_EQ(session.gl().calls(), 3u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, clear_data_is_one_element_of_its_format_and_never_an_offset)
{ GlSession session;
  const std::uint32_t clear = av::glproto::kCmd_glClearBufferData;
  const auto head = [](std::uint64_t format) {
      Frame frame;
      frame.varint(array_buffer).varint(0x8058u).varint(format).varint(unsigned_byte);
      return frame;
  };
  session.set(av::glproto::kCmd_glBindBuffer, pixel_unpack_buffer, 7u);
  CHECK(!send(session, clear, head(rgba).run(3u)));
  CHECK(!send(session, clear, head(rgba).offset(0u)));
  CHECK(!send(session, clear, head(0x1A00u).run(64u)));
  CHECK_EQ(session.gl().calls(), 0u);
  CHECK(send(session, clear, head(rgba).run(4u)));
  CHECK(send(session, clear, head(rgba).none()));
  CHECK_EQ(session.gl().calls(), 2u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, buffer_data_may_be_null_and_is_otherwise_held_to_its_size)
{ GlSession session;
  const std::uint32_t data = av::glproto::kCmd_glBufferData;
  CHECK(!send(session, data, Frame().varint(array_buffer).varint(16u).run(15u).varint(0x88E4u)));
  CHECK(send(session, data, Frame().varint(array_buffer).varint(16u).run(16u).varint(0x88E4u)));
  CHECK(send(session, data, Frame().varint(array_buffer).varint(1u << 20).none().varint(0x88E4u)));
  CHECK_EQ(session.gl().calls(), 2u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, call_lists_is_held_to_its_count_times_its_type)
{ GlSession session;
  const std::uint32_t lists = av::glproto::kCmd_glCallLists;
  CHECK(!send(session, lists, Frame().varint(4u).varint(unsigned_short).run(7u)));
  CHECK_EQ(session.gl().errors(), 0u);
  CHECK(send(session, lists, Frame().varint(static_cast<std::uint32_t>(-1)).varint(unsigned_short).run(8u)));
  CHECK_EQ(session.gl().errors(), 1u);
  CHECK_EQ(session.gl().last_error(), invalid_value);
  CHECK(send(session, lists, Frame().varint(4u).varint(unsigned_short).run(8u)));
  constexpr std::uint64_t three_bytes = 0x1408u;
  CHECK(!send(session, lists, Frame().varint(4u).varint(three_bytes).run(12u)));
  CHECK(send(session, lists, Frame().varint(4u).varint(three_bytes).run(16u)));
  CHECK(send(session, lists, Frame().varint(4u).varint(0x1400u).run(4u)));
  CHECK(send(session, lists, Frame().varint(4u).varint(0x140Bu).run(8u)));
  CHECK_EQ(session.gl().calls(), 4u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_draw_follows_no_offset_and_reads_no_array_without_a_buffer)
{ GlSession session;
  const Frame elements = Frame().varint(triangles).varint(3u).varint(unsigned_short).pod64(0u);
  const Frame arrays = Frame().varint(triangles).varint(0u).varint(3u);
  const auto pointer = [](std::uint64_t at) {
      return Frame().varint(0u).varint(3u).varint(floating).varint(0u).varint(0u).pod64(at);
  };
  CHECK(!send(session, av::glproto::kCmd_glDrawElements, elements));
  CHECK(!send(session, av::glproto::kCmd_glVertexAttribPointer, pointer(0x7F0000001000u)));
  CHECK(!send(session, av::glproto::kCmd_glDrawArraysIndirect, Frame().varint(triangles).pod64(0u)));
  CHECK_EQ(session.gl().calls(), 0u);
  session.set(av::glproto::kCmd_glBindBuffer, element_array_buffer, 2u);
  CHECK(send(session, av::glproto::kCmd_glDrawElements, elements));
  CHECK(send(session, av::glproto::kCmd_glVertexAttribPointer, pointer(0u)));
  CHECK(send(session, av::glproto::kCmd_glEnableVertexAttribArray, Frame().varint(0u)));
  CHECK(!send(session, av::glproto::kCmd_glDrawArrays, arrays));
  CHECK_EQ(session.gl().calls(), 2u);
  session.set(av::glproto::kCmd_glBindBuffer, array_buffer, 3u);
  CHECK(send(session, av::glproto::kCmd_glVertexAttribPointer, pointer(16u)));
  CHECK(send(session, av::glproto::kCmd_glDrawArrays, arrays));
  const std::uint8_t name[4] = {3u, 0u, 0u, 0u};
  CHECK(!send(session, av::glproto::kCmd_glDeleteBuffers, Frame().varint(1u).run(0u)));
  { Frame frame; frame.varint(1u).tag(inline_bytes).varint(4u);
    for (const std::uint8_t byte : name) frame.tag(byte);
    CHECK(send(session, av::glproto::kCmd_glDeleteBuffers, frame)); }
  CHECK(!send(session, av::glproto::kCmd_glDrawArrays, arrays));
  CHECK(!send(session, av::glproto::kCmd_glDrawElements, elements));
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_mesh_task_draw_reads_its_arguments_only_from_bound_buffers)
{ GlSession session;
  constexpr std::uint64_t draw_indirect_buffer = 0x8F3Fu, parameter_buffer = 0x80EEu;
  const Frame one = Frame().pod64(16u);
  const Frame many = Frame().pod64(16u).varint(2u).varint(8u);
  const Frame counted = Frame().pod64(16u).varint(0u).varint(2u).varint(8u);
  CHECK(send(session, av::glproto::kCmd_glDrawMeshTasksNV, Frame().varint(0u).varint(1u)));
  CHECK(!send(session, av::glproto::kCmd_glDrawMeshTasksIndirectNV, one));
  CHECK(!send(session, av::glproto::kCmd_glMultiDrawMeshTasksIndirectNV, many));
  CHECK(!send(session, av::glproto::kCmd_glMultiDrawMeshTasksIndirectCountNV, counted));
  CHECK_EQ(session.gl().calls(), 1u);
  session.set(av::glproto::kCmd_glBindBuffer, draw_indirect_buffer, 2u);
  CHECK(send(session, av::glproto::kCmd_glDrawMeshTasksIndirectNV, one));
  CHECK(send(session, av::glproto::kCmd_glMultiDrawMeshTasksIndirectNV, many));
  CHECK(!send(session, av::glproto::kCmd_glMultiDrawMeshTasksIndirectCountNV, counted));
  session.set(av::glproto::kCmd_glBindBuffer, parameter_buffer, 3u);
  CHECK(send(session, av::glproto::kCmd_glMultiDrawMeshTasksIndirectCountNV, counted));
  CHECK_EQ(session.gl().calls(), 4u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_draw_reads_no_client_array_on_any_texture_unit)
{ GlSession session;
  const Frame arrays = Frame().varint(triangles).varint(0u).varint(3u);
  CHECK(send(session, av::glproto::kCmd_glDrawArrays, arrays));
  CHECK(send(session, av::glproto::kCmd_glEnableClientState, Frame().varint(vertex_array)));
  CHECK(!send(session, av::glproto::kCmd_glDrawArrays, arrays));
  session.set(av::glproto::kCmd_glBindBuffer, array_buffer, 4u);
  CHECK(send(session, av::glproto::kCmd_glVertexPointer, Frame().varint(3u).varint(floating).varint(0u).pod64(0u)));
  CHECK(send(session, av::glproto::kCmd_glDrawArrays, arrays));
  CHECK(send(session, av::glproto::kCmd_glClientActiveTexture, Frame().varint(texture1)));
  session.set(av::glproto::kCmd_glBindBuffer, array_buffer, 0u);
  CHECK(!send(session, av::glproto::kCmd_glTexCoordPointer, Frame().varint(2u).varint(floating).varint(0u).pod64(8u)));
  CHECK(send(session, av::glproto::kCmd_glEnableClientState, Frame().varint(texture_coord_array)));
  CHECK(!send(session, av::glproto::kCmd_glDrawArrays, arrays));
  CHECK(send(session, av::glproto::kCmd_glDisableClientState, Frame().varint(texture_coord_array)));
  CHECK(send(session, av::glproto::kCmd_glDrawArrays, arrays));
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_core_context_draw_asks_nothing_of_the_fixed_function_arrays)
{ GlSession session;
  const Frame arrays = Frame().varint(triangles).varint(0u).varint(3u);
  CHECK(send(session, av::glproto::kCmd_glDrawArrays, arrays));
  CHECK(session.gl().capability_queries() > 0u);
  session.gl().be_core();
  const std::uint32_t asked = session.gl().capability_queries();
  CHECK(send(session, av::glproto::kCmd_glDrawArrays, arrays));
  CHECK_EQ(session.gl().capability_queries(), asked);
  CHECK(send(session, av::glproto::kCmd_glEnableVertexAttribArray, Frame().varint(0u)));
  CHECK(!send(session, av::glproto::kCmd_glDrawArrays, arrays));
  CHECK_EQ(session.gl().capability_queries(), asked);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_multi_draw_holds_its_lists_to_the_draw_count)
{ GlSession session;
  session.set(av::glproto::kCmd_glBindBuffer, element_array_buffer, 2u);
  const auto draw = [](std::uint64_t drawcount) {
      Frame frame;
      frame.varint(triangles).run(8u).varint(unsigned_short);
      frame.tag(inline_bytes).varint(2u).pod64(0u).pod64(6u);
      frame.varint(drawcount);
      return frame;
  };
  CHECK(!send(session, av::glproto::kCmd_glMultiDrawElements, draw(3u)));
  CHECK(send(session, av::glproto::kCmd_glMultiDrawElements, draw(2u)));
  CHECK_EQ(session.gl().calls(), 1u);
  session.set(av::glproto::kCmd_glBindBuffer, element_array_buffer, 0u);
  CHECK(!send(session, av::glproto::kCmd_glMultiDrawElements, draw(2u)));
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, shader_source_lengths_may_not_reach_past_the_strings_that_crossed)
{ GlSession session;
  const auto source = [](std::uint64_t count, std::int32_t first_length, std::uint64_t lengths_bytes) {
      Frame frame;
      frame.varint(1u).varint(count);
      frame.tag(inline_bytes).varint(2u).varint(3u);
      frame.tag('a').tag('b').tag('c');
      frame.varint(2u).tag('d').tag('e');
      frame.tag(inline_bytes).varint(lengths_bytes);
      const std::int32_t lengths[2] = {first_length, 2};
      for (std::uint64_t i = 0u; i < lengths_bytes; i++)
          frame.tag(static_cast<std::uint8_t>(static_cast<std::uint32_t>(lengths[i / 4u]) >> (8u * (i % 4u))));
      return frame;
  };
  const std::uint32_t shader = av::glproto::kCmd_glShaderSource;
  CHECK(send(session, shader, source(2u, 3, 8u)));
  CHECK(send(session, shader, source(2u, -1, 8u)));
  CHECK(!send(session, shader, source(2u, 4, 8u)));
  CHECK(!send(session, shader, source(3u, 3, 8u)));
  CHECK(!send(session, shader, source(2u, 3, 4u)));
  CHECK_EQ(session.gl().calls(), 2u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, debug_text_is_read_no_further_than_what_crossed)
{ GlSession session;
  const std::uint32_t insert = av::glproto::kCmd_glDebugMessageInsert;
  const auto message = [](std::int32_t length, bool present) {
      Frame frame;
      frame.varint(0x824Au).varint(0x824Cu).varint(1u).varint(0x9146u)
           .varint(static_cast<std::uint64_t>(static_cast<std::uint32_t>(length)));
      if (present) frame.text("hello", 5u);
      else frame.none();
      return frame;
  };
  CHECK(send(session, insert, message(5, true)));
  CHECK(send(session, insert, message(-1, true)));
  CHECK(!send(session, insert, message(6, true)));
  CHECK(!send(session, insert, message(-1, false)));
  CHECK_EQ(session.gl().calls(), 2u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_list_query_gets_room_for_the_whole_list_the_driver_counts)
{ GlSession session;
  CHECK(send(session, av::glproto::kCmd_glGetIntegerv, Frame().varint(compressed_texture_formats).room(4u)));
  CHECK_EQ(session.answered(), 1u + 4u);
  CHECK(send(session, av::glproto::kCmd_glGetActiveUniformBlockiv,
             Frame().varint(1u).varint(0u).varint(active_uniform_indices).room(4u)));
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_map_is_held_to_its_order_and_stride_and_answered_by_its_order)
{ GlSession session;
  const auto map = [](std::uint64_t stride, std::uint64_t order, std::uint64_t bytes) {
      Frame frame;
      frame.varint(map1_vertex_3).real(0.0f).real(1.0f).varint(stride).varint(order).run(bytes);
      return frame;
  };
  const std::uint32_t map1 = av::glproto::kCmd_glMap1f;
  CHECK(!send(session, map1, map(3u, 12u, 143u)));
  CHECK(!send(session, map1, map(5u, 4u, 71u)));
  CHECK(!send(session, map1, map(3u, 0u, 16u)));
  CHECK(send(session, map1, map(5u, 4u, 72u)));
  CHECK(send(session, map1, map(3u, 12u, 144u)));
  CHECK(send(session, av::glproto::kCmd_glGetMapfv, Frame().varint(map1_vertex_3).varint(map_coefficients).room(4u)));
  CHECK_EQ(session.gl().calls(), 3u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, stipple_and_bitmap_are_held_to_their_stores)
{ GlSession session;
  session.set(av::glproto::kCmd_glPixelStorei, pack_alignment, 8u);
  CHECK(send(session, av::glproto::kCmd_glGetPolygonStipple, Frame().room(1u)));
  const auto bitmap = [](std::uint64_t width, std::uint64_t height) {
      Frame frame;
      frame.varint(width).varint(height).real(0.0f).real(0.0f).real(1.0f).real(0.0f);
      return frame;
  };
  const std::uint32_t draw = av::glproto::kCmd_glBitmap;
  CHECK(!send(session, draw, bitmap(9u, 2u).run(5u)));
  CHECK(send(session, draw, bitmap(9u, 2u).run(6u)));
  CHECK(!send(session, draw, bitmap(9u, 2u).none()));
  CHECK(send(session, draw, bitmap(0u, 0u).none()));
  CHECK_EQ(session.gl().calls(), 3u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, selection_and_feedback_buffers_are_refused_whatever_they_carry)
{ GlSession session;
  CHECK(!send(session, av::glproto::kCmd_glSelectBuffer, Frame().varint(4u).room(16u)));
  CHECK(!send(session, av::glproto::kCmd_glFeedbackBuffer, Frame().varint(4u).varint(0x0600u).room(16u)));
  CHECK_EQ(session.gl().calls(), 0u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, only_the_arrays_a_draw_is_checked_for_may_be_enabled)
{ GlSession session;
  constexpr std::uint64_t weight_array = 0x86ADu;
  constexpr std::uint64_t nv_attribute_array = 0x8650u;
  CHECK(!send(session, av::glproto::kCmd_glEnableClientState, Frame().varint(weight_array)));
  CHECK(!send(session, av::glproto::kCmd_glEnableClientState, Frame().varint(nv_attribute_array)));
  CHECK_EQ(session.gl().calls(), 0u);
  CHECK(send(session, av::glproto::kCmd_glEnableClientState, Frame().varint(texture_coord_array)));
  CHECK(send(session, av::glproto::kCmd_glDisableClientState, Frame().varint(weight_array)));
  CHECK_EQ(session.gl().calls(), 2u); }

TEST(opengl_dispatch, no_command_that_carries_a_raw_gpu_address_is_known_or_reaches_the_driver)
{ GlSession session;
  constexpr std::uint32_t first_raw_address = 0x00030433u, last_raw_address = 0x0003044cu;
  const std::uint32_t uniform_query = av::glproto::kCmd_glGetUniformui64vNV;
  for (std::uint32_t command = first_raw_address; command <= last_raw_address; command++) {
      if (command == uniform_query) continue;
      CHECK(!av::glproto::knows_command(command));
      CHECK(!send(session, command, Frame().varint(0x8F1Eu).varint(0u).pod64(0xDEAD00000000u).pod64(1u << 30)));
  }
  CHECK_EQ(session.gl().calls(), 0u);
  CHECK(av::glproto::knows_command(uniform_query)); }

TEST(opengl_dispatch, the_unified_memory_arrays_cannot_be_enabled_so_no_fetch_follows_an_address)
{ GlSession session;
  const std::uint64_t unified[] = {0x8F1Eu, 0x8F1Fu, 0x8F40u, 0x936Eu};
  for (const std::uint64_t array : unified) {
      CHECK(!send(session, av::glproto::kCmd_glEnableClientState, Frame().varint(array)));
      CHECK(!send(session, av::glproto::kCmd_glEnableVertexArrayEXT, Frame().varint(0u).varint(array)));
  }
  CHECK_EQ(session.gl().calls(), 0u); }

TEST(opengl_dispatch, no_native_program_or_shader_binary_reaches_the_driver_and_spir_v_does)
{ GlSession session;
  av::glproto::RealGl table = session.gl().table();
  table.glProgramBinary = counted_program_binary;
  table.glShaderBinary = counted_shader_binary;
  table.glGetProgramBinary = counted_get_program_binary;
  driver_binary_calls = 0u;
  constexpr std::uint64_t native_format = 0x8E21u;
  constexpr std::uint64_t spir_v = 0x9551u;
  constexpr std::uint32_t invalid_operation = 0x0502u;
  CHECK(send_to(session, table, av::glproto::kCmd_glProgramBinary,
                Frame().varint(1u).varint(native_format).run(64u).varint(64u)));
  CHECK_EQ(session.gl().errors(), 1u);
  CHECK_EQ(session.gl().last_error(), invalid_enum);
  CHECK(send_to(session, table, av::glproto::kCmd_glShaderBinary,
                Frame().varint(1u).run(4u).varint(native_format).run(64u).varint(64u)));
  CHECK_EQ(session.gl().errors(), 2u);
  CHECK_EQ(session.gl().last_error(), invalid_enum);
  CHECK(send_to(session, table, av::glproto::kCmd_glGetProgramBinary,
                Frame().varint(1u).varint(64u).room(4u).room(4u).room(64u)));
  CHECK_EQ(session.gl().errors(), 3u);
  CHECK_EQ(session.gl().last_error(), invalid_operation);
  CHECK_EQ(session.answered(), 3u);
  CHECK_EQ(driver_binary_calls, 0u);
  CHECK(send_to(session, table, av::glproto::kCmd_glShaderBinary,
                Frame().varint(1u).run(4u).varint(spir_v).run(64u).varint(64u)));
  CHECK_EQ(driver_binary_calls, 1u);
  CHECK_EQ(session.gl().errors(), 3u); }

TEST(opengl_dispatch, a_refused_output_answers_zero_bytes_whatever_room_the_guest_claims)
{ GlSession session;
  const std::uint64_t huge = std::uint64_t{1} << 30;
  CHECK(send(session, av::glproto::kCmd_glGenBuffers, Frame().varint(static_cast<std::uint32_t>(-1)).room(huge)));
  CHECK_EQ(session.answered(), 1u);
  CHECK_EQ(session.gl().errors(), 1u);
  CHECK_EQ(session.gl().last_error(), invalid_value);
  CHECK_EQ(session.gl().calls(), 0u);
  CHECK(send(session, av::glproto::kCmd_glGenTextures, Frame().varint(static_cast<std::uint32_t>(-1)).room(huge)));
  CHECK_EQ(session.answered(), 1u);
  CHECK_EQ(session.gl().errors(), 2u);
  CHECK_EQ(session.gl().strays(), 0u); }

TEST(opengl_dispatch, a_target_no_buffer_is_bound_to_never_reaches_the_driver_and_is_an_invalid_enum)
{ GlSession session;
  av::glproto::RealGl table = session.gl().table();
  table.glBindBuffer = counted_bind;
  table.glBufferData = counted_data;
  table.glBufferStorage = counted_storage;
  table.glCopyBufferSubData = counted_copy;
  driver_buffer_calls = 0u;
  constexpr std::uint64_t pinned_memory = 0x9160u;
  CHECK(send_to(session, table, av::glproto::kCmd_glBindBuffer, Frame().varint(pinned_memory).varint(3u)));
  CHECK(send_to(session, table, av::glproto::kCmd_glBufferData,
                Frame().varint(pinned_memory).varint(64u).run(64u).varint(0x88E4u)));
  CHECK(send_to(session, table, av::glproto::kCmd_glBufferStorage,
                Frame().varint(pinned_memory).varint(64u).run(64u).varint(0u)));
  CHECK(send_to(session, table, av::glproto::kCmd_glCopyBufferSubData,
                Frame().varint(array_buffer).varint(pinned_memory).varint(0u).varint(0u).varint(4u)));
  CHECK_EQ(driver_buffer_calls, 0u);
  CHECK_EQ(session.gl().errors(), 4u);
  CHECK_EQ(session.gl().last_error(), invalid_enum);
  const std::uint64_t targets[] = {0x80EEu, 0x8892u, 0x8893u, 0x88EBu, 0x88ECu, 0x8A11u, 0x8C2Au, 0x8C8Eu,
                                   0x8F36u, 0x8F37u, 0x8F3Fu, 0x90D2u, 0x90EEu, 0x9192u, 0x92C0u};
  for (const std::uint64_t target : targets)
      CHECK(send_to(session, table, av::glproto::kCmd_glBindBuffer, Frame().varint(target).varint(0u)));
  CHECK(send_to(session, table, av::glproto::kCmd_glBufferData,
                Frame().varint(0x8C2Au).varint(64u).none().varint(0x88E4u)));
  CHECK_EQ(driver_buffer_calls, 16u);
  CHECK_EQ(session.gl().errors(), 4u); }

TEST(opengl_dispatch, an_indexed_boolean_query_s_target_is_any_state_and_reaches_the_driver)
{ GlSession session;
  av::glproto::RealGl table = session.gl().table();
  table.glGetBooleani_v = indexed_boolean;
  driver_buffer_calls = 0u;
  constexpr std::uint64_t color_writemask = 0x0C23u;
  CHECK(send_to(session, table, av::glproto::kCmd_glGetBooleani_v, Frame().varint(color_writemask).varint(0u).room(4u)));
  CHECK_EQ(driver_buffer_calls, 1u);
  CHECK_EQ(session.gl().errors(), 0u); }

TEST(opengl_dispatch, a_uniform_query_answers_with_the_values_the_driver_wrote_and_no_more_than_was_asked)
{ GlSession session;
  av::glproto::RealGl table = session.gl().table();
  table.glGetUniformfv = uniform_floats;
  table.glGetUniformdv = uniform_doubles;
  const std::uint32_t floats = av::glproto::kCmd_glGetUniformfv;
  CHECK(send_to(session, table, floats, Frame().varint(5u).varint(0u).room(64u)));
  CHECK_EQ(answered_bytes(session), sizeof(GLfloat));
  GLfloat first = 0.0f;
  std::memcpy(&first, session.reply() + 1u, sizeof first);
  CHECK(first == 1.0f);
  CHECK(send_to(session, table, floats, Frame().varint(5u).varint(1u).room(64u)));
  CHECK_EQ(answered_bytes(session), 16u * sizeof(GLfloat));
  CHECK(send_to(session, table, floats, Frame().varint(5u).varint(2u).room(64u)));
  CHECK_EQ(answered_bytes(session), 0u);
  CHECK(send_to(session, table, floats, Frame().varint(5u).varint(3u).room(64u)));
  CHECK_EQ(answered_bytes(session), sizeof(GLfloat));
  CHECK(send_to(session, table, floats, Frame().varint(5u).varint(1u).room(8u)));
  CHECK_EQ(answered_bytes(session), 8u);
  CHECK(send_to(session, table, floats, Frame().varint(5u).varint(1u).room(0u)));
  CHECK_EQ(answered_bytes(session), 0u);
  CHECK(send_to(session, table, av::glproto::kCmd_glGetUniformdv, Frame().varint(5u).varint(4u).room(128u)));
  CHECK_EQ(answered_bytes(session), 9u * sizeof(GLdouble));
  CHECK_EQ(session.gl().strays(), 0u); }

namespace {

alignas(8) std::uint8_t guest_memory[8192];
constexpr std::uint64_t names_at = 4096u;
constexpr std::uint32_t name_count = 1024u;
constexpr std::uint32_t raised_length = 0x100000u;
constexpr std::uint32_t swapped_name = 0xBADu;

bool in_guest_memory(const void *pointer)
{
    const auto *byte = static_cast<const std::uint8_t *>(pointer);
    return byte >= guest_memory && byte < guest_memory + sizeof guest_memory;
}

void put_word(std::uint64_t at, std::uint32_t value) { std::memcpy(guest_memory + at, &value, sizeof value); }

struct LeaseReaders {
    GLint  source_length = 0;
    GLuint hooked_last = 0u, deleted_last = 0u;
    bool   lengths_shared = true, names_shared = true, data_shared = false;
};

LeaseReaders lease_readers;

void racing_shader_source(GLuint, GLsizei, const GLchar *const *, const GLint *length)
{
    put_word(0u, raised_length);
    lease_readers.source_length = length[0];
    lease_readers.lengths_shared = in_guest_memory(length);
}

bool racing_texture_hook(void *, GLsizei count, const GLuint *textures)
{
    lease_readers.hooked_last = textures[count - 1];
    for (std::uint32_t at = 0u; at < name_count; at++) put_word(names_at + 4u * at, swapped_name);
    return true;
}

void racing_delete_textures(GLsizei count, const GLuint *textures)
{
    lease_readers.deleted_last = textures[count - 1];
    lease_readers.names_shared = in_guest_memory(textures);
}

void stored_sub_data(GLuint, GLintptr, GLsizeiptr, const void *data) { lease_readers.data_shared = in_guest_memory(data); }

}

TEST(opengl_dispatch, a_leased_input_array_is_read_once_so_its_checks_hooks_and_driver_see_the_same_values)
{ GlSession      session;
  av::GuestBytes guest;
  CHECK_STATUS(guest.bind(0u, guest_memory, sizeof guest_memory), av::Status::ok);
  av::glproto::RealGl table = session.gl().table();
  table.av_guest = &guest;
  table.glShaderSource = racing_shader_source;
  table.glDeleteTextures = racing_delete_textures;
  table.av_hook_glDeleteTextures = racing_texture_hook;
  table.glNamedBufferSubData = stored_sub_data;
  lease_readers = LeaseReaders{};
  put_word(0u, 3u);
  put_word(4u, 2u);
  Frame source;
  source.varint(1u).varint(2u).tag(inline_bytes).varint(2u).varint(3u).tag('a').tag('b').tag('c');
  source.varint(2u).tag('d').tag('e').tag(via_blob).varint(8u).varint(0u);
  CHECK(send_to(session, table, av::glproto::kCmd_glShaderSource, source));
  CHECK_EQ(lease_readers.source_length, 3);
  CHECK(!lease_readers.lengths_shared);
  for (std::uint32_t at = 0u; at < name_count; at++) put_word(names_at + 4u * at, 100u + at);
  CHECK(send_to(session, table, av::glproto::kCmd_glDeleteTextures,
                Frame().varint(name_count).tag(via_blob).varint(4u * name_count).varint(names_at)));
  CHECK_EQ(lease_readers.hooked_last, 100u + name_count - 1u);
  CHECK_EQ(lease_readers.deleted_last, 100u + name_count - 1u);
  CHECK(!lease_readers.names_shared);
  CHECK(send_to(session, table, av::glproto::kCmd_glNamedBufferSubData,
                Frame().varint(1u).varint(0u).varint(64u).tag(via_blob).varint(64u).varint(names_at)));
  CHECK(lease_readers.data_shared);
  CHECK(!send_to(session, table, av::glproto::kCmd_glDeleteTextures,
                 Frame().varint(name_count).tag(via_blob).varint(4u * name_count).varint(sizeof guest_memory))); }

namespace {

constexpr std::uint64_t rgba8 = 0x8058u;
constexpr std::uint64_t internalformat_preferred = 0x8270u;
constexpr std::uint64_t samples = 0x80A9u;
constexpr std::uint64_t uniform_block = 0x92E2u;
constexpr GLenum        num_active_variables = 0x9304u;
constexpr GLenum        active_variables = 0x9305u;
constexpr GLint         block_members = 1000;
constexpr GLsizei       mesa_internalformat_values = 16;

struct RoomDriver {
    const GlSession *session = nullptr;
    GLsizei          bound = -1;
    std::uint32_t    calls = 0u;
    bool             held = false;
};

RoomDriver room_driver;

bool in_given_room(const void *start, std::size_t bytes)
{
    const std::uint8_t *first = room_driver.session->block();
    const auto         *byte = static_cast<const std::uint8_t *>(start);
    return byte >= first && byte + bytes <= first + room_driver.session->arena_used();
}

// Mesa's glGetInternalformativ reads and writes min(bufSize, 16) values whatever the query answers.
void mesa_internalformat(GLenum, GLenum, GLenum, GLsizei count, GLint *params)
{
    room_driver.calls++;
    room_driver.bound = count;
    const GLsizei copied = count < mesa_internalformat_values ? count : mesa_internalformat_values;
    room_driver.held = in_given_room(params, sizeof(GLint) * static_cast<std::size_t>(copied));
    for (GLsizei at = 0; at < copied; at++) params[at] = at + 1;
}

// A listing property writes every entry of its list from its own slot, whatever count says.
void listing_resources(GLuint, GLenum, GLuint, GLsizei prop_count, const GLenum *props, GLsizei count, GLsizei *,
                       GLint *params)
{
    room_driver.calls++;
    room_driver.bound = count;
    std::size_t reach = 0u;
    for (GLsizei at = 0; at < prop_count && at < count; at++) {
        const GLint written = props[at] == active_variables ? block_members : 1;
        for (GLint entry = 0; entry < written; entry++)
            params[at + entry] = props[at] == num_active_variables ? block_members : entry;
        const std::size_t end = static_cast<std::size_t>(at) + static_cast<std::size_t>(written);
        if (end > reach) reach = end;
    }
    room_driver.held = in_given_room(params, sizeof(GLint) * reach);
}

Frame internalformat_query(std::uint64_t pname, std::uint64_t count, std::uint64_t room)
{
    return Frame().varint(texture_2d).varint(rgba8).varint(pname).varint(count).room(room);
}

Frame resource_query(GLenum prop, std::uint64_t count, std::uint64_t room)
{
    Frame frame;
    frame.varint(1u).varint(uniform_block).varint(0u).varint(1u).tag(inline_bytes).varint(sizeof prop);
    for (std::uint32_t at = 0u; at < sizeof prop; at++) frame.tag(static_cast<std::uint8_t>(prop >> (8u * at)));
    frame.varint(count).none().room(room);
    return frame;
}

}

TEST(opengl_dispatch, the_room_an_output_is_given_is_the_room_the_driver_is_told_and_a_listing_property_gets_its_list)
{ GlSession session;
  av::glproto::RealGl table = session.gl().table();
  table.glGetInternalformativ = mesa_internalformat;
  table.glGetProgramResourceiv = listing_resources;
  room_driver = RoomDriver{};
  room_driver.session = &session;
  CHECK(send_to(session, table, av::glproto::kCmd_glGetInternalformativ,
                internalformat_query(internalformat_preferred, 16u, 4u)));
  CHECK_EQ(room_driver.bound, 1);
  CHECK(room_driver.held);
  CHECK_EQ(session.answered(), 1u + 4u);
  CHECK(send_to(session, table, av::glproto::kCmd_glGetInternalformativ, internalformat_query(samples, 16u, 64u)));
  CHECK_EQ(room_driver.bound, 16);
  CHECK(room_driver.held);
  CHECK(send_to(session, table, av::glproto::kCmd_glGetInternalformativ,
                internalformat_query(internalformat_preferred, 0u, 0u)));
  CHECK_EQ(room_driver.bound, 0);
  room_driver.calls = 0u;
  CHECK(send_to(session, table, av::glproto::kCmd_glGetProgramResourceiv, resource_query(active_variables, 1u, 0u)));
  CHECK(room_driver.held);
  CHECK_EQ(room_driver.calls, 2u);
  CHECK_EQ(room_driver.bound, 1);
  room_driver.calls = 0u;
  CHECK(send_to(session, table, av::glproto::kCmd_glGetProgramResourceiv, resource_query(num_active_variables, 4u, 4u)));
  CHECK(room_driver.held);
  CHECK_EQ(room_driver.calls, 1u);
  CHECK_EQ(room_driver.bound, 1); }

namespace {

constexpr GLuint executor_buffer = 40u;
constexpr GLuint guest_buffer = 41u;
constexpr std::uint32_t refused_operation = 0x0502u;
std::uint32_t reserved_asked = 0u;

bool executor_made(void *user, GLuint name)
{
    reserved_asked++;
    return user == &reserved_asked && name == executor_buffer;
}

GLboolean answered_is_buffer(GLuint) { driver_buffer_calls++; return 1u; }
void counted_vertex_buffers(GLuint, GLsizei, const GLuint *, const GLintptr *, const GLsizei *) { driver_buffer_calls++; }
void counted_vertex_array_buffer(GLuint, GLuint, GLuint, GLintptr, GLsizei) { driver_buffer_calls++; }
void counted_delete_buffers(GLsizei, const GLuint *) { driver_buffer_calls++; }

Frame vertex_buffers(GLuint second)
{
    Frame frame;
    frame.varint(0u).varint(2u).tag(inline_bytes).varint(8u);
    const GLuint names[] = {guest_buffer, second};
    for (const GLuint name : names)
        for (std::uint32_t at = 0u; at < sizeof name; at++) frame.tag(static_cast<std::uint8_t>(name >> (8u * at)));
    frame.tag(inline_bytes).varint(16u).pod64(0u).pod64(0u);
    frame.tag(inline_bytes).varint(8u).tag(16u).tag(0u).tag(0u).tag(0u).tag(16u).tag(0u).tag(0u).tag(0u);
    return frame;
}

}

TEST(opengl_dispatch, no_guest_command_reaches_a_buffer_the_executor_made_and_asking_about_one_answers_no)
{ GlSession session;
  av::glproto::RealGl table = session.gl().table();
  table.glBindBuffer = counted_bind;
  table.glIsBuffer = answered_is_buffer;
  table.glBindVertexBuffers = counted_vertex_buffers;
  table.glVertexArrayVertexBuffer = counted_vertex_array_buffer;
  table.glDeleteBuffers = counted_delete_buffers;
  table.av_buffer_reserved = executor_made;
  table.av_buffer_user = &reserved_asked;
  driver_buffer_calls = 0u;
  CHECK(send_to(session, table, av::glproto::kCmd_glBindBuffer, Frame().varint(array_buffer).varint(executor_buffer)));
  CHECK_EQ(driver_buffer_calls, 0u);
  CHECK_EQ(session.gl().errors(), 1u);
  CHECK_EQ(session.gl().last_error(), refused_operation);
  CHECK(send_to(session, table, av::glproto::kCmd_glBindBuffer, Frame().varint(array_buffer).varint(guest_buffer)));
  CHECK_EQ(driver_buffer_calls, 1u);
  CHECK(send_to(session, table, av::glproto::kCmd_glIsBuffer, Frame().varint(executor_buffer)));
  CHECK_EQ(session.answered(), 1u);
  CHECK_EQ(session.reply()[0], 0u);
  CHECK_EQ(driver_buffer_calls, 1u);
  CHECK(send_to(session, table, av::glproto::kCmd_glIsBuffer, Frame().varint(guest_buffer)));
  CHECK_EQ(session.reply()[0], 1u);
  CHECK_EQ(driver_buffer_calls, 2u);
  CHECK(send_to(session, table, av::glproto::kCmd_glBindVertexBuffers, vertex_buffers(executor_buffer)));
  CHECK_EQ(driver_buffer_calls, 2u);
  CHECK(send_to(session, table, av::glproto::kCmd_glBindVertexBuffers, vertex_buffers(guest_buffer)));
  CHECK_EQ(driver_buffer_calls, 3u);
  CHECK(send_to(session, table, av::glproto::kCmd_glVertexArrayVertexBuffer,
                Frame().varint(1u).varint(0u).varint(executor_buffer).varint(0u).varint(16u)));
  CHECK_EQ(driver_buffer_calls, 3u);
  CHECK_EQ(session.gl().errors(), 3u);
  const GLuint both[] = {executor_buffer, guest_buffer};
  Frame deleting;
  deleting.varint(2u).tag(inline_bytes).varint(sizeof both);
  for (const GLuint name : both)
      for (std::uint32_t at = 0u; at < sizeof name; at++) deleting.tag(static_cast<std::uint8_t>(name >> (8u * at)));
  CHECK(send_to(session, table, av::glproto::kCmd_glDeleteBuffers, deleting));
  CHECK_EQ(driver_buffer_calls, 4u);
  CHECK_EQ(session.gl().errors(), 3u); }

namespace {

std::uint32_t vram_asked = ~0u;
std::uint64_t vram_width = 0u;
std::uint32_t copied_images = 0u;

bool refusing_vram(void *, std::uint32_t command, const std::uint64_t *args)
{
    vram_asked = command;
    vram_width = args[av::glproto::kVramLayouts[command].at[av::glproto::kVramWidth]];
    return false;
}

void counted_copy_image(GLenum, GLint, GLenum, GLint, GLint, GLsizei, GLsizei, GLint) { copied_images++; }

Frame copy_image(std::uint64_t edge)
{
    return Frame().varint(texture_2d).varint(0u).varint(0x8814u).varint(0u).varint(0u).varint(edge).varint(edge).varint(0u);
}

}

TEST(opengl_dispatch, a_level_copied_from_the_framebuffer_is_put_to_the_vram_guard_before_the_driver)
{ GlSession session;
  av::glproto::RealGl table = session.gl().table();
  table.av_vram_hook = refusing_vram;
  table.glCopyTexImage2D = counted_copy_image;
  copied_images = 0u;
  CHECK(send_to(session, table, av::glproto::kCmd_glCopyTexImage2D, copy_image(16384u)));
  CHECK_EQ(vram_asked, av::glproto::kVram_glCopyTexImage2D);
  CHECK_EQ(vram_width, 16384u);
  CHECK_EQ(copied_images, 0u);
  table.av_vram_hook = nullptr;
  CHECK(send_to(session, table, av::glproto::kCmd_glCopyTexImage2D, copy_image(64u)));
  CHECK_EQ(copied_images, 1u); }

namespace {

std::uint32_t buffer_data_calls = 0u;
std::uint32_t settled_after = ~0u;

bool admitting_vram(void *, std::uint32_t, const std::uint64_t *) { return true; }

bool refusing_any_vram(void *, std::uint32_t, const std::uint64_t *) { return false; }

void settling_vram(void *) { settled_after = buffer_data_calls; }

void counted_buffer_data(GLenum, GLsizeiptr, const void *, GLenum) { buffer_data_calls++; }

Frame buffer_data(std::uint64_t size)
{
    return Frame().varint(array_buffer).varint(size).none().varint(0x88E4u);
}

}

TEST(opengl_dispatch, a_charged_command_is_settled_once_the_driver_has_run_it_and_never_when_refused_before_it)
{ GlSession session;
  av::glproto::RealGl table = session.gl().table();
  table.av_vram_hook = admitting_vram;
  table.av_vram_settle = settling_vram;
  table.glBufferData = counted_buffer_data;
  buffer_data_calls = 0u;
  settled_after = ~0u;
  CHECK(send_to(session, table, av::glproto::kCmd_glBufferData, buffer_data(64u)));
  CHECK_EQ(buffer_data_calls, 1u);
  CHECK_EQ(settled_after, 1u);
  table.av_vram_hook = refusing_any_vram;
  settled_after = ~0u;
  CHECK(send_to(session, table, av::glproto::kCmd_glBufferData, buffer_data(64u)));
  CHECK_EQ(buffer_data_calls, 1u);
  CHECK_EQ(settled_after, ~0u); }

namespace {

GLuint64 waited_for = 0u;

GLenum timed_wait(GLsync, GLbitfield, GLuint64 timeout)
{
    waited_for = timeout;
    return 0x911Bu;
}

Frame client_wait(std::uint64_t timeout)
{
    return Frame().pod64(5u).varint(1u).varint(timeout);
}

}

TEST(opengl_dispatch, a_guest_client_wait_holds_the_driver_no_longer_than_the_server_allows)
{ GlSession session;
  av::glproto::RealGl table = session.gl().table();
  table.glClientWaitSync = timed_wait;
  CHECK_EQ(table.av_longest_wait, ~std::uint64_t{0});
  table.av_longest_wait = 500000000u;
  CHECK(send_to(session, table, av::glproto::kCmd_glClientWaitSync, client_wait(~std::uint64_t{0})));
  CHECK_EQ(waited_for, 500000000u);
  CHECK(send_to(session, table, av::glproto::kCmd_glClientWaitSync, client_wait(500000001u)));
  CHECK_EQ(waited_for, 500000000u);
  CHECK(send_to(session, table, av::glproto::kCmd_glClientWaitSync, client_wait(500000000u)));
  CHECK_EQ(waited_for, 500000000u);
  CHECK(send_to(session, table, av::glproto::kCmd_glClientWaitSync, client_wait(1000u)));
  CHECK_EQ(waited_for, 1000u);
  CHECK(send_to(session, table, av::glproto::kCmd_glClientWaitSync, client_wait(0u)));
  CHECK_EQ(waited_for, 0u); }
