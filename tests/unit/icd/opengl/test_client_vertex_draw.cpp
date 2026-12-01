#include "core/support/status.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/gl_context_rig.hpp"
#include "icd/opengl/client_vertex_draw.hpp"
#include "icd/opengl/client_vertex_state.hpp"
#include "icd/opengl/guest_gl_context.hpp"
#include "proto/submission/command_header.hpp"
#include "proto/wire/wire_reader.hpp"

#include "gl_protocol_ids.h"

#include <cstdint>

using av::GlContextOptions;
using av::GlContextRig;
using av::Status;
using av::glicd::ClientVertexDraw;
using av::glicd::ClientVertexState;
using av::glicd::GuestGlContext;
namespace ids = av::glproto;

namespace {

constexpr std::uint32_t gl_float = 0x1406u, gl_unsigned_byte = 0x1401u, texture0 = 0x84C0u;
constexpr std::uint32_t gl_vertex_array = 0x8074u;
constexpr std::uint32_t gl_v2f = 0x2A20u, gl_c4ub_v2f = 0x2A22u;
constexpr std::uint64_t vertex_bit = std::uint64_t{1} << ClientVertexState::vertex_slot;
constexpr std::uint64_t color_bit = std::uint64_t{1} << ClientVertexState::color_slot;

class Drawn {
public:
    Drawn()
    {
        rig_.host().gl_made("host gpu", "4.6.0 host");
        CHECK_STATUS(context_.make(), Status::ok);
        commands_ = sent_total();
    }

    ClientVertexDraw draw()
    {
        return ClientVertexDraw(*context_.wire(), context_.vertex(), context_.arrays(), context_.shadows());
    }
    GuestGlContext    &context() { return context_; }
    ClientVertexState &vertex() { return context_.vertex(); }
    av::ScriptedHost  &host() { return rig_.host(); }

    std::uint32_t sent() { return sent_total() - commands_; }
    std::uint32_t sent_id(std::uint32_t index) { return rig_.kmt().command_id(absolute(index)); }
    std::uint64_t argument(std::uint32_t index, std::uint32_t nth)
    {
        av::WireReader reader(rig_.kmt().command_bytes(absolute(index)) + av::CommandHeader::encoded_size,
                              av::MockKmt::journal_bytes - av::CommandHeader::encoded_size);
        std::uint64_t  value = 0u;
        for (std::uint32_t at = 0u; at <= nth; at++) CHECK(reader.read_varint(value));
        return value;
    }
    void answer_scratch(std::uint32_t name)
    {
        rig_.host().gl_bytes(reinterpret_cast<const std::uint8_t *>(&name), sizeof name);
    }

private:
    std::uint32_t sent_total()
    {
        context_.flush();
        std::uint32_t count = 0u;
        for (std::uint32_t at = 0u; at < rig_.kmt().commands(); at++)
            count += rig_.kmt().command_id(at) == av::CommandHeader::channel_stats_id ? 0u : 1u;
        return count;
    }
    std::uint32_t absolute(std::uint32_t index)
    {
        context_.flush();
        std::uint32_t seen = 0u;
        for (std::uint32_t at = 0u; at < rig_.kmt().commands(); at++) {
            if (rig_.kmt().command_id(at) == av::CommandHeader::channel_stats_id) continue;
            if (seen++ == commands_ + index) return at;
        }
        return rig_.kmt().commands();
    }

    GlContextRig   rig_;
    GuestGlContext context_{rig_.connection(), rig_.platform(), rig_.send_lock(), rig_.groups(), rig_.lines(),
                            rig_.extensions(), rig_.handles(), 1, GlContextOptions()};
    std::uint32_t  commands_ = 0u;
};

}

