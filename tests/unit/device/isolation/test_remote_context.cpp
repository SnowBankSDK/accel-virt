#include "core/support/status.hpp"
#include "device/fence/fence_interrupts.hpp"
#include "device/isolation/remote_context.hpp"
#include "device/isolation/renderer_link.hpp"
#include "device/memory/blob_table.hpp"
#include "device/context/context_reply.hpp"
#include "device/control/control_request.hpp"
#include "device/control/held_requests.hpp"
#include "device/control/status_answers.hpp"
#include "device/memory/blob_window.hpp"
#include "harness/host/gpu_request_builder.hpp"
#include "harness/host/mock_request.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/mock_host.hpp"
#include "harness/host/recording_late_answers.hpp"
#include "harness/host/scripted_renderer_peer.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/context/gl_context_options.hpp"
#include "proto/context/gpu_identity.hpp"
#include "proto/context/protocol_version.hpp"
#include "proto/renderer/bind_context_message.hpp"
#include "proto/submission/fault_code.hpp"
#include "proto/submission/fence_page.hpp"

#include <cstdint>
#include <cstring>
#include <deque>

namespace av {

struct RemoteContextProbe {
    static void set_lost(RemoteContext &context, bool lost) { context.lost_ = lost; }
    static void unbind_binding(RemoteContext &context) { context.binding_.unbind(); }
    static void set_retiring(RemoteContext &context, bool retiring) { context.retiring_ = retiring; }
    static void set_asking(RemoteContext &context) { context.asking_ = true; }
};

}

using av::BlobTable;
using av::RemoteContextProbe;
using av::MockHost;
using av::RemoteContext;
using av::ScriptedRendererPeer;
using av::Status;
using Kind = av::RendererMessageHeader::Kind;

namespace {

constexpr std::uint32_t ring = 1u, fence = 2u, context_id = 9u, doorbell = 5u;
constexpr std::uint64_t ram = 0x100000u;
constexpr std::uint8_t  uuid[av::GpuIdentity::uuid_bytes] = {7u};

av::CapsetInfo capset()
{
    return av::CapsetInfo(av::ProtocolVersion(1u, 1u),
                          static_cast<std::uint32_t>(av::SubApi::vulkan) | static_cast<std::uint32_t>(av::SubApi::opengl),
                          64u, 12u, 24u, 0u, av::GpuIdentity(0u, 0u, 0u, uuid, 0u, 0u, ""));
}

av::ContextSetup setup(std::uint32_t ring_id = ring)
{
    return av::ContextSetup(av::ProtocolVersion(1u, 0u), av::SubApi::vulkan, ring_id, 12u, fence, doorbell, 0u);
}

constexpr std::uint8_t  submit_bytes[24] = {};
constexpr std::uint64_t bind_deadline = 1000u;
constexpr std::uint32_t unanswered = 0xFFFFu;

av::StatusAnswers status_answer()
{
    av::StatusAnswers answers;
    for (unsigned status = 0u; status <= static_cast<unsigned>(av::Status::malformed); status++)
        answers.when(static_cast<av::Status>(status), status);
    return answers;
}

class Fixture {
public:
    Fixture()
        : blobs_(host_), interrupts_(host_), peer_(host_), answers_(), link_(host_, answers_), requests_(), held_(host_),
          replies_(status_answer()), context_(host_, blobs_, interrupts_, context_id, "test")
    {
        host_.add_guest_ram(ram, 0x3000u);
        static_cast<void>(blobs_.initialize());
        guest_blob(ring, 0u, 0x2000u);
        guest_blob(fence, 0x2000u, 0x1000u);
        static_cast<void>(interrupts_.initialize());
        static_cast<void>(interrupts_.connect());
        host_.connect_renderer(peer_);
        static_cast<void>(host_.start_renderer("av-renderer"));
        events_ = host_.live_events();
    }

