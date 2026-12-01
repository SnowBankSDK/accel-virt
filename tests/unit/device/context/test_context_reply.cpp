#include "core/support/status.hpp"
#include "device/context/context_reply.hpp"
#include "device/control/control_request.hpp"
#include "device/control/held_requests.hpp"
#include "device/control/status_answers.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/mock_host.hpp"
#include "harness/host/mock_request.hpp"
#include "proto/virtio_gpu/gpu_response.hpp"

#include <cstdint>

using av::ContextReply;
using av::Status;

namespace {

constexpr std::uint8_t  request_bytes[24] = {};
constexpr std::uint32_t answered_ok = 0x1100u, answered_refused = 0x1201u;

}

TEST(context_reply, a_reply_with_no_request_cannot_be_held_and_concludes_nothing)
{ ContextReply reply;
  CHECK_STATUS(reply.hold(), Status::invalid_state);
  CHECK(!reply.held());
  reply.conclude(Status::ok);
  CHECK(!reply.held()); }

TEST(context_reply, a_held_reply_answers_its_request_once_with_the_answer_its_status_maps_to)
{ av::MockHost      host;
  av::HeldRequests  held(host);
  av::StatusAnswers answers(answered_refused);
  answers.when(Status::ok, answered_ok);
  av::MockRequest    mock(request_bytes, sizeof request_bytes);
  av::ControlRequest request(host, &mock);
  ContextReply       reply(held, request, answers);
  CHECK(!reply.held());
  reply.conclude(Status::ok);
  CHECK(!mock.answered());
  CHECK_STATUS(reply.hold(), Status::ok);
  CHECK(reply.held());
  CHECK_STATUS(reply.hold(), Status::invalid_state);
  CHECK_EQ(held.held(), 1u);
  const ContextReply kept = reply;
  ContextReply       concluding = kept;
  concluding.conclude(Status::no_memory);
  CHECK(!concluding.held());
  CHECK(mock.answered());
  CHECK_EQ(mock.response_type(), answered_refused);
  CHECK_EQ(held.held(), 0u);
  concluding.conclude(Status::ok);
  CHECK_EQ(mock.response_type(), answered_refused); }

TEST(context_reply, a_reply_the_held_requests_cannot_take_is_not_held)
{ av::MockHost      host;
  av::HeldRequests  held(host);
  av::StatusAnswers answers(answered_refused);
  av::MockRequest    mock(request_bytes, sizeof request_bytes);
  av::ControlRequest request(host, &mock);
  request.respond(av::GpuResponse());
  ContextReply reply(held, request, answers);
  CHECK_STATUS(reply.hold(), Status::no_memory);
  CHECK(!reply.held()); }
