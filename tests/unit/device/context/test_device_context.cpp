#include "core/support/status.hpp"
#include "device/context/d3d_ordering.hpp"
#include "device/context/device_context.hpp"
#include "device/recording/wire_recorder.hpp"
#include "device/execution/executor_library.hpp"
#include "device/execution/executor_shares.hpp"
#include "core/support/object_storage.hpp"
#include "device/fence/device_pulse.hpp"
#include "device/fence/fence_interrupts.hpp"
#include "harness/executor/mock_executor_ops.hpp"
#include "device/control/control_request.hpp"
#include "device/control/held_requests.hpp"
#include "device/fence/fence_reporter.hpp"
#include "device/fence/fence_window.hpp"
#include "device/memory/blob_table.hpp"
#include "device/memory/blob_window.hpp"
#include "device/memory/host_blob_errand.hpp"
#include "device/memory/host_blob_table.hpp"
#include "harness/context/guest_blob_maker.hpp"
#include "harness/context/recording_context_plane.hpp"
#include "device/threading/worker.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/gpu_request_builder.hpp"
#include "harness/host/mock_host.hpp"
#include "harness/memory/host_blob_maker.hpp"
#include "harness/recording/recorded_file.hpp"
#include "harness/host/mock_request.hpp"
#include "harness/context/guest_ring.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/resources/host_blob_id.hpp"
#include "proto/resources/host_memory_request.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/context/gl_context_options.hpp"
#include "proto/context/gpu_identity.hpp"
#include "proto/context/protocol_version.hpp"
#include "proto/context/sub_api.hpp"
#include "proto/submission/blob_import_answer.hpp"
#include "proto/submission/blob_import_request.hpp"
#include "proto/submission/command_header.hpp"
#include "proto/submission/fence_page.hpp"
#include "proto/submission/reply_header.hpp"

#include <cstdint>
#include <cstring>
#include <sched.h>

using av::BlobTable;
using av::CapsetInfo;
using av::ContextSetup;
using av::ControlRequest;
using av::DeviceContext;
using av::GpuIdentity;
using av::GpuRequestBuilder;
using av::GuestRing;
using av::MockHost;
using av::MockRequest;
using av::ProtocolVersion;
using av::Status;
using av::SubApi;
using av::Worker;

namespace av {

struct DeviceContextProbe {
    static Worker        &worker(DeviceContext &context) { return context.worker_; }
    static FenceReporter &fences(DeviceContext &context) { return context.fences_; }
};

}

namespace {
struct Gate {
    av::Host *host;
    void     *event;
};

void wait_at(void *gate)
{
    auto *const held = static_cast<Gate *>(gate);
    held->host->wait_event(held->event);
}

void no_work(void *) {}

constexpr std::uint64_t ram = 0x100000u;
constexpr std::uint32_t ring = 1u, fence = 2u;
constexpr std::uint8_t  uuid[GpuIdentity::uuid_bytes] = {7};

CapsetInfo capset()
{
    return CapsetInfo(ProtocolVersion(1u, 0u), static_cast<std::uint32_t>(SubApi::vulkan), 64u, 12u, 24u, 0u,
                      GpuIdentity(1u, 2u, GpuIdentity::discrete_gpu, uuid, 3u, 4u, "gpu"));
}

constexpr std::uint32_t reply = 3u;

ContextSetup setup(std::uint32_t doorbell = 3u, std::uint32_t reply_id = 0u)
{
    return ContextSetup(ProtocolVersion(1u, 0u), SubApi::vulkan, ring, 12u, fence, doorbell, reply_id);
}

class Fixture {
public:
    Fixture()
        : blobs_(host_), maker_(host_, blobs_), interrupts_(host_), ops_(AV_EXECUTOR_SUB_API_VULKAN), library_(),
          shares_(host_, library_), recorder_(host_), ordering_(host_), pulse_(host_), plane_(),
          host_blobs_(host_), host_maker_(host_, host_blobs_),
          context_(host_, blobs_, host_blobs_, interrupts_, library_, shares_, recorder_, ordering_, pulse_, 5u, "test")
    {
        static_cast<void>(pulse_.initialize());
        plane_.allocate_through(library_);
        static_cast<void>(host_maker_.initialize(plane_));
        static_cast<void>(ordering_.initialize());
        static_cast<void>(blobs_.initialize());
        static_cast<void>(shares_.initialize());
        static_cast<void>(library_.accept(&ops_.table()));
        static_cast<void>(library_.open_domain(capset().gpu().uuid(), 0u, 0u, 0u, 0u));
        host_.add_guest_ram(ram, 0x2000u);
        GpuRequestBuilder entries(0u);
        entries.u64(ram).u32(0x2000u).u32(0u);
        MockRequest    mock(entries.bytes(), entries.size());
        ControlRequest request(host_, &mock);
        static_cast<void>(blobs_.create_guest(ring, 0x2000u, request, 24u, 1u));
        static_cast<void>(maker_.create(fence, 0x1000u));
        static_cast<void>(maker_.create(reply, 0x1000u));
        static_cast<void>(interrupts_.initialize());
        static_cast<void>(interrupts_.connect());
        static_cast<void>(context_.start());
    }