    MockHost             &host() { return host_; }
    BlobTable            &blobs() { return blobs_; }
    void guest_blob(std::uint32_t id, std::uint64_t offset, std::uint64_t size)
    {
        av::GpuRequestBuilder entries(0u);
        entries.u64(ram + offset).u32(static_cast<std::uint32_t>(size)).u32(0u);
        av::MockRequest    mock(entries.bytes(), entries.size());
        av::ControlRequest request(host_, &mock);
        CHECK_STATUS(blobs_.create_guest(id, size, request, 24u, 1u), Status::ok);
    }
    ScriptedRendererPeer &peer() { return peer_; }
    av::RendererLink     &link() { return link_; }
    RemoteContext        &context() { return context_; }
    av::FenceInterrupts  &interrupts() { return interrupts_; }
    std::uint32_t         events() const { return events_; }

    Status bind(Status &outcome, const av::ContextSetup &with = setup()) { return bind_on(context_, outcome, with); }
    Status bind_on(RemoteContext &context, Status &outcome, const av::ContextSetup &with = setup())
    {
        requests_.emplace_back(submit_bytes, sizeof submit_bytes);
        av::ControlRequest control(host_, &requests_.back());
        av::ContextReply   reply(held_, control, replies_);
        return context.bind(with, capset(), link_, reply, bind_deadline, outcome);
    }
    std::uint32_t answer() const
    {
        return requests_.back().answered() ? requests_.back().response_type() : unanswered;
    }
    std::uint32_t held() const { return held_.held(); }
    void accept_bind(const av::ContextSetup &with = setup())
    {
        Status outcome = Status::invalid_state;
        CHECK_STATUS(bind(outcome, with), Status::ok);
        CHECK_STATUS(outcome, Status::ok);
        context_.answer_bind(Status::ok);
        CHECK_EQ(answer(), static_cast<std::uint32_t>(Status::ok));
    }
    bool pinned(std::uint32_t id)
    {
        av::BlobWindow window;
        return blobs_.window(id, window) == Status::ok;
    }
    void publish(const av::FencePage &page)
    {
        std::uint8_t bytes[av::FencePage::encoded_size] = {};
        static_cast<void>(page.encode(bytes, sizeof bytes));
        av::BlobWindow window;
        static_cast<void>(blobs_.window(fence, window));
        static_cast<void>(window.write(0u, bytes, sizeof bytes));
    }
    av::FencePage page()
    {
        std::uint8_t   bytes[av::FencePage::encoded_size] = {};
        av::BlobWindow window;
        av::FencePage  read;
        if (blobs_.window(fence, window) == Status::ok && window.read(0u, bytes, sizeof bytes) == Status::ok)
            static_cast<void>(read.decode(bytes, sizeof bytes));
        return read;
    }

private:
    MockHost             host_;
    BlobTable            blobs_;
    av::FenceInterrupts  interrupts_;
    ScriptedRendererPeer peer_;
    av::RecordingLateAnswers answers_;
    av::RendererLink     link_;
    std::deque<av::MockRequest> requests_;
    av::HeldRequests     held_;
    av::StatusAnswers    replies_;
    RemoteContext        context_;
    std::uint32_t        events_ = 0u;
};

}