TEST(client_vertex_draw, the_client_texture_unit_is_kept_and_sent_only_when_the_host_is_on_another)
{ Drawn drawn;
  ClientVertexDraw draw = drawn.draw();
  CHECK_EQ(draw.active_texture(texture0 + 2u), 0u);
  CHECK_EQ(drawn.vertex().texcoord_unit(), 2u);
  CHECK_EQ(drawn.sent(), 1u);
  CHECK_EQ(drawn.sent_id(0u), ids::kCmd_glClientActiveTexture);
  CHECK_EQ(drawn.argument(0u, 0u), texture0 + 2u);
  CHECK_EQ(draw.active_texture(texture0 + 2u), 0u);
  CHECK_EQ(drawn.sent(), 1u);
  CHECK_EQ(draw.active_texture(0x1234u), ClientVertexDraw::gl_invalid_enum);
  CHECK_EQ(drawn.vertex().texcoord_unit(), 2u);
  CHECK_EQ(drawn.sent(), 1u);
  CHECK(draw.invariants_hold()); }

TEST(client_vertex_draw, interleaved_arrays_point_and_enable_the_formats_arrays_and_disable_the_rest)
{ Drawn drawn;
  ClientVertexDraw draw = drawn.draw();
  const std::uint8_t data[64] = {};
  CHECK_EQ(draw.interleaved(gl_c4ub_v2f, 0, data), 0u);
  CHECK_EQ(drawn.vertex().client_slots(), vertex_bit | color_bit);
  const ClientVertexState::Slot &color = drawn.vertex().slot(ClientVertexState::color_slot);
  CHECK_EQ(color.size_, 4);
  CHECK_EQ(color.type_, gl_unsigned_byte);
  CHECK_EQ(color.stride_, 12);
  const ClientVertexState::Slot &vertex = drawn.vertex().slot(ClientVertexState::vertex_slot);
  CHECK_EQ(vertex.pointer_, reinterpret_cast<std::uintptr_t>(data) + 4u);
  CHECK_EQ(vertex.size_, 2);
  CHECK_EQ(vertex.stride_, 12);
  CHECK_EQ(draw.interleaved(gl_v2f, 32, data), 0u);
  CHECK_EQ(drawn.vertex().client_slots(), vertex_bit);
  CHECK_EQ(drawn.vertex().slot(ClientVertexState::vertex_slot).stride_, 32);
  CHECK_EQ(drawn.sent(), 0u);
  CHECK_EQ(draw.interleaved(gl_v2f, -1, data), ClientVertexDraw::gl_invalid_value);
  CHECK_EQ(draw.interleaved(0x1234u, 0, data), ClientVertexDraw::gl_invalid_enum);
  CHECK_EQ(drawn.vertex().client_slots(), vertex_bit);
  CHECK_EQ(drawn.vertex().slot(ClientVertexState::vertex_slot).stride_, 32); }

TEST(client_vertex_draw, immediate_mode_turns_off_on_the_host_every_client_array_a_draw_turned_on)
{ Drawn drawn;
  ClientVertexDraw draw = drawn.draw();
  const float positions[8] = {};
  draw.pointer(ClientVertexState::vertex_slot, 2, gl_float, false, 0, positions);
  draw.enable(ClientVertexState::vertex_slot, true);
  draw.begin_immediate();
  CHECK_EQ(drawn.sent(), 0u);
  drawn.answer_scratch(7u);
  CHECK_EQ(draw.arrays(0, 4), 0u);
  draw.finish();
  CHECK_EQ(drawn.vertex().host_slots(), vertex_bit);
  const std::uint32_t before = drawn.sent();
  draw.begin_immediate();
  CHECK_EQ(drawn.sent() - before, 1u);
  CHECK_EQ(drawn.sent_id(before), ids::kCmd_glDisableClientState);
  CHECK_EQ(drawn.argument(before, 0u), gl_vertex_array);
  CHECK_EQ(drawn.vertex().host_slots(), 0u);
  CHECK_EQ(drawn.vertex().client_slots(), vertex_bit);
  draw.begin_immediate();
  CHECK_EQ(drawn.sent() - before, 1u); }