    MockHost      &host() { return host_; }
    av::WireRecorder &recorder() { return recorder_; }
    av::MockExecutorOps &ops() { return ops_; }
    BlobTable     &blobs() { return blobs_; }
    av::HostBlobTable &host_blobs() { return host_blobs_; }
    av::HostBlobMaker &host_maker() { return host_maker_; }
    av::RecordingContextPlane &plane() { return plane_; }
    DeviceContext &context() { return context_; }
    av::DevicePulse &pulse() { return pulse_; }
    av::FenceInterrupts &interrupts() { return interrupts_; }
    GuestRing      guest() { return GuestRing(host_.guest_ram(ram), 12u); }
    std::uint8_t  *ring_bytes() { return host_.guest_ram(ram); }

    av::FencePage page()
    {
        av::BlobWindow window;
        std::uint8_t   bytes[av::FencePage::encoded_size] = {};
        av::FencePage  page;
        if (blobs_.window(fence, window) == Status::ok && window.read(0u, bytes, sizeof bytes) == Status::ok)
            static_cast<void>(page.decode(bytes, sizeof bytes));
        return page;
    }

    bool published(std::uint64_t head)
    {
        for (std::uint32_t spins = 0u; spins < 50000000u && published_head() != head; spins++) sched_yield();
        return published_head() == head;
    }

private:
    std::uint64_t published_head()
    {
        std::uint64_t value = 0u;
        std::memcpy(&value, host_.guest_ram(ram) + GuestRing::head_offset, sizeof value);
        return value;
    }

    MockHost            host_;
    BlobTable           blobs_;
    av::GuestBlobMaker  maker_;
    av::FenceInterrupts interrupts_;
    av::MockExecutorOps ops_;
    av::ExecutorLibrary library_;
    av::ExecutorShares  shares_;
    av::WireRecorder    recorder_;
    av::D3dOrdering     ordering_;
    av::DevicePulse     pulse_;
    av::RecordingContextPlane plane_;
    av::HostBlobTable   host_blobs_;
    av::HostBlobMaker   host_maker_;
    DeviceContext       context_;
};

}

TEST(device_context_bind, a_bound_context_serves_its_ring_when_its_doorbell_rings)
{ Fixture fixture;
  GuestRing guest = fixture.guest();
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::ok);
  CHECK(fixture.context().binding().bound());
  CHECK_EQ(fixture.context().binding().doorbell(), 3u);
  CHECK_EQ(fixture.host().live_doorbells(), 1u);
  CHECK_EQ(fixture.page().progress(), 0u);
  guest.write_batch(1u, 40u);
  guest.write_batch(2u, 0u);
  guest.publish();
  CHECK(fixture.host().ring_doorbell(3u));
  CHECK(fixture.published(guest.tail()));
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.host().raised(3u) == 0u; spins++) sched_yield();
  CHECK_EQ(fixture.page().completed_fence(), 2u);
  CHECK_EQ(fixture.page().progress(), 3u);
  CHECK_EQ(fixture.host().raised(3u), 1u);
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::invalid_state);
  CHECK_EQ(fixture.host().live_doorbells(), 1u); }