TEST(remote_context_bind, pins_registers_the_doorbell_and_sends_its_descriptor_with_the_setup_without_waiting)
{ Fixture fixture;
  CHECK(!fixture.context().bound());
  CHECK_EQ(fixture.context().id(), context_id);
  Status outcome = Status::invalid_state;
  CHECK_STATUS(fixture.bind(outcome), Status::ok);
  CHECK_STATUS(outcome, Status::ok);
  CHECK_EQ(fixture.host().renderer_waits(), 0u);
  CHECK_EQ(fixture.answer(), unanswered);
  CHECK_EQ(fixture.held(), 1u);
  CHECK(fixture.context().asking());
  CHECK(fixture.context().awaits_bind(1u));
  CHECK(!fixture.context().awaits_bind(2u));
  CHECK(!fixture.context().awaits(1u));
  std::uint64_t deadline = bind_deadline + 1u;
  fixture.context().earlier(deadline);
  CHECK_EQ(deadline, bind_deadline);
  deadline = bind_deadline - 1u;
  fixture.context().earlier(deadline);
  CHECK_EQ(deadline, bind_deadline - 1u);
  CHECK(fixture.context().bound());
  CHECK(fixture.pinned(ring));
  CHECK(fixture.pinned(fence));
  CHECK_EQ(fixture.host().live_doorbells(), 1u);
  CHECK_EQ(fixture.host().live_events(), fixture.events() + 1u);
  CHECK_EQ(fixture.peer().delivered(), 1u);
  CHECK(fixture.peer().kind_at(0u) == Kind::bind_context);
  CHECK_EQ(fixture.peer().descriptors_at(0u), 1u);
  CHECK_EQ(fixture.peer().open_descriptors_at(0u), 1u);
  av::BindContextMessage message;
  CHECK_STATUS(message.decode(fixture.peer().body_at(0u), fixture.peer().body_length_at(0u), 1u), Status::ok);
  CHECK_EQ(message.context(), context_id);
  CHECK(message.has_doorbell());
  CHECK_EQ(message.doorbell(), doorbell);
  std::uint8_t expected[av::ContextSetup::encoded_size] = {};
  CHECK_STATUS(setup().encode(expected, sizeof expected), Status::ok);
  CHECK_EQ(message.setup_length(), static_cast<std::uint32_t>(av::ContextSetup::encoded_size));
  CHECK(std::memcmp(message.setup(), expected, av::ContextSetup::encoded_size) == 0);
  CHECK(fixture.context().invariants_hold());
  Status again = Status::ok;
  CHECK_STATUS(fixture.bind(again), Status::ok);
  CHECK_STATUS(again, Status::invalid_state);
  CHECK_EQ(fixture.peer().delivered(), 1u);
  fixture.context().answer_bind(Status::ok);
  CHECK_EQ(fixture.held(), 0u);
  CHECK(!fixture.context().asking());
  CHECK(!fixture.context().awaits_bind(1u));
  deadline = bind_deadline + 1u;
  fixture.context().earlier(deadline);
  CHECK_EQ(deadline, bind_deadline + 1u);
  CHECK(fixture.context().bound());
  CHECK(!fixture.context().lost());
  CHECK(fixture.context().sub_api() == av::SubApi::vulkan);
  CHECK_EQ(fixture.context().doorbell(), doorbell);
  CHECK(fixture.host().ring_doorbell(doorbell));
  fixture.context().answer_bind(Status::no_memory);
  CHECK(fixture.context().bound());
  CHECK_EQ(fixture.host().live_doorbells(), 1u);
  CHECK(fixture.context().invariants_hold()); }

TEST(remote_context_bind, the_renderers_refusal_or_a_send_that_fails_unwinds_pins_doorbell_and_event)
{ { Fixture fixture;
    Status outcome = Status::invalid_state;
    CHECK_STATUS(fixture.bind(outcome), Status::ok);
    CHECK_STATUS(outcome, Status::ok);
    fixture.context().answer_bind(Status::no_memory);
    CHECK_EQ(fixture.answer(), static_cast<std::uint32_t>(Status::no_memory));
    CHECK(!fixture.context().bound());
    CHECK(!fixture.context().asking());
    CHECK(!fixture.pinned(ring));
    CHECK(!fixture.pinned(fence));
    CHECK_EQ(fixture.host().live_doorbells(), 0u);
    CHECK_EQ(fixture.host().live_events(), fixture.events());
    CHECK(!fixture.host().ring_doorbell(doorbell));
    CHECK(fixture.context().invariants_hold());
    fixture.accept_bind();
    CHECK(fixture.context().bound()); }
  Fixture fixture;
  fixture.host().renderer_gone();
  Status outcome = Status::invalid_state;
  CHECK_STATUS(fixture.bind(outcome), Status::not_found);
  CHECK_STATUS(outcome, Status::ok);
  CHECK(fixture.context().asking());
  CHECK_EQ(fixture.answer(), unanswered);
  fixture.context().lose();
  CHECK_EQ(fixture.answer(), static_cast<std::uint32_t>(Status::invalid_state));
  CHECK(fixture.context().lost());
  CHECK(!fixture.context().bound());
  CHECK(!fixture.pinned(ring));
  CHECK_EQ(fixture.host().live_doorbells(), 0u);
  CHECK_EQ(fixture.host().live_events(), fixture.events());
  CHECK_EQ(fixture.host().raised(doorbell), 0u);
  CHECK(fixture.context().invariants_hold()); }