TEST(client_vertex_draw, an_array_element_sends_each_client_arrays_value_with_the_vertex_last)
{ Drawn drawn;
  ClientVertexDraw draw = drawn.draw();
  const float         positions[4] = {1.0f, 2.0f, 3.0f, 4.0f};
  const std::uint8_t  colors[8] = {0u, 0u, 0u, 0u, 255u, 0u, 0u, 255u};
  draw.pointer(ClientVertexState::vertex_slot, 2, gl_float, false, 0, positions);
  draw.enable(ClientVertexState::vertex_slot, true);
  draw.pointer(ClientVertexState::color_slot, 4, gl_unsigned_byte, true, 0, colors);
  draw.enable(ClientVertexState::color_slot, true);
  draw.array_element(1);
  CHECK_EQ(drawn.sent(), 2u);
  CHECK_EQ(drawn.sent_id(0u), ids::kCmd_glColor4fv);
  CHECK_EQ(drawn.sent_id(1u), ids::kCmd_glVertex4fv);
  draw.array_element(-1);
  CHECK_EQ(drawn.sent(), 2u);
  draw.enable(ClientVertexState::color_slot, false);
  draw.array_element(0);
  CHECK_EQ(drawn.sent(), 3u);
  CHECK_EQ(drawn.sent_id(2u), ids::kCmd_glVertex4fv); }

TEST(client_vertex_draw, an_array_element_with_an_array_in_a_buffer_has_the_host_read_that_array_too)
{ Drawn drawn;
  ClientVertexDraw draw = drawn.draw();
  const float positions[4] = {};
  drawn.context().arrays().bind_buffer(av::glicd::ClientArrayState::array_buffer, 4u);
  draw.pointer(ClientVertexState::color_slot, 4, gl_float, false, 0, nullptr);
  draw.enable(ClientVertexState::color_slot, true);
  drawn.context().arrays().bind_buffer(av::glicd::ClientArrayState::array_buffer, 0u);
  draw.pointer(ClientVertexState::vertex_slot, 2, gl_float, false, 0, positions);
  draw.enable(ClientVertexState::vertex_slot, true);
  const std::uint32_t before = drawn.sent();
  draw.array_element(1);
  CHECK_EQ(drawn.sent() - before, 2u);
  CHECK_EQ(drawn.sent_id(before), ids::kCmd_glArrayElement);
  CHECK_EQ(drawn.argument(before, 0u), 1u);
  CHECK_EQ(drawn.sent_id(before + 1u), ids::kCmd_glVertex4fv); }

TEST(client_vertex_draw, a_multi_draw_stages_the_vertices_every_draw_reads_once)
{ Drawn drawn;
  ClientVertexDraw draw = drawn.draw();
  const float positions[16] = {};
  const std::int32_t first[] = {3, 0, 5};
  const std::int32_t count[] = {2, 1, 0};
  CHECK_EQ(draw.multi_arrays(first, count, 3), 0u);
  CHECK_EQ(drawn.sent(), 0u);
  draw.pointer(ClientVertexState::vertex_slot, 2, gl_float, false, 0, positions);
  draw.enable(ClientVertexState::vertex_slot, true);
  drawn.answer_scratch(7u);
  CHECK_EQ(draw.multi_arrays(first, count, 3), 0u);
  std::uint32_t subdata = 0u, size = 0u;
  for (std::uint32_t index = 0u; index < drawn.sent(); index++)
      if (drawn.sent_id(index) == ids::kCmd_glBufferSubData) {
          subdata++;
          size = static_cast<std::uint32_t>(drawn.argument(index, 2u));
      }
  CHECK_EQ(subdata, 1u);
  CHECK_EQ(size, 5u * 8u);
  CHECK_EQ(drawn.vertex().host_slots(), vertex_bit);
  const std::uint32_t before = drawn.sent();
  CHECK_EQ(draw.multi_arrays(first, count, 0), 0u);
  CHECK_EQ(draw.multi_arrays(nullptr, count, 3), 0u);
  CHECK_EQ(drawn.sent(), before); }