TEST(device_context_bind, a_host_that_finishes_on_its_own_thread_reaches_the_guest_through_the_fence)
{ Fixture fixture;
  GuestRing guest = fixture.guest();
  static_cast<void>(guest.tail());
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::ok);
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.ops().signals_set() == 0u; spins++)
      sched_yield();
  CHECK_EQ(fixture.ops().created(), 1u);
  CHECK(fixture.ops().signal_bound());
  CHECK_EQ(fixture.ops().signals_set(), 1u);

  const std::uint32_t before = fixture.host().raised(3u);
  const std::uint64_t completed = fixture.page().completed_fence();
  fixture.host().advance_clock_per_read(1000u);
  CHECK(fixture.ops().fire_signal());
  for (std::uint32_t spins = 0u;
       spins < 50000000u && fixture.host().raised(3u) == before; spins++)
      sched_yield();
  CHECK_EQ(fixture.host().raised(3u), before + 1u);
  CHECK_EQ(fixture.page().completed_fence(), completed); }

TEST(device_context_bind, a_context_with_a_reply_slot_answers_into_it)
{ Fixture fixture;
  GuestRing guest = fixture.guest();
  CHECK_STATUS(fixture.context().bind(setup(3u, reply), capset()), Status::ok);
  std::uint8_t batch[20] = {};
  const std::uint32_t id = 0x10007u, size_word = 20u | (1u << 24);
  std::memcpy(batch, &id, 4u);
  std::memcpy(batch + 4, &size_word, 4u);
  std::memset(batch + 8, 0x77, 12u);
  guest.write_batch(1u, batch, sizeof batch);
  guest.publish();
  CHECK(fixture.host().ring_doorbell(3u));
  CHECK(fixture.published(guest.tail()));
  av::BlobWindow window;
  CHECK_STATUS(fixture.blobs().window(reply, window), Status::ok);
  std::uint8_t answer[32u + 12u] = {};
  CHECK_STATUS(window.read(0u, answer, sizeof answer), Status::ok);
  av::ReplyHeader header;
  CHECK_STATUS(header.decode(answer, 32u), Status::ok);
  CHECK_EQ(header.fence_id(), 1u);
  CHECK_EQ(header.size(), 12u);
  CHECK_EQ(answer[43], 0x77u); }

TEST(device_context_bind, a_host_that_cannot_stage_the_batches_binds_nothing)
{ Fixture fixture;
  static_cast<void>(fixture.guest());
  fixture.host().fail_allocation_at(1u);
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::no_memory);
  CHECK(!fixture.context().binding().bound());
  CHECK_EQ(fixture.host().live_doorbells(), 0u);
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::ok); }

TEST(device_context, the_worker_releases_the_executor_it_made)
{ Fixture fixture;
  GuestRing guest = fixture.guest();
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::ok);
  guest.write_batch(1u, 8u);
  guest.publish();
  CHECK(fixture.host().ring_doorbell(3u));
  CHECK(fixture.published(guest.tail()));
  CHECK_EQ(fixture.ops().created(), 1u);
  av::DeviceContextProbe::worker(fixture.context()).stop();
  av::DeviceContextProbe::worker(fixture.context()).join();
  CHECK_EQ(fixture.ops().destroyed(), 1u);
  CHECK_EQ(fixture.ops().misuses(), 0u); }

TEST(device_context_bind, a_ring_without_a_fresh_header_binds_nothing)
{ Fixture fixture;
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::invalid_parameter);
  CHECK(!fixture.context().binding().bound());
  CHECK_EQ(fixture.host().live_doorbells(), 0u);
  CHECK_STATUS(fixture.blobs().release(ring), Status::ok);
  Fixture again;
  static_cast<void>(again.guest());
  again.ring_bytes()[16] = 1u;
  CHECK_STATUS(again.context().bind(setup(), capset()), Status::invalid_parameter);
  static_cast<void>(again.guest());
  CHECK_STATUS(again.context().bind(setup(), capset()), Status::ok); }