TEST(remote_context_bind, qemus_own_refusals_send_nothing)
{ { Fixture fixture;
    av::ContextReply unheld;
    Status           outcome = Status::ok;
    CHECK_STATUS(fixture.context().bind(setup(), capset(), fixture.link(), unheld, bind_deadline, outcome), Status::ok);
    CHECK_STATUS(outcome, Status::invalid_state);
    CHECK(!fixture.context().bound());
    CHECK(!fixture.context().asking());
    CHECK(!fixture.pinned(ring));
    CHECK_EQ(fixture.host().live_doorbells(), 0u);
    CHECK_EQ(fixture.host().live_events(), fixture.events());
    CHECK_EQ(fixture.peer().delivered(), 0u); }
  { Fixture fixture;
    Status outcome = Status::ok;
    CHECK_STATUS(fixture.bind(outcome, setup(77u)), Status::ok);
    CHECK_STATUS(outcome, Status::not_found);
    CHECK(!fixture.pinned(fence));
    CHECK_EQ(fixture.peer().delivered(), 0u); }
  { Fixture fixture;
    Status outcome = Status::ok;
    const av::ContextSetup ring_too_small(av::ProtocolVersion(1u, 0u), av::SubApi::vulkan, ring, 30u, fence, doorbell, 0u);
    CHECK_STATUS(fixture.bind(outcome, ring_too_small), Status::ok);
    CHECK_STATUS(outcome, Status::not_supported);
    CHECK_EQ(fixture.peer().delivered(), 0u); }
  { Fixture fixture;
    Status outcome = Status::ok;
    const av::ContextSetup vulkan_with_gl(
        av::ProtocolVersion(1u, 1u), av::SubApi::vulkan, ring, 12u, fence, doorbell, 0u,
        av::GlContextOptions(4u, 6u, av::GlContextOptions::Profile::core, 0u, 0u));
    CHECK_STATUS(fixture.bind(outcome, vulkan_with_gl), Status::ok);
    CHECK_STATUS(outcome, Status::invalid_parameter);
    CHECK(!fixture.pinned(ring));
    CHECK_EQ(fixture.peer().delivered(), 0u); }
  { Fixture fixture;
    fixture.host().fail_event_descriptor_at(1u);
    Status outcome = Status::ok;
    CHECK_STATUS(fixture.bind(outcome), Status::ok);
    CHECK_STATUS(outcome, Status::not_supported);
    CHECK(!fixture.pinned(ring));
    CHECK_EQ(fixture.host().live_events(), fixture.events());
    CHECK_EQ(fixture.host().live_doorbells(), 0u);
    CHECK_EQ(fixture.peer().delivered(), 0u); }
  { Fixture fixture;
    RemoteContext nameless(fixture.host(), fixture.blobs(), fixture.interrupts(), 0u, nullptr);
    Status outcome = Status::ok;
    CHECK_STATUS(fixture.bind_on(nameless, outcome), Status::ok);
    CHECK_STATUS(outcome, Status::invalid_parameter);
    CHECK(!nameless.bound());
    CHECK(!fixture.pinned(ring));
    CHECK_EQ(fixture.host().live_doorbells(), 0u);
    CHECK_EQ(fixture.host().live_events(), fixture.events());
    CHECK_EQ(fixture.peer().delivered(), 0u); }
  Fixture fixture;
  fixture.host().fail_event_at(1u);
  Status outcome = Status::ok;
  CHECK_STATUS(fixture.bind(outcome), Status::ok);
  CHECK_STATUS(outcome, Status::no_memory);
  CHECK(!fixture.pinned(ring));
  CHECK_EQ(fixture.host().live_events(), fixture.events());
  CHECK_EQ(fixture.peer().delivered(), 0u); }

