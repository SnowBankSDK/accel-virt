#include "harness/framework/test_registry.hpp"
#include "harness/transport/mock_transport.hpp"
#include "icd/opengl/debug_delivery_transport.hpp"
#include "icd/opengl/gl_debug_messages.hpp"

#include "gl_protocol_ids.h"

#include <cstdint>

using av::MockTransport;
using av::TransportResult;
using av::WireReader;
using av::WireWriter;
using av::glicd::DebugDeliveryTransport;
using av::glicd::GlDebugMessages;
namespace ids = av::glproto;

namespace {

constexpr std::uint32_t some_call = 0x4242u;

struct Delivered {
    MockTransport          inner;
    GlDebugMessages        messages{true};
    DebugDeliveryTransport delivery{messages};

    Delivered()
    {
        const std::uint8_t no_message[] = {0u};
        inner.set_reply(no_message, sizeof no_message);
        delivery.bind(inner);
    }
    void listen() { messages.set_callback(0x1000u, 0u); }
};

}

TEST(debug_delivery_transport, an_unbound_one_breaks_its_invariant_and_a_bound_one_holds_it)
{ GlDebugMessages        messages(false);
  DebugDeliveryTransport delivery(messages);
  CHECK(!delivery.invariants_hold());
  MockTransport inner;
  delivery.bind(inner);
  CHECK(delivery.invariants_hold()); }

TEST(debug_delivery_transport, an_async_call_reaches_the_host_and_then_the_message_log_is_read)
{ Delivered rig;
  rig.listen();
  WireWriter writer = rig.delivery.request_writer();
  writer.write_u32(1u);
  CHECK(rig.delivery.send_async(some_call, writer) == TransportResult::ok);
  CHECK_EQ(rig.inner.sends(), 2u);
  CHECK_EQ(rig.inner.last_command(), ids::kCmd_glGetDebugMessageLog); }

TEST(debug_delivery_transport, nothing_is_asked_of_the_host_while_no_one_listens)
{ Delivered rig;
  WireWriter writer = rig.delivery.request_writer();
  writer.write_u32(1u);
  CHECK(rig.delivery.send_async(some_call, writer) == TransportResult::ok);
  rig.delivery.end_call();
  CHECK_EQ(rig.inner.sends(), 1u);
  CHECK_EQ(rig.inner.last_command(), some_call);
  CHECK_EQ(rig.inner.end_calls(), 1u); }

TEST(debug_delivery_transport, an_answered_call_keeps_its_reply_until_it_ends_and_only_then_reads_the_log)
{ Delivered rig;
  rig.listen();
  const std::uint8_t answer[] = {0x2Au};
  rig.inner.set_reply(answer, sizeof answer);
  WireWriter writer = rig.delivery.request_writer();
  writer.write_u32(1u);
  WireReader reply(nullptr, 0u);
  CHECK(rig.delivery.send_sync(some_call, writer, reply) == TransportResult::ok);
  CHECK_EQ(rig.inner.sends(), 1u);
  CHECK_EQ(reply.read_u8(), 0x2Au);
  const std::uint8_t no_message[] = {0u};
  rig.inner.set_reply(no_message, sizeof no_message);
  rig.delivery.end_call();
  CHECK_EQ(rig.inner.end_calls(), 2u);
  CHECK_EQ(rig.inner.sends(), 2u);
  CHECK_EQ(rig.inner.last_command(), ids::kCmd_glGetDebugMessageLog); }

TEST(debug_delivery_transport, a_refused_async_call_still_reports_the_refusal_after_reading_the_log)
{ Delivered rig;
  rig.listen();
  rig.inner.fail_next();
  WireWriter writer = rig.delivery.request_writer();
  writer.write_u32(1u);
  CHECK(rig.delivery.send_async(some_call, writer) == TransportResult::failed);
  CHECK_EQ(rig.inner.sends(), 1u);
  CHECK_EQ(rig.inner.last_command(), ids::kCmd_glGetDebugMessageLog); }

TEST(debug_delivery_transport, everything_else_is_the_inner_transports)
{ Delivered rig;
  CHECK(&rig.delivery.decode_arena() == &rig.inner.decode_arena());
  CHECK(&rig.delivery.blobs() == &rig.inner.blobs());
  CHECK(&rig.delivery.room() == &rig.inner.room());
  const std::uint64_t sizes[1] = {64u};
  const bool          inner_room = rig.inner.make_room_for_blobs(sizes, 1u);
  const std::uint32_t asked = rig.inner.room_requests();
  CHECK_EQ(rig.delivery.make_room_for_blobs(sizes, 1u), inner_room);
  CHECK_EQ(rig.inner.room_requests(), asked + 1u);
  WireWriter roomy = rig.delivery.request_writer_with_room(sizes, 1u);
  CHECK(roomy.status() == av::Status::ok);
  const av::ClientBlobLease lease = rig.delivery.open_region(64u);
  rig.delivery.close_region(lease);
  rig.delivery.note(av::ChannelCounter::split_pieces, 3u);
  CHECK_EQ(rig.inner.noted(av::ChannelCounter::split_pieces), 3u);
  CHECK_EQ(rig.inner.sends(), 0u); }