TEST(device_context_bind, a_fence_page_that_cannot_be_prepared_binds_nothing)
{ Fixture fixture;
  static_cast<void>(fixture.guest());
  std::uint8_t        page[av::FencePage::encoded_size] = {};
  void               *pointer = page;
  const std::uint64_t length = sizeof page;
  CHECK_STATUS(av::DeviceContextProbe::fences(fixture.context())
                   .prepare(av::FenceWindow(av::BlobWindow(&pointer, &length, 1u, length)), 1u),
               Status::ok);
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::invalid_parameter);
  CHECK(!fixture.context().binding().bound());
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::ok); }

TEST(device_context_bind, a_bound_context_s_page_beats_while_its_worker_is_in_a_host_call)
{ Fixture fixture;
  GuestRing guest = fixture.guest();
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::ok);
  fixture.ops().hold();
  guest.write_batch(1u, 8u);
  guest.publish();
  CHECK(fixture.host().ring_doorbell(3u));
  while (fixture.ops().waiting() == 0u) sched_yield();
  const std::uint64_t progress = fixture.page().progress();
  bool working = false;
  CHECK(fixture.pulse().tick(working));
  CHECK(working);
  CHECK(fixture.pulse().tick(working));
  CHECK(fixture.page().beat() >= 2u);
  CHECK_EQ(fixture.page().progress(), progress);
  CHECK_EQ(fixture.page().completed_fence(), 0u);
  fixture.ops().release();
  CHECK(fixture.published(guest.tail())); }

TEST(device_context_bind, a_pulse_with_no_room_for_the_page_binds_nothing)
{ Fixture fixture;
  static_cast<void>(fixture.guest());
  static av::ObjectStorage<av::FenceReporter> others[av::DevicePulse::capacity];
  for (std::uint32_t index = 0u; index < av::DevicePulse::capacity; index++) {
      CHECK_STATUS(others[index].construct(fixture.host(), fixture.interrupts(), fixture.recorder(), index + 10u),
                   Status::ok);
      CHECK_STATUS(fixture.pulse().carry(others[index].object()), Status::ok);
  }
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::no_space);
  CHECK(!fixture.context().binding().bound());
  CHECK_EQ(fixture.host().live_doorbells(), 0u);
  fixture.pulse().drop(others[0].object());
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::ok);
  CHECK_EQ(fixture.pulse().carried(), av::DevicePulse::capacity);
  for (av::ObjectStorage<av::FenceReporter> &other : others) {
      fixture.pulse().drop(other.object());
      other.destroy();
  } }

TEST(device_context_bind, a_worker_that_is_not_running_binds_nothing)
{ Fixture fixture;
  static_cast<void>(fixture.guest());
  av::DeviceContextProbe::worker(fixture.context()).stop();
  av::DeviceContextProbe::worker(fixture.context()).join();
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::invalid_state);
  CHECK(!fixture.context().binding().bound());
  CHECK_STATUS(fixture.blobs().release(fence), Status::ok); }

TEST(device_context_bind, a_full_work_queue_disconnects_unpins_and_withdraws_the_ring)
{ Fixture fixture;
  static_cast<void>(fixture.guest());
  Worker &worker = av::DeviceContextProbe::worker(fixture.context());
  Gate    gate{&fixture.host(), nullptr};
  CHECK_STATUS(fixture.host().create_event(gate.event), Status::ok);
  CHECK_STATUS(worker.post(av::WorkItem(&wait_at, nullptr, &gate)), Status::ok);
  while (worker.pending() != 0u) sched_yield();
  for (std::uint32_t index = 0u; index < Worker::queue_capacity; index++)
      CHECK_STATUS(worker.post(av::WorkItem(&no_work, nullptr, nullptr)), Status::ok);
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::no_space);
  fixture.host().signal_event(gate.event);
  while (worker.pending() != 0u) sched_yield();
  CHECK(!fixture.context().binding().bound());
  CHECK_EQ(fixture.host().live_doorbells(), 0u);
  CHECK_EQ(fixture.pulse().carried(), 0u);
  CHECK_STATUS(fixture.context().bind(setup(8u), capset()), Status::ok);
  CHECK_EQ(fixture.pulse().carried(), 1u);
  CHECK_EQ(fixture.context().binding().doorbell(), 8u);
  fixture.host().destroy_event(gate.event); }