TEST(remote_context_lose, republishes_the_fence_page_as_device_lost_and_raises_the_interrupt)
{ Fixture fixture;
  Status outcome = Status::invalid_state;
  fixture.accept_bind();
  fixture.publish(av::FencePage(41u, 90u));
  const std::uint32_t events = fixture.host().live_events();
  fixture.context().lose();
  CHECK(fixture.context().lost());
  CHECK(fixture.context().bound());
  const av::FencePage page = fixture.page();
  CHECK(page.faulted());
  CHECK_EQ(page.completed_fence(), 41u);
  CHECK_EQ(page.progress(), 91u);
  CHECK_EQ(page.fault_code(), static_cast<std::uint32_t>(av::FaultCode::device_lost));
  CHECK_EQ(page.fault_code(), 7u);
  CHECK_EQ(fixture.host().raised(doorbell), 1u);
  CHECK_EQ(fixture.host().live_doorbells(), 0u);
  CHECK_EQ(fixture.host().live_events(), events - 1u);
  CHECK(!fixture.host().ring_doorbell(doorbell));
  CHECK(fixture.pinned(ring));
  CHECK(fixture.context().invariants_hold());
  fixture.context().lose();
  CHECK_EQ(fixture.page().progress(), 91u);
  CHECK_EQ(fixture.host().raised(doorbell), 1u);
  CHECK_STATUS(fixture.bind(outcome), Status::ok);
  CHECK_STATUS(outcome, Status::invalid_state);
  CHECK_EQ(fixture.peer().delivered(), 1u);
  fixture.context().unbind();
  CHECK(!fixture.pinned(ring));
  CHECK(fixture.context().invariants_hold());
  CHECK_STATUS(fixture.bind(outcome), Status::ok);
  CHECK_STATUS(outcome, Status::invalid_state);
  CHECK(!fixture.pinned(ring));
  CHECK_EQ(fixture.peer().delivered(), 1u); }

TEST(remote_context_lose, a_page_that_does_not_decode_is_reported_from_nothing)
{ Fixture fixture;
  fixture.accept_bind();
  fixture.context().lose();
  const av::FencePage page = fixture.page();
  CHECK(page.faulted());
  CHECK_EQ(page.completed_fence(), 0u);
  CHECK_EQ(page.progress(), 1u);
  CHECK_EQ(page.fault_code(), 7u); }

TEST(remote_context_lose, an_unbound_context_is_lost_without_a_fence_to_fault_and_is_never_bound_after)
{ Fixture fixture;
  const std::uint32_t events = fixture.host().live_events();
  fixture.context().lose();
  CHECK(fixture.context().lost());
  CHECK(!fixture.context().bound());
  CHECK_EQ(fixture.host().raised(doorbell), 0u);
  CHECK_EQ(fixture.host().live_events(), events);
  CHECK(fixture.context().invariants_hold());
  Status outcome = Status::ok;
  CHECK_STATUS(fixture.bind(outcome), Status::ok);
  CHECK_STATUS(outcome, Status::invalid_state);
  CHECK(!fixture.pinned(ring));
  CHECK_EQ(fixture.peer().delivered(), 0u); }

TEST(remote_context_lose, a_bind_still_out_is_refused_and_unwound_with_no_fence_to_fault)
{ Fixture fixture;
  Status outcome = Status::invalid_state;
  CHECK_STATUS(fixture.bind(outcome), Status::ok);
  CHECK_STATUS(outcome, Status::ok);
  fixture.context().lose();
  CHECK_EQ(fixture.answer(), static_cast<std::uint32_t>(Status::invalid_state));
  CHECK_EQ(fixture.held(), 0u);
  CHECK(fixture.context().lost());
  CHECK(!fixture.context().asking());
  CHECK(!fixture.context().bound());
  CHECK(!fixture.pinned(ring));
  CHECK_EQ(fixture.host().raised(doorbell), 0u);
  CHECK_EQ(fixture.host().live_doorbells(), 0u);
  CHECK_EQ(fixture.host().live_events(), fixture.events());
  CHECK(fixture.context().invariants_hold()); }