TEST(device_context, destroying_a_bound_context_disconnects_before_the_worker_goes)
{ Fixture fixture;
  static_cast<void>(fixture.guest());
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::ok);
}

std::uint8_t *import_through_ring(Fixture &fixture, GuestRing &guest, std::uint32_t resource,
                                  std::uint8_t (&answer)[32u + av::BlobImportAnswer::encoded_size])
{
    std::uint8_t batch[8u + av::BlobImportRequest::encoded_size] = {};
    CHECK_STATUS(av::CommandHeader(av::CommandHeader::import_blob_id, sizeof batch, av::CommandHeader::generate_reply)
                     .encode(batch, 8u),
                 Status::ok);
    CHECK_STATUS(av::BlobImportRequest(resource).encode(batch + 8u, av::BlobImportRequest::encoded_size), Status::ok);
    guest.write_batch(guest.tail() / 8u + 1u, batch, sizeof batch);
    guest.publish();
    CHECK(fixture.host().ring_doorbell(3u));
    CHECK(fixture.published(guest.tail()));
    av::BlobWindow window;
    CHECK_STATUS(fixture.blobs().window(reply, window), Status::ok);
    CHECK_STATUS(window.read(0u, answer, sizeof answer), Status::ok);
    return answer + 32u;
}

TEST(device_context_bind, a_bound_context_imports_a_host_blob_made_for_it_and_no_other)
{ Fixture fixture;
  const std::uint32_t mine = av::HostBlobId::first;
  const std::uint32_t theirs = av::HostBlobId::first + 1u;
  const av::HostMemoryRequest upload(av::HostMemoryRequest::Kind::upload, 0u);
  CHECK_STATUS(fixture.host_maker().create(mine, 5u, upload, 0x1000u), Status::ok);
  CHECK_STATUS(fixture.host_maker().create(theirs, 6u, upload, 0x1000u), Status::ok);
  GuestRing guest = fixture.guest();
  CHECK_STATUS(fixture.context().bind(setup(3u, reply), capset()), Status::ok);
  std::uint8_t         answer[32u + av::BlobImportAnswer::encoded_size] = {};
  av::BlobImportAnswer imported;
  CHECK_STATUS(imported.decode(import_through_ring(fixture, guest, theirs, answer), av::BlobImportAnswer::encoded_size),
               Status::ok);
  CHECK_EQ(imported.status(), av::BlobImportAnswer::unknown_resource);
  CHECK_EQ(fixture.ops().live_imports(), 0u);
  CHECK_STATUS(imported.decode(import_through_ring(fixture, guest, mine, answer), av::BlobImportAnswer::encoded_size),
               Status::ok);
  CHECK_EQ(imported.status(), av::BlobImportAnswer::imported);
  CHECK_EQ(imported.device_memory(), ((std::uint64_t{fixture.context().id()} << 32u) | 1u) | av::MockExecutorOps::handle_bit);
  CHECK_EQ(fixture.ops().live_imports(), 1u);
  std::uint64_t key = 0u;
  CHECK(fixture.ops().import_of((std::uint64_t{fixture.context().id()} << 32u) | 1u, key));
  CHECK_EQ(key, mine);
  CHECK_STATUS(fixture.host_maker().release(mine), Status::ok);
  CHECK_STATUS(fixture.host_maker().release(theirs), Status::ok);
  CHECK_EQ(fixture.ops().held_memory(), 0u);
  CHECK_EQ(fixture.ops().live_memory(), 1u); }