TEST(remote_context_unbind, releases_pins_and_doorbell_and_sends_nothing)
{ Fixture fixture;
  Status outcome = Status::invalid_state;
  fixture.accept_bind();
  fixture.context().unbind();
  CHECK(!fixture.context().bound());
  CHECK(!fixture.pinned(ring));
  CHECK_EQ(fixture.host().live_doorbells(), 0u);
  CHECK_EQ(fixture.host().live_events(), fixture.events());
  CHECK_EQ(fixture.peer().delivered(), 1u);
  CHECK(fixture.context().invariants_hold());
  { RemoteContext other(fixture.host(), fixture.blobs(), fixture.interrupts(), 3u, "other");
    CHECK_STATUS(fixture.bind_on(other, outcome), Status::ok);
    CHECK_STATUS(outcome, Status::ok);
    other.answer_bind(Status::ok);
    CHECK(fixture.pinned(ring));
    CHECK_EQ(fixture.host().live_doorbells(), 1u); }
  CHECK(!fixture.pinned(ring));
  CHECK_EQ(fixture.host().live_doorbells(), 0u);
  CHECK_EQ(fixture.host().live_events(), fixture.events());
  CHECK_EQ(fixture.peer().delivered(), 2u); }

TEST(remote_context_invariants, a_doorbell_held_by_a_context_that_is_lost_or_unbound_is_detected)
{ { Fixture fixture;
    RemoteContextProbe::set_asking(fixture.context());
    CHECK(!fixture.context().invariants_hold()); }
  Fixture fixture;
  fixture.accept_bind();
  CHECK(fixture.context().invariants_hold());
  RemoteContextProbe::set_lost(fixture.context(), true);
  CHECK(!fixture.context().invariants_hold());
  RemoteContextProbe::set_lost(fixture.context(), false);
  CHECK(fixture.context().invariants_hold());
  RemoteContextProbe::unbind_binding(fixture.context());
  CHECK(!fixture.context().invariants_hold());
  fixture.context().unbind();
  CHECK(fixture.context().invariants_hold()); }

TEST(remote_context_retire, a_bind_still_out_is_refused_but_its_pins_are_kept_for_the_renderer)
{ Fixture fixture;
  Status outcome = Status::invalid_state;
  CHECK_STATUS(fixture.bind(outcome), Status::ok);
  fixture.context().retire(41u, 500u);
  CHECK_EQ(fixture.answer(), static_cast<std::uint32_t>(Status::invalid_state));
  CHECK(!fixture.context().asking());
  CHECK(!fixture.context().awaits_bind(1u));
  CHECK(fixture.context().awaits(41u));
  CHECK(fixture.context().bound());
  CHECK(fixture.pinned(ring));
  CHECK_EQ(fixture.host().live_doorbells(), 0u);
  CHECK(fixture.context().invariants_hold()); }

TEST(remote_context_retire, keeps_its_pins_without_its_doorbell_until_destroyed_and_awaits_one_answer)
{ Fixture fixture;
  fixture.accept_bind();
  CHECK(!fixture.context().retiring());
  CHECK(!fixture.context().awaits(41u));
  RemoteContextProbe::set_retiring(fixture.context(), true);
  CHECK(!fixture.context().invariants_hold());
  RemoteContextProbe::set_retiring(fixture.context(), false);
  std::uint64_t deadline = 1000u;
  fixture.context().earlier(deadline);
  CHECK_EQ(deadline, 1000u);
  CHECK(fixture.context().pins(ring));
  CHECK(fixture.context().pins(fence));
  CHECK(!fixture.context().pins(77u));
  fixture.context().retire(41u, 500u);
  CHECK(fixture.context().retiring());
  CHECK(fixture.context().awaits(41u));
  CHECK(!fixture.context().awaits(42u));
  CHECK(fixture.context().bound());
  CHECK(fixture.context().pins(ring));
  CHECK(fixture.pinned(ring));
  CHECK_EQ(fixture.host().live_doorbells(), 0u);
  CHECK_EQ(fixture.host().live_events(), fixture.events());
  fixture.context().earlier(deadline);
  CHECK_EQ(deadline, 500u);
  deadline = 400u;
  fixture.context().earlier(deadline);
  CHECK_EQ(deadline, 400u);
  CHECK(fixture.context().invariants_hold());
  fixture.context().unbind();
  CHECK(!fixture.context().pins(ring));
  CHECK(!fixture.pinned(ring)); }