TEST(device_context_bind, an_opengl_setups_options_reach_the_executor_it_makes)
{ Fixture fixture;
  const CapsetInfo gl(ProtocolVersion(1u, 1u), static_cast<std::uint32_t>(SubApi::opengl), 64u, 12u, 24u, 0u,
                      GpuIdentity(1u, 2u, GpuIdentity::discrete_gpu, uuid, 3u, 4u, "gpu"));
  const av::GlContextOptions options(4u, 5u, av::GlContextOptions::Profile::compatibility,
                                     av::GlContextOptions::robust_access, 0u);
  const ContextSetup with_options(ProtocolVersion(1u, 1u), SubApi::opengl, ring, 12u, fence, 3u, 0u, options);
  static_cast<void>(fixture.guest());
  CHECK_STATUS(fixture.context().bind(with_options, gl), Status::ok);
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.ops().created() == 0u; spins++) sched_yield();
  CHECK_EQ(fixture.ops().option_creates(), 1u);
  const AvContextOptions asked = fixture.ops().last_options();
  CHECK_EQ(asked.major, 4u);
  CHECK_EQ(asked.minor, 5u);
  CHECK_EQ(asked.profile, AV_CONTEXT_PROFILE_COMPATIBILITY);
  CHECK_EQ(asked.flags, AV_CONTEXT_FLAG_ROBUST_ACCESS);
  CHECK_EQ(fixture.ops().last_sub_api(), AV_EXECUTOR_SUB_API_OPENGL);
  CHECK(fixture.ops().last_share() == nullptr); }

TEST(device_context_bind, records_the_setup_it_bound_and_nothing_for_a_bind_it_refused)
{ Fixture fixture;
  GuestRing guest = fixture.guest();
  static_cast<void>(guest);
  CHECK_STATUS(fixture.recorder().open("setup.av", 0u, "setup", av::AtCeiling::stop, av::GpuIdentity(),
                                       av::ProtocolVersion(1u, 1u)),
               Status::ok);
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::ok);
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::invalid_state);
  av::RecordedFile    file(fixture.host(), "setup.av");
  av::RecordHeader    record;
  const std::uint8_t *payload = file.expect(av::RecordKind::context_setup, record);
  CHECK(payload != nullptr);
  CHECK_EQ(record.context(), 5u);
  CHECK(record.fence() == 0u);
  if (payload != nullptr) {
      av::ContextSetup decoded;
      CHECK_STATUS(decoded.decode(payload, record.length()), Status::ok);
      CHECK_EQ(decoded.doorbell(), 3u);
      CHECK_EQ(decoded.ring_resource(), ring);
      CHECK(decoded.sub_api() == SubApi::vulkan);
  }
  CHECK_EQ(file.remaining(), 0u);
  fixture.recorder().close(); }

TEST(device_context_hand_placement, an_unbound_context_takes_no_placement_and_a_bound_one_places_on_its_worker_through_its_executor)
{ Fixture fixture;
  const av::HostMemoryRequest placed(av::HostMemoryRequest::Kind::placed, 0u);
  av::HostBlobErrand errand(fixture.host_blobs(), fixture.plane(), av::HostBlobErrand::Kind::create, av::HostBlobId::first,
                            1u);
  errand.ask(5u, placed, 0x2000u, 0x7F3A00001000u, av::HeldRequests::no_ticket);
  CHECK_STATUS(fixture.context().hand_placement(errand), Status::invalid_state);
  CHECK_EQ(fixture.ops().placements(), 0u);
  GuestRing guest = fixture.guest();
  CHECK_STATUS(fixture.context().bind(setup(), capset()), Status::ok);
  guest.write_batch(1u, 8u);
  guest.publish();
  CHECK(fixture.host().ring_doorbell(3u));
  CHECK(fixture.published(guest.tail()));
  CHECK_EQ(fixture.ops().created(), 1u);
  static_cast<void>(fixture.host().run_main_loop());
  CHECK_STATUS(fixture.context().hand_placement(errand), Status::ok);
  CHECK(fixture.host().wait_for_main_loop_work(1u, av::HostBlobMaker::patience_ms));
  CHECK_EQ(fixture.ops().placements(), 1u);
  CHECK_EQ(fixture.ops().last_placement().size, 0x2000u);
  CHECK_EQ(fixture.ops().last_placement().request, placed.encoded());
  CHECK_EQ(fixture.ops().last_placement().key, 0x7F3A00001000u);
  CHECK_EQ(fixture.plane().memory_allocations(), 0u);
  CHECK_STATUS(errand.status(), Status::ok);
  CHECK(fixture.host().run_main_loop() >= 1u);
  CHECK_EQ(fixture.host().unclaimed_violations(), 0u); }
