#include "core/support/status.hpp"
#include "device/context/context_reply.hpp"
#include "core/trace/state_writer.hpp"
#include "device/abi/av_executor.h"
#include "device/context/local_context_plane.hpp"
#include "device/control/context_commands.hpp"
#include "device/control/control_request.hpp"
#include "device/control/held_requests.hpp"
#include "device/control/status_answers.hpp"
#include "device/fence/fence_interrupts.hpp"
#include "device/gpu/device_capset.hpp"
#include "device/isolation/renderer_context_plane.hpp"
#include "device/memory/blob_table.hpp"
#include "device/memory/host_blob_errand.hpp"
#include "device/memory/host_blob_table.hpp"
#include "device/recording/wire_recorder.hpp"
#include "device/threading/service_thread.hpp"
#include "device/renderer/renderer_host_blobs.hpp"
#include "device/renderer/renderer_service.hpp"
#include "harness/executor/mock_executor_ops.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/resources/surface_pair.hpp"
#include "harness/host/gpu_request_builder.hpp"
#include "harness/host/loopback_renderer_peer.hpp"
#include "harness/host/main_loop_pump.hpp"
#include "harness/host/mock_host.hpp"
#include "harness/host/mock_request.hpp"
#include "harness/host/host_violation.hpp"
#include "harness/host/scripted_renderer_peer.hpp"
#include "harness/context/guest_ring.hpp"
#include "harness/context/local_context_plane_probe.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/submission/command_header.hpp"
#include "proto/context/context_capacity.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/context/gpu_identity.hpp"
#include "proto/context/protocol_version.hpp"
#include "proto/renderer/allocated_memory_message.hpp"
#include "proto/renderer/copy_surface_message.hpp"
#include "proto/renderer/export_image_message.hpp"
#include "proto/resources/host_memory_request.hpp"
#include "proto/renderer/exported_image_message.hpp"
#include "proto/renderer/ready_message.hpp"
#include "proto/renderer/renderer_message_header.hpp"
#include "proto/resources/surface_point.hpp"
#include "proto/submission/fence_page.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <sched.h>
#include <thread>
#include <unistd.h>

using av::MockExecutorOps;
using av::MockHost;
using av::RendererContextPlane;
using av::Status;

namespace av {

struct DeviceContextTableProbe {
    static ExecutorShares &shares(DeviceContextTable &table) { return table.shares_; }
};

struct RendererServiceProbe {
    static BlobTable         &blobs(RendererService &service) { return service.blobs_; }
    static RendererHostBlobs &owners(RendererService &service) { return service.owners_; }
    static LocalContextPlane &plane(RendererService &service) { return service.plane_; }
};

struct GrowableArrayProbe {
    template <typename T>
    static void corrupt_capacity(GrowableArray<T> &array, std::uint32_t capacity) { array.capacity_ = capacity; }
};

struct RemoteContextProbe {
    static void unbind_binding(RemoteContext &context) { context.binding_.unbind(); }
    static void set_lost(RemoteContext &context, bool lost) { context.lost_ = lost; }
    static void set_retiring(RemoteContext &context) { context.retiring_ = true; }
};

struct RemoteCopyProbe {
    static void number(RemoteCopy &copy, std::uint64_t sequence) { copy.sequence_ = sequence; }
    static void release_handles(RemoteCopy &copy)
    {
        copy.send_call_.close();
        copy.host_.destroy_event(copy.concluded_);
        copy.host_.destroy_mutex(copy.lock_);
        copy.concluded_ = nullptr;
        copy.lock_ = nullptr;
    }
};

struct RendererContextPlaneProbe {
    static void watch_copy(RendererContextPlane &plane, std::uint64_t sequence) { plane.sent_copies_[0].sequence_ = sequence; }
    static void number_copy(RendererContextPlane &plane, std::uint64_t sequence)
    {
        RemoteCopyProbe::number(plane.copy_, sequence);
    }
    static void release_copy_handles(RendererContextPlane &plane) { RemoteCopyProbe::release_handles(plane.copy_); }
    static void count_losses(RendererContextPlane &plane, std::uint32_t count) { plane.loss_count_ = count; }
    static void unconfigure(RendererContextPlane &plane) { plane.configured_ = false; }
    static void corrupt_mirrored(RendererContextPlane &plane, std::uint32_t capacity)
    {
        GrowableArrayProbe::corrupt_capacity(plane.mirrored_, capacity);
    }
    static void strand_context(RendererContextPlane &plane, std::uint32_t id)
    {
        RemoteContextProbe::unbind_binding(plane.slot_of(id)->object());
    }
    static void lose_context(RendererContextPlane &plane, std::uint32_t id)
    {
        RemoteContextProbe::set_lost(plane.slot_of(id)->object(), true);
    }
    static void retire_while_lost(RendererContextPlane &plane, std::uint32_t id)
    {
        RemoteContextProbe::set_retiring(plane.slot_of(id)->object());
        plane.alive_ = false;
    }
    static void greet_while_alive(RendererContextPlane &plane) { plane.greeting_ = 1u; }
    static void fill_held_creates(RendererContextPlane &plane, std::uint32_t count)
    {
        for (std::uint32_t id = 1000u; id < 1000u + count; id++)
            static_cast<void>(plane.held_creates_.append(RendererContextPlane::HeldCreate(id, "full", ContextReply())));
    }
    static void hold_while_dead(RendererContextPlane &plane)
    {
        fill_held_creates(plane, 1u);
        plane.alive_ = false;
    }
    static void corrupt_held_creates(RendererContextPlane &plane, std::uint32_t capacity)
    {
        GrowableArrayProbe::corrupt_capacity(plane.held_creates_, capacity);
    }
    static void fill_slots(RendererContextPlane &plane, std::uint32_t left = 0u)
    {
        std::uint32_t id = 2000u;
        for (ObjectStorage<RemoteContext> &slot : plane.slots_)
            if (!slot.constructed() && id++ < 2000u + RendererContextPlane::max_contexts - left)
                static_cast<void>(slot.construct(plane.host_, plane.blobs_, plane.interrupts_, id, "filler"));
    }
    static void ask_while_dead(RendererContextPlane &plane)
    {
        static_cast<void>(plane.asked_creates_.append(RendererContextPlane::HeldCreate(1000u, "dead", ContextReply())));
        plane.alive_ = false;
    }
    static void corrupt_asked_creates(RendererContextPlane &plane, std::uint32_t capacity)
    {
        GrowableArrayProbe::corrupt_capacity(plane.asked_creates_, capacity);
    }
    static void corrupt_asked(RendererContextPlane &plane, std::uint32_t capacity)
    {
        GrowableArrayProbe::corrupt_capacity(plane.asked_, capacity);
    }
    static void ask_while_lost(RendererContextPlane &plane, HostBlobErrand &errand)
    {
        plane.alive_ = false;
        static_cast<void>(plane.asked_.append(RendererContextPlane::AskedMemory(errand, 1u, 1u)));
    }
    static void post_while_lost(RendererContextPlane &plane, bool queued)
    {
        plane.alive_ = false;
        if (queued) plane.posted_[1].queued_ = true;
        else plane.posted_[1].sent_ = true;
    }
};

}

using av::RendererContextPlaneProbe;
using av::RendererServiceProbe;

namespace {

constexpr std::uint32_t both = AV_EXECUTOR_SUB_API_VULKAN | AV_EXECUTOR_SUB_API_OPENGL;
constexpr char          renderer_path[] = "/usr/libexec/av-renderer";
constexpr char          executor_path[] = "/opt/av/libav_executor.so";
constexpr std::uint8_t  uuid[av::GpuIdentity::uuid_bytes] = {0x42u, 7u};
constexpr std::uint64_t ram = 0x100000u;
constexpr std::uint64_t ram_size = 0x50000u;
constexpr std::uint32_t ring = 1u, fence = 2u, other_ring = 3u, other_fence = 4u;
constexpr std::uint64_t fence_offset = 0x2000u, other_ring_offset = 0x4000u, other_fence_offset = 0x6000u;
constexpr std::uint32_t lines = 64u;
constexpr std::uint32_t with_d3d = both | AV_EXECUTOR_SUB_API_D3D;
constexpr std::uint64_t lane_offset = 0x10000u, lane_stride = 0x3000u;
constexpr std::uint32_t copy_wait_ms = 2000u;
constexpr std::uint32_t first_lane = 20u, first_lane_blob = 100u, first_lane_doorbell = 10u;

struct Published {
    bool             found;
    AvExportedImage image;
};
Published published = {};

std::uint32_t export_published(void *, std::uint32_t, std::uint64_t key, AvExportedImage *image)
{
    if (!published.found || key != 0x77u) return AV_UNKNOWN;
    *image = published.image;
    return AV_EXECUTED;
}

Status create_unheld(av::ContextPlane &plane, std::uint32_t id, const char *name)
{
    av::ContextReply unheld;
    return plane.create(id, name, unheld);
}

av::StatusAnswers status_answer()
{
    av::StatusAnswers answers;
    for (unsigned status = 0u; status <= static_cast<unsigned>(av::Status::malformed); status++)
        answers.when(static_cast<av::Status>(status), status);
    return answers;
}

Status answer_of(const av::MockRequest &request)
{
    return request.answered() ? static_cast<Status>(request.response_type()) : Status::invalid_state;
}

constexpr std::uint8_t  request_bytes[24] = {};
constexpr std::uint32_t answer_rounds = 4u;

class Replies {
public:
    Replies(MockHost &qemu, av::ContextPlane &plane)
        : qemu_(qemu), plane_(plane), requests_(), controls_(), held_(qemu), answers_(status_answer())
    {
    }

    Status ask_create(std::uint32_t id, const char *name)
    {
        av::ContextReply reply = next();
        const Status     asked = plane_.create(id, name, reply);
        return reply.held() ? Status::ok : asked;
    }
    Status ask_bind(std::uint32_t id, const av::ContextSetup &setup, const av::CapsetInfo &capset)
    {
        av::ContextReply reply = next();
        const Status     asked = plane_.bind(id, setup, capset, reply);
        return reply.held() ? Status::ok : asked;
    }
    Status create(std::uint32_t id, const char *name)
    {
        const std::uint32_t before = held_.held();
        return settle(ask_create(id, name), before);
    }
    Status bind(std::uint32_t id, const av::ContextSetup &setup, const av::CapsetInfo &capset)
    {
        const std::uint32_t before = held_.held();
        return settle(ask_bind(id, setup, capset), before);
    }
    bool          waiting() const { return !requests_.back().answered(); }
    Status        last() const { return answer_of(requests_.back()); }
    std::uint32_t held() const { return held_.held(); }

private:
    av::ContextReply next()
    {
        requests_.emplace_back(request_bytes, sizeof request_bytes);
        controls_.emplace_back(qemu_, &requests_.back());
        return av::ContextReply(held_, controls_.back(), answers_);
    }
    Status settle(Status asked, std::uint32_t before)
    {
        if (!waiting()) return last();
        if (held_.held() == before) return asked;
        for (std::uint32_t round = 0u; round < answer_rounds && waiting(); round++) plane_.take_answers();
        CHECK(!waiting());
        return last();
    }

    MockHost                      &qemu_;
    av::ContextPlane              &plane_;
    std::deque<av::MockRequest>    requests_;
    std::deque<av::ControlRequest> controls_;
    av::HeldRequests               held_;
    av::StatusAnswers              answers_;
};

int fresh_descriptor()
{
    int ends[2] = {-1, -1};
    if (::pipe2(ends, O_CLOEXEC) != 0) return -1;
    ::close(ends[1]);
    return ends[0];
}

av::CapsetInfo capset(std::uint32_t sub_apis = both)
{
    return av::CapsetInfo(av::ProtocolVersion(av::ProtocolVersion::current_major, av::ProtocolVersion::current_minor),
                          sub_apis, 64u, 12u, 24u, 0u,
                          av::GpuIdentity(0x1002u, 0x7550u, av::GpuIdentity::discrete_gpu, uuid, 1u, 1u, "mock gpu"));
}

av::ContextSetup setup(std::uint32_t doorbell, av::SubApi api = av::SubApi::vulkan, std::uint32_t ring_id = ring,
                       std::uint32_t fence_id = fence)
{
    return av::ContextSetup(av::ProtocolVersion(av::ProtocolVersion::current_major, 0u), api, ring_id, 12u, fence_id, doorbell, 0u);
}

constexpr std::uint32_t ok_nodata = 0x1100u, err_out_of_memory = 0x1201u, err_invalid_context_id = 0x1204u;

class GuestCreates {
public:
    GuestCreates(MockHost &qemu, av::ContextPlane &plane, std::uint32_t sub_apis = both)
        : qemu_(qemu), held_(qemu), capset_(qemu), commands_(qemu, plane, capset_, held_)
    {
        qemu_.add_gpu(uuid);
        capset_.describe(0u, sub_apis, 0u);
    }

    void create(av::MockRequest &mock)
    {
        av::ControlRequest request(qemu_, &mock);
        CHECK(commands_.answer(request, av::ContextCommands::ctx_create));
    }
    void submit(av::MockRequest &mock)
    {
        av::ControlRequest request(qemu_, &mock);
        CHECK(commands_.answer(request, av::ContextCommands::submit_3d));
    }
    std::uint32_t held() const { return held_.held(); }

private:
    MockHost            &qemu_;
    av::HeldRequests     held_;
    av::DeviceCapset     capset_;
    av::ContextCommands  commands_;
};

av::GpuRequestBuilder ctx_create(std::uint32_t id)
{
    av::GpuRequestBuilder request(av::ContextCommands::ctx_create);
    request.context(id).u32(4u).u32(av::CapsetInfo::capset_id).zeros(64u);
    return request;
}

av::GpuRequestBuilder ctx_submit(std::uint32_t id, const av::ContextSetup &with)
{
    std::uint8_t bytes[av::ContextSetup::encoded_size] = {};
    static_cast<void>(with.encode(bytes, sizeof bytes));
    av::GpuRequestBuilder request(av::ContextCommands::submit_3d);
    request.context(id).u32(static_cast<std::uint32_t>(av::ContextSetup::encoded_size)).u32(0u);
    request.append(bytes, av::ContextSetup::encoded_size);
    return request;
}

constexpr std::uint32_t err_invalid_parameter = 0x1205u;

class Fixture {
public:
    explicit Fixture(bool shared_ram = true, std::uint32_t sub_apis = both)
        : sub_apis_(sub_apis), ops_(sub_apis), peer_(qemu_, ops_.table()), blobs_(qemu_), interrupts_(qemu_), plane_(qemu_, blobs_, interrupts_),
          replies_(qemu_, plane_)
    {
        qemu_.add_guest_ram(ram, ram_size);
        if (shared_ram) qemu_.add_guest_region(0u, qemu_.guest_ram(ram), ram_size);
        qemu_.set_hostmem_size(0x10000u);
        qemu_.connect_renderer(peer_);
        static_cast<void>(blobs_.initialize());
        static_cast<void>(interrupts_.initialize());
    }
    ~Fixture()
    {
        plane_.destroy_all();
        blobs_.release_all();
    }

    MockHost                 &qemu() { return qemu_; }
    MockExecutorOps          &ops() { return ops_; }
    av::LoopbackRendererPeer &peer() { return peer_; }
    av::BlobTable            &blobs() { return blobs_; }
    RendererContextPlane     &plane() { return plane_; }
    av::BlobTable            &renderer_blobs() { return RendererServiceProbe::blobs(peer_.service()); }
    av::LocalContextPlane    &renderer_plane() { return RendererServiceProbe::plane(peer_.service()); }
    Replies &replies() { return replies_; }
    Status   create(std::uint32_t id, const char *name) { return replies_.create(id, name); }
    Status   bind(std::uint32_t id, const av::ContextSetup &with) { return replies_.bind(id, with, capset(sub_apis_)); }

    av::RendererHostBlobs    &renderer_owners() { return RendererServiceProbe::owners(peer_.service()); }

    Status start()
    {
        const Status configured = plane_.configure(renderer_path, executor_path);
        if (configured != Status::ok) return configured;
        const Status initialized = plane_.initialize();
        if (initialized != Status::ok) return initialized;
        return plane_.start(uuid, capset(sub_apis_));
    }
    Status guest_blob(std::uint32_t id, std::uint64_t offset, std::uint64_t size)
    {
        av::GpuRequestBuilder entries(0u);
        entries.u64(ram + offset).u32(static_cast<std::uint32_t>(size)).u32(0u);
        av::MockRequest    mock(entries.bytes(), entries.size());
        av::ControlRequest request(qemu_, &mock);
        const Status       made = blobs_.create_guest(id, size, request, 24u, 1u);
        if (made == Status::ok) plane_.blob_created(id);
        return made;
    }
    void release(std::uint32_t id)
    {
        plane_.blob_released(id);
        static_cast<void>(blobs_.retire(id));
    }
    void rings()
    {
        av::GuestRing(qemu_.guest_ram(ram), 12u);
        av::GuestRing(qemu_.guest_ram(ram + other_ring_offset), 12u);
        CHECK_STATUS(guest_blob(ring, 0u, 0x2000u), Status::ok);
        CHECK_STATUS(guest_blob(fence, fence_offset, 0x1000u), Status::ok);
        CHECK_STATUS(guest_blob(other_ring, other_ring_offset, 0x2000u), Status::ok);
        CHECK_STATUS(guest_blob(other_fence, other_fence_offset, 0x1000u), Status::ok);
    }
    void lane_rings(std::uint32_t count)
    {
        for (std::uint32_t lane = 0u; lane < count; lane++) {
            const std::uint64_t at = lane_offset + lane * lane_stride;
            av::GuestRing(qemu_.guest_ram(ram + at), 12u);
            CHECK_STATUS(guest_blob(first_lane_blob + 2u * lane, at, 0x2000u), Status::ok);
            CHECK_STATUS(guest_blob(first_lane_blob + 2u * lane + 1u, at + 0x2000u, 0x1000u), Status::ok);
        }
    }
    bool session_published()
    {
        av::ExecutorShares &shares = av::DeviceContextTableProbe::shares(
            av::LocalContextPlaneProbe::table(av::RendererServiceProbe::plane(peer_.service())));
        for (std::uint32_t spins = 0u; spins < 50000000u && shares.published() == 0u; spins++) sched_yield();
        return shares.published() == 1u;
    }
    av::GuestRing lane_ring(std::uint32_t lane)
    {
        return av::GuestRing(qemu_.guest_ram(ram + lane_offset + lane * lane_stride), 12u);
    }
    void connect_interrupts()
    {
        CHECK_STATUS(interrupts_.connect(), Status::ok);
        plane_.interrupts_changed(true);
    }
    av::FencePage page(std::uint64_t offset = fence_offset)
    {
        av::FencePage read;
        static_cast<void>(read.decode(qemu_.guest_ram(ram + offset), av::FencePage::encoded_size));
        return read;
    }
    bool raised_in_renderer(std::uint32_t line)
    {
        for (std::uint32_t spins = 0u; spins < 50000000u && peer_.host().raised(line) == 0u; spins++) sched_yield();
        return peer_.host().raised(line) != 0u;
    }
    void wait(std::uint64_t nanoseconds)
    {
        qemu_.advance_clock_per_read(nanoseconds);
        static_cast<void>(qemu_.monotonic_nanoseconds());
        qemu_.advance_clock_per_read(0u);
    }

private:
    std::uint32_t            sub_apis_;
    MockHost                 qemu_;
    MockExecutorOps          ops_;
    av::LoopbackRendererPeer peer_;
    av::BlobTable            blobs_;
    av::FenceInterrupts      interrupts_;
    RendererContextPlane     plane_;
    Replies                  replies_;
};

}

TEST(renderer_context_plane_configure, refuses_a_missing_empty_or_too_long_path)
{ Fixture fixture;
  RendererContextPlane &plane = fixture.plane();
  CHECK_STATUS(plane.initialize(), Status::invalid_state);
  CHECK_STATUS(plane.configure(nullptr, executor_path), Status::invalid_parameter);
  CHECK_STATUS(plane.configure(renderer_path, nullptr), Status::invalid_parameter);
  CHECK_STATUS(plane.configure("", executor_path), Status::invalid_parameter);
  CHECK_STATUS(plane.configure(renderer_path, ""), Status::invalid_parameter);
  static char longest[RendererContextPlane::max_path + 2u];
  std::memset(longest, 'a', RendererContextPlane::max_path + 1u);
  longest[RendererContextPlane::max_path + 1u] = '\0';
  CHECK_STATUS(plane.configure(longest, executor_path), Status::invalid_parameter);
  CHECK_STATUS(plane.configure(renderer_path, longest), Status::invalid_parameter);
  CHECK_STATUS(plane.initialize(), Status::invalid_state);
  longest[RendererContextPlane::max_path] = '\0';
  CHECK_STATUS(plane.configure(longest, longest), Status::ok);
  CHECK_STATUS(plane.initialize(), Status::ok);
  CHECK_STATUS(plane.configure("", executor_path), Status::invalid_parameter);
  CHECK_STATUS(plane.initialize(), Status::invalid_state);
  CHECK(plane.invariants_hold()); }

TEST(renderer_context_plane_accept, takes_no_executor_table_of_its_own)
{ Fixture fixture;
  CHECK_STATUS(fixture.plane().accept(nullptr), Status::ok);
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::invalid_parameter); }

TEST(renderer_context_plane_start, starts_greets_and_hands_over_guest_memory)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK(fixture.plane().alive());
  CHECK_EQ(fixture.plane().epoch(), 1u);
  CHECK_EQ(fixture.qemu().renderer_starts(), 1u);
  CHECK(std::strcmp(fixture.qemu().started_renderer(), renderer_path) == 0);
  CHECK(fixture.peer().service().ready());
  CHECK(std::strcmp(fixture.peer().resources().executor_path(), executor_path) == 0);
  CHECK_EQ(fixture.peer().memory().count(), 1u);
  CHECK_EQ(fixture.qemu().live_descriptors(), 0u);
  CHECK_EQ(fixture.plane().sub_apis(), both);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_start, the_renderer_s_answer_says_whether_its_domain_shares_memory_with_the_guest)
{ Fixture sharing;
  CHECK(!sharing.plane().shares_memory());
  CHECK_STATUS(sharing.start(), Status::ok);
  CHECK(sharing.plane().shares_memory());
  CHECK_EQ(sharing.ops().last_sharing_domain(), sharing.renderer_plane().memory_domain());
  Fixture unshared;
  unshared.ops().share_no_memory();
  CHECK_STATUS(unshared.start(), Status::ok);
  CHECK(unshared.plane().alive());
  CHECK(!unshared.plane().shares_memory());
  CHECK_EQ(unshared.ops().sharing_questions(), 1u);
  CHECK(unshared.plane().invariants_hold()); }

TEST(renderer_context_plane_start, a_renderer_that_never_answered_shares_no_memory)
{ Fixture fixture;
  fixture.peer().fall_silent();
  CHECK_STATUS(fixture.start(), Status::invalid_state);
  CHECK(!fixture.plane().shares_memory()); }

TEST(renderer_context_plane_start, refuses_before_configure_or_without_a_gpu)
{ Fixture fixture;
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::invalid_state);
  CHECK_STATUS(fixture.plane().configure(renderer_path, executor_path), Status::ok);
  CHECK_STATUS(fixture.plane().start(nullptr, capset()), Status::invalid_state);
  CHECK_EQ(fixture.qemu().renderer_starts(), 0u);
  CHECK(!fixture.plane().alive()); }

TEST(renderer_context_plane_start, a_renderer_that_does_not_start_answer_or_get_memory_is_not_alive)
{ { Fixture fixture;
    fixture.qemu().fail_renderer_start_at(1u);
    CHECK_STATUS(fixture.start(), Status::not_found);
    CHECK(!fixture.plane().alive());
    CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
    CHECK_EQ(fixture.plane().epoch(), 0u); }
  { Fixture fixture;
    fixture.peer().fall_silent();
    CHECK_STATUS(fixture.start(), Status::invalid_state);
    CHECK(!fixture.plane().alive());
    CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
    CHECK(!fixture.qemu().renderer_running());
    CHECK_EQ(fixture.plane().sub_apis(), 0u); }
  Fixture fixture(false);
  static std::uint8_t rom[0x1000];
  fixture.qemu().add_guest_region(1u, nullptr, sizeof rom);
  CHECK_STATUS(fixture.start(), Status::not_supported);
  CHECK_EQ(fixture.peer().memory().count(), 0u);
  CHECK(!fixture.plane().alive());
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_stop, ends_a_living_renderer_and_its_contexts_once_and_a_start_launches_it_again)
{ Fixture fixture;
  fixture.plane().stop();
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  fixture.plane().stop();
  CHECK(!fixture.plane().alive());
  CHECK(!fixture.qemu().renderer_running());
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK_EQ(fixture.plane().live(), 0u);
  fixture.plane().stop();
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  CHECK(fixture.plane().alive());
  CHECK_EQ(fixture.qemu().renderer_starts(), 2u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane, a_context_is_created_bound_and_run_in_the_renderer)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.connect_interrupts();
  fixture.rings();
  CHECK_STATUS(fixture.create(0u, "test"), Status::invalid_parameter);
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.create(3u, "test"), Status::conflict);
  CHECK(fixture.plane().holds(3u));
  CHECK(!fixture.plane().holds(4u));
  CHECK_EQ(fixture.plane().live(), 1u);
  CHECK(fixture.renderer_plane().holds(3u));
  CHECK_STATUS(fixture.bind(4u, setup(5u)), Status::invalid_parameter);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok);
  CHECK(fixture.plane().holds_doorbell(5u));
  CHECK(!fixture.plane().holds_doorbell(6u));
  CHECK(fixture.renderer_plane().holds_doorbell(5u));
  CHECK_EQ(fixture.qemu().live_doorbells(), 1u);
  CHECK(fixture.plane().invariants_hold());
  av::GuestRing guest(fixture.qemu().guest_ram(ram), 12u);
  guest.write_batch(1u, 8u);
  guest.publish();
  CHECK(fixture.peer().host().ring_doorbell(5u));
  CHECK(fixture.raised_in_renderer(5u));
  CHECK_EQ(fixture.page().completed_fence(), 1u);
  CHECK(!fixture.page().faulted());
  CHECK_EQ(fixture.ops().executed(), 1u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u); }

TEST(renderer_context_plane_bind, a_guests_refused_bind_ends_nothing)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u, av::SubApi::vulkan, 77u)), Status::not_found);
  const av::ContextSetup too_many(av::ProtocolVersion(av::ProtocolVersion::current_major, 0u), av::SubApi::vulkan, ring, 12u, fence, 64u, 0u);
  CHECK_STATUS(fixture.bind(3u, too_many), Status::not_supported);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(6u)), Status::invalid_state);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK_EQ(fixture.plane().epoch(), 1u);
  CHECK(fixture.plane().alive());
  CHECK(fixture.plane().holds_doorbell(5u));
  CHECK(!fixture.plane().holds_doorbell(6u));
  CHECK_EQ(fixture.qemu().live_doorbells(), 1u); }

TEST(renderer_context_plane_bind, the_renderers_refusal_is_the_answer_and_unbinds_qemus_side)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  fixture.peer().host().fail_allocation_at(1u);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::no_memory);
  CHECK(!fixture.plane().holds_doorbell(5u));
  CHECK_EQ(fixture.qemu().live_doorbells(), 0u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok); }

TEST(renderer_context_plane_bind, a_silent_renderer_at_bind_is_given_up_on)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  fixture.peer().fall_silent();
  CHECK_STATUS(fixture.replies().ask_bind(3u, setup(5u), capset()), Status::ok);
  fixture.wait(RendererContextPlane::request_patience_ns - 1u);
  fixture.plane().take_answers();
  CHECK(fixture.replies().waiting());
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  fixture.wait(1u);
  fixture.plane().take_answers();
  CHECK_STATUS(fixture.replies().last(), Status::invalid_state);
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK_EQ(fixture.qemu().renderer_starts(), 2u);
  CHECK_EQ(fixture.plane().epoch(), 2u);
  fixture.plane().take_answers();
  CHECK(fixture.plane().alive());
  CHECK(!fixture.plane().holds_doorbell(5u));
  CHECK_EQ(fixture.qemu().live_doorbells(), 0u);
  CHECK(std::strstr(fixture.qemu().last_log(), "did not answer") != nullptr);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_create, a_silent_renderer_or_none_makes_no_context)
{ Fixture fixture;
  CHECK_STATUS(fixture.create(3u, "test"), Status::invalid_state);
  CHECK_STATUS(fixture.start(), Status::ok);
  const std::uint32_t before = fixture.peer().delivered();
  CHECK_STATUS(create_unheld(fixture.plane(), 3u, "unheld"), Status::invalid_state);
  CHECK_EQ(fixture.peer().delivered(), before);
  fixture.peer().fall_silent();
  CHECK_STATUS(fixture.replies().ask_create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.replies().ask_create(3u, "again"), Status::conflict);
  fixture.wait(RendererContextPlane::request_patience_ns - 1u);
  fixture.plane().take_answers();
  CHECK(fixture.replies().waiting());
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  fixture.wait(1u);
  fixture.plane().take_answers();
  CHECK_STATUS(fixture.replies().last(), Status::invalid_state);
  CHECK(!fixture.plane().holds(3u));
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK_EQ(fixture.plane().epoch(), 2u);
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK(fixture.plane().holds(3u));
  CHECK(fixture.renderer_plane().holds(3u)); }

TEST(renderer_context_plane_create, the_renderers_refusal_leaves_no_slot)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.peer().host().fail_thread_start_at(1u);
  CHECK_STATUS(fixture.create(3u, "test"), Status::no_memory);
  CHECK(!fixture.plane().holds(3u));
  CHECK_EQ(fixture.plane().live(), 0u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u); }

TEST(renderer_context_plane_create, a_full_plane_has_no_space)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  for (std::uint32_t id = 1u; id <= RendererContextPlane::max_contexts; id++)
      CHECK_STATUS(fixture.create(id, "test"), Status::ok);
  const std::uint32_t sent = fixture.peer().delivered();
  CHECK_STATUS(fixture.create(RendererContextPlane::max_contexts + 1u, "test"), Status::no_space);
  CHECK_EQ(fixture.peer().delivered(), sent);
  CHECK_EQ(fixture.plane().live(), RendererContextPlane::max_contexts);
  CHECK_STATUS(fixture.plane().destroy(1u), Status::ok);
  CHECK_EQ(fixture.plane().live(), RendererContextPlane::max_contexts - 1u);
  CHECK_EQ(fixture.plane().reaping(), 1u);
  CHECK_STATUS(fixture.create(RendererContextPlane::max_contexts + 1u, "test"), Status::no_space);
  fixture.plane().take_answers();
  CHECK_EQ(fixture.plane().reaping(), 0u);
  for (std::uint32_t id = 2u; id <= RendererContextPlane::max_contexts; id++) {
      CHECK_STATUS(fixture.plane().destroy(id), Status::ok);
      fixture.plane().take_answers();
  }
  CHECK_EQ(fixture.plane().live(), 0u);
  CHECK_EQ(fixture.plane().reaping(), 0u); }

TEST(renderer_context_plane_destroy, tells_the_renderer_unless_the_context_was_lost)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.plane().destroy(3u), Status::not_found);
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.create(4u, "test"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok);
  CHECK_STATUS(fixture.plane().destroy(3u), Status::ok);
  CHECK(!fixture.plane().holds(3u));
  CHECK(!fixture.renderer_plane().holds(3u));
  CHECK_EQ(fixture.qemu().live_doorbells(), 0u);
  fixture.plane().take_answers();
  CHECK_EQ(fixture.plane().reaping(), 0u);
  fixture.peer().fall_silent();
  CHECK_STATUS(fixture.plane().destroy(4u), Status::ok);
  CHECK(!fixture.plane().holds(4u));
  CHECK_EQ(fixture.plane().reaping(), 1u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  fixture.wait(RendererContextPlane::answer_patience_ns);
  fixture.plane().take_answers();
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK_EQ(fixture.plane().epoch(), 2u);
  CHECK_EQ(fixture.plane().reaping(), 0u);
  fixture.plane().take_answers();
  CHECK_STATUS(fixture.create(6u, "test"), Status::ok);
  CHECK_STATUS(fixture.bind(6u, setup(7u)), Status::ok);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  const std::uint32_t sent = fixture.peer().delivered();
  CHECK_STATUS(fixture.plane().destroy(6u), Status::ok);
  CHECK_EQ(fixture.peer().delivered(), sent);
  CHECK_EQ(fixture.plane().live(), 0u); }

namespace {

av::ContextSetup lane_setup(std::uint32_t lane, std::uint32_t session)
{
    return av::ContextSetup(av::ProtocolVersion(av::ProtocolVersion::current_major, 0u), av::SubApi::d3d,
                            first_lane_blob + 2u * lane, 12u, first_lane_blob + 2u * lane + 1u,
                            first_lane_doorbell + lane, 0u, av::GlContextOptions().sharing(session));
}

}

TEST(renderer_context_plane_bind, a_context_shares_only_what_the_renderer_s_table_lets_it_share)
{ Fixture fixture(true, with_d3d);
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  fixture.lane_rings(1u);
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.create(4u, "test"), Status::ok);
  CHECK_STATUS(fixture.create(first_lane, "test"), Status::ok);
  const av::ContextSetup gl_lane(av::ProtocolVersion(av::ProtocolVersion::current_major, 0u), av::SubApi::opengl,
                                 first_lane_blob, 12u, first_lane_blob + 1u, first_lane_doorbell, 0u,
                                 av::GlContextOptions(3u, 3u, av::GlContextOptions::Profile::core, 0u, 3u));
  CHECK_STATUS(fixture.bind(first_lane, gl_lane), Status::invalid_parameter);
  CHECK_STATUS(fixture.bind(3u, setup(5u, av::SubApi::opengl)), Status::ok);
  CHECK_STATUS(fixture.bind(4u, setup(6u, av::SubApi::vulkan, other_ring, other_fence)), Status::ok);
  CHECK_STATUS(fixture.bind(first_lane, lane_setup(0u, 4u)), Status::invalid_parameter);
  CHECK_STATUS(fixture.bind(first_lane, lane_setup(0u, 9u)), Status::invalid_parameter);
  CHECK_STATUS(fixture.bind(first_lane, lane_setup(0u, first_lane)), Status::invalid_parameter);
  CHECK(!fixture.plane().holds_doorbell(first_lane_doorbell));
  CHECK(!fixture.renderer_plane().holds_doorbell(first_lane_doorbell));
  CHECK_STATUS(fixture.bind(first_lane, gl_lane), Status::ok);
  CHECK(fixture.renderer_plane().holds_doorbell(first_lane_doorbell));
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_bind, a_direct3d_lane_is_bound_in_the_renderer_and_refused_past_the_lane_limit)
{ Fixture fixture(true, with_d3d);
  constexpr std::uint32_t lanes = av::context_capacity::lanes;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  fixture.lane_rings(lanes + 1u);
  CHECK_STATUS(fixture.create(3u, "session"), Status::ok);
  for (std::uint32_t lane = 0u; lane <= lanes; lane++) CHECK_STATUS(fixture.create(first_lane + lane, "lane"), Status::ok);
  CHECK_STATUS(fixture.bind(first_lane, lane_setup(0u, 3u)), Status::invalid_parameter);
  CHECK_STATUS(fixture.bind(3u, setup(5u, av::SubApi::d3d)), Status::ok);
  CHECK(fixture.session_published());
  for (std::uint32_t lane = 0u; lane < lanes; lane++) {
      CHECK_STATUS(fixture.bind(first_lane + lane, lane_setup(lane, 3u)), Status::ok);
      fixture.plane().take_answers();
      CHECK(fixture.plane().holds_doorbell(first_lane_doorbell + lane));
      CHECK(fixture.renderer_plane().holds_doorbell(first_lane_doorbell + lane));
  }
  CHECK_STATUS(fixture.bind(first_lane + lanes, lane_setup(lanes, 3u)), Status::invalid_parameter);
  CHECK_STATUS(fixture.bind(first_lane + lanes, lane_setup(lanes, first_lane)), Status::invalid_parameter);
  CHECK(!fixture.plane().holds_doorbell(first_lane_doorbell + lanes));
  CHECK(!fixture.renderer_plane().holds_doorbell(first_lane_doorbell + lanes));
  CHECK_EQ(fixture.qemu().live_doorbells(), lanes + 1u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().alive());
  CHECK(fixture.plane().invariants_hold());
  for (std::uint32_t lane = 0u; lane <= lanes; lane++) {
      CHECK_STATUS(fixture.plane().destroy(first_lane + lane), Status::ok);
      fixture.plane().take_answers();
  } }

TEST(renderer_context_plane_export, a_display_read_waits_for_the_lane_batch_published_before_it_to_run)
{ Fixture fixture(true, with_d3d);
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.connect_interrupts();
  fixture.rings();
  fixture.lane_rings(1u);
  CHECK_STATUS(fixture.create(3u, "session"), Status::ok);
  CHECK_STATUS(fixture.create(first_lane, "lane"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u, av::SubApi::d3d)), Status::ok);
  CHECK(fixture.session_published());
  CHECK_STATUS(fixture.bind(first_lane, lane_setup(0u, 3u)), Status::ok);
  fixture.ops().hold();
  std::uint8_t command[av::CommandHeader::encoded_size] = {};
  static_cast<void>(av::CommandHeader(0x40005u, sizeof command, 0u).encode(command, sizeof command));
  av::GuestRing lane = fixture.lane_ring(0u);
  lane.write_batch(1u, command, sizeof command);
  lane.publish();
  CHECK(fixture.peer().host().ring_doorbell(first_lane_doorbell));
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.ops().waiting() == 0u; spins++) sched_yield();
  CHECK_EQ(fixture.ops().waiting(), 1u);
  std::atomic<bool> asked(false);
  std::thread       releaser([&fixture, &asked] {
      while (!asked.load()) sched_yield();
      for (std::uint32_t spins = 0u; spins < 200000u; spins++) sched_yield();
      fixture.ops().release();
  });
  const std::uint32_t logged = fixture.peer().host().logged();
  asked.store(true);
  AvExportedImage image = {};
  CHECK(!fixture.plane().export_image(uuid, 0x77u, image));
  const std::uint32_t executed = fixture.ops().executed_at_last_export();
  releaser.join();
  CHECK_EQ(fixture.ops().exports(), 1u);
  CHECK_EQ(executed, 1u);
  CHECK_EQ(fixture.peer().host().logged(), logged);
  CHECK(fixture.raised_in_renderer(first_lane_doorbell));
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u); }

TEST(renderer_context_plane_bind, a_guest_s_lane_setup_is_answered_as_the_renderer_s_table_decides)
{ Fixture fixture(true, with_d3d);
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.connect_interrupts();
  fixture.rings();
  fixture.lane_rings(2u);
  GuestCreates guest(fixture.qemu(), fixture.plane(), with_d3d);
  const auto   answered = [&fixture, &guest](const av::GpuRequestBuilder &built, bool submit) {
      av::MockRequest request(built.bytes(), built.size());
      if (submit) guest.submit(request);
      else guest.create(request);
      for (std::uint32_t round = 0u; round < 4u && !request.answered(); round++) fixture.plane().take_answers();
      return request.answered() ? request.response_type() : 0u;
  };
  CHECK_EQ(answered(ctx_create(3u), false), ok_nodata);
  CHECK_EQ(answered(ctx_submit(3u, setup(5u, av::SubApi::d3d)), true), ok_nodata);
  CHECK(fixture.session_published());
  CHECK_EQ(answered(ctx_create(first_lane), false), ok_nodata);
  CHECK_EQ(answered(ctx_create(first_lane + 1u), false), ok_nodata);
  CHECK_EQ(answered(ctx_submit(first_lane, lane_setup(0u, 3u)), true), ok_nodata);
  CHECK(fixture.renderer_plane().holds_doorbell(first_lane_doorbell));
  CHECK_EQ(answered(ctx_submit(first_lane + 1u, lane_setup(1u, first_lane)), true), err_invalid_parameter);
  CHECK(!fixture.plane().holds_doorbell(first_lane_doorbell + 1u));
  CHECK(!fixture.renderer_plane().holds_doorbell(first_lane_doorbell + 1u));
  CHECK_EQ(guest.held(), 0u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_bind, a_context_on_a_doorbell_the_renderer_has_no_interrupt_line_for_is_not_bound)
{ Fixture fixture(true, with_d3d);
  const av::CapsetInfo all(av::ProtocolVersion(av::ProtocolVersion::current_major, av::ProtocolVersion::current_minor),
                           with_d3d, av::context_capacity::contexts, 12u, 24u, 0u,
                           av::GpuIdentity(0x1002u, 0x7550u, av::GpuIdentity::discrete_gpu, uuid, 1u, 1u, "mock gpu"));
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.connect_interrupts();
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "session"), Status::ok);
  CHECK_STATUS(fixture.replies().bind(3u, setup(lines, av::SubApi::d3d), all), Status::invalid_parameter);
  CHECK(!fixture.plane().holds_doorbell(lines));
  CHECK(!fixture.renderer_plane().holds_doorbell(lines));
  CHECK_EQ(fixture.qemu().live_doorbells(), 0u);
  CHECK_STATUS(fixture.replies().bind(3u, setup(lines - 1u, av::SubApi::d3d), all), Status::ok);
  CHECK(fixture.renderer_plane().holds_doorbell(lines - 1u));
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_lanes, a_lane_batch_completes_only_once_the_executor_has_waited_for_its_gpu_work)
{ Fixture fixture(true, with_d3d);
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.connect_interrupts();
  fixture.rings();
  fixture.lane_rings(1u);
  CHECK_STATUS(fixture.create(3u, "session"), Status::ok);
  CHECK_STATUS(fixture.create(first_lane, "lane"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u, av::SubApi::d3d)), Status::ok);
  CHECK(fixture.session_published());
  CHECK_STATUS(fixture.bind(first_lane, lane_setup(0u, 3u)), Status::ok);
  std::uint8_t command[av::CommandHeader::encoded_size] = {};
  static_cast<void>(av::CommandHeader(0x40005u, sizeof command, 0u).encode(command, sizeof command));
  fixture.ops().hold_awaits();
  av::GuestRing session(fixture.qemu().guest_ram(ram), 12u);
  session.write_batch(1u, command, sizeof command);
  session.publish();
  CHECK(fixture.peer().host().ring_doorbell(5u));
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.page().completed_fence() == 0u; spins++) sched_yield();
  CHECK_EQ(fixture.page().completed_fence(), 1u);
  CHECK_EQ(fixture.ops().awaits_waiting(), 0u);
  av::GuestRing lane = fixture.lane_ring(0u);
  lane.write_batch(1u, command, sizeof command);
  lane.publish();
  CHECK(fixture.peer().host().ring_doorbell(first_lane_doorbell));
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.ops().awaits_waiting() == 0u; spins++) sched_yield();
  CHECK_EQ(fixture.ops().awaits_waiting(), 1u);
  CHECK_EQ(fixture.ops().executed(), 2u);
  for (std::uint32_t spins = 0u; spins < 200000u; spins++) sched_yield();
  CHECK_EQ(fixture.page(lane_offset + 0x2000u).completed_fence(), 0u);
  CHECK_EQ(fixture.peer().host().raised(first_lane_doorbell), 0u);
  fixture.ops().release_awaits();
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.page(lane_offset + 0x2000u).completed_fence() == 0u; spins++)
      sched_yield();
  CHECK_EQ(fixture.page(lane_offset + 0x2000u).completed_fence(), 1u);
  CHECK(fixture.raised_in_renderer(first_lane_doorbell));
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u); }

TEST(renderer_context_plane_export, a_display_read_that_gives_up_on_a_lane_says_so_once)
{ Fixture fixture(true, with_d3d);
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.connect_interrupts();
  fixture.rings();
  fixture.lane_rings(1u);
  CHECK_STATUS(fixture.create(3u, "session"), Status::ok);
  CHECK_STATUS(fixture.create(first_lane, "lane"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u, av::SubApi::d3d)), Status::ok);
  CHECK(fixture.session_published());
  CHECK_STATUS(fixture.bind(first_lane, lane_setup(0u, 3u)), Status::ok);
  fixture.ops().hold();
  std::uint8_t command[av::CommandHeader::encoded_size] = {};
  static_cast<void>(av::CommandHeader(0x40005u, sizeof command, 0u).encode(command, sizeof command));
  av::GuestRing lane = fixture.lane_ring(0u);
  lane.write_batch(1u, command, sizeof command);
  lane.publish();
  CHECK(fixture.peer().host().ring_doorbell(first_lane_doorbell));
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.ops().waiting() == 0u; spins++) sched_yield();
  CHECK_EQ(fixture.ops().waiting(), 1u);
  MockHost         &renderer = fixture.peer().host();
  const std::uint32_t logged = renderer.logged();
  std::atomic<bool> reading(true);
  std::thread       clock([&renderer, &reading] {
      while (reading.load()) {
          for (std::uint32_t spins = 0u; spins < 20000u; spins++) sched_yield();
          renderer.set_clock(renderer.peek_clock() + 300000000u);
      }
  });
  AvExportedImage image = {};
  CHECK(!fixture.plane().export_image(uuid, 0x77u, image));
  CHECK(!fixture.plane().export_image(uuid, 0x77u, image));
  reading.store(false);
  clock.join();
  CHECK_EQ(fixture.ops().exports(), 2u);
  CHECK_EQ(fixture.ops().executed_at_last_export(), 0u);
  CHECK_EQ(renderer.logged(), logged + 1u);
  CHECK(std::strstr(renderer.last_log(), "read the surface before the ring had run") != nullptr);
  fixture.ops().release();
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.page(lane_offset + 0x2000u).completed_fence() == 0u; spins++)
      sched_yield();
  CHECK_EQ(fixture.page(lane_offset + 0x2000u).completed_fence(), 1u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u); }

TEST(renderer_context_plane_lanes, a_lane_batch_runs_only_after_its_session_ran_what_it_follows_and_completes_once_it_ran)
{ Fixture fixture(true, with_d3d);
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.connect_interrupts();
  fixture.rings();
  fixture.lane_rings(1u);
  CHECK_STATUS(fixture.create(3u, "session"), Status::ok);
  CHECK_STATUS(fixture.create(first_lane, "lane"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u, av::SubApi::d3d)), Status::ok);
  CHECK(fixture.session_published());
  CHECK_STATUS(fixture.bind(first_lane, lane_setup(0u, 3u)), Status::ok);
  std::uint8_t command[av::CommandHeader::encoded_size] = {};
  static_cast<void>(av::CommandHeader(0x40005u, sizeof command, 0u).encode(command, sizeof command));
  av::GuestRing session(fixture.qemu().guest_ram(ram), 12u);
  av::GuestRing lane = fixture.lane_ring(0u);
  session.write_batch(1u, command, sizeof command);
  lane.write_batch(1u, command, sizeof command, session.tail());
  lane.publish();
  CHECK(fixture.peer().host().ring_doorbell(first_lane_doorbell));
  for (std::uint32_t spins = 0u; spins < 200000u; spins++) sched_yield();
  CHECK_EQ(fixture.ops().executed(), 0u);
  CHECK_EQ(fixture.page(lane_offset + 0x2000u).completed_fence(), 0u);
  fixture.ops().hold();
  session.publish();
  CHECK(fixture.peer().host().ring_doorbell(5u));
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.ops().waiting() == 0u; spins++) sched_yield();
  for (std::uint32_t spins = 0u; spins < 200000u; spins++) sched_yield();
  CHECK_EQ(fixture.ops().waiting(), 1u);
  CHECK_EQ(fixture.ops().executed(), 0u);
  CHECK_EQ(fixture.page().completed_fence(), 0u);
  CHECK_EQ(fixture.page(lane_offset + 0x2000u).completed_fence(), 0u);
  fixture.ops().release();
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.page(lane_offset + 0x2000u).completed_fence() == 0u; spins++)
      sched_yield();
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.page().completed_fence() == 0u; spins++) sched_yield();
  CHECK_EQ(fixture.page(lane_offset + 0x2000u).completed_fence(), 1u);
  CHECK_EQ(fixture.page().completed_fence(), 1u);
  CHECK_EQ(fixture.ops().executed(), 2u);
  CHECK(!fixture.page(lane_offset + 0x2000u).faulted());
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u); }

TEST(renderer_context_plane_renderer_lost, reports_every_bound_context_lost_and_replays_everything)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.connect_interrupts();
  fixture.rings();
  CHECK_STATUS(fixture.guest_blob(9u, 0x8000u, 0x1000u), Status::ok);
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.create(4u, "test"), Status::ok);
  CHECK_STATUS(fixture.create(8u, "test"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok);
  CHECK_STATUS(fixture.bind(4u, setup(6u, av::SubApi::vulkan, other_ring, other_fence)), Status::ok);
  av::GuestRing guest(fixture.qemu().guest_ram(ram), 12u);
  guest.write_batch(1u, 8u);
  guest.publish();
  CHECK(fixture.peer().host().ring_doorbell(5u));
  CHECK(fixture.raised_in_renderer(5u));
  CHECK_EQ(fixture.page().completed_fence(), 1u);
  const std::uint64_t progress = fixture.page().progress();

  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  const av::FencePage first = fixture.page();
  CHECK(first.faulted());
  CHECK_EQ(first.fault_code(), 7u);
  CHECK_EQ(first.completed_fence(), 1u);
  CHECK_EQ(first.progress(), progress + 1u);
  const av::FencePage second = fixture.page(other_fence_offset);
  CHECK(second.faulted());
  CHECK_EQ(second.completed_fence(), 0u);
  CHECK_EQ(second.progress(), 1u);
  CHECK_EQ(fixture.qemu().raised(5u), 1u);
  CHECK_EQ(fixture.qemu().raised(6u), 1u);
  CHECK_EQ(fixture.qemu().live_doorbells(), 0u);
  CHECK(fixture.plane().holds_doorbell(5u));
  CHECK_EQ(fixture.plane().live(), 3u);

  fixture.plane().take_answers();
  CHECK(fixture.plane().alive());
  CHECK_EQ(fixture.plane().epoch(), 2u);
  CHECK_EQ(fixture.qemu().renderer_starts(), 2u);
  CHECK_EQ(fixture.peer().generation(), 2u);
  CHECK(fixture.peer().service().ready());
  CHECK_EQ(fixture.peer().memory().count(), 1u);
  CHECK(fixture.renderer_blobs().contains(ring));
  CHECK(fixture.renderer_blobs().contains(fence));
  CHECK(fixture.renderer_blobs().contains(other_ring));
  CHECK(fixture.renderer_blobs().contains(other_fence));
  CHECK(fixture.renderer_blobs().contains(9u));
  CHECK_EQ(fixture.renderer_blobs().live(), 5u);
  CHECK_EQ(fixture.peer().resources().interrupt_lines(), lines);
  CHECK(fixture.peer().host().fence_interrupts_connected());
  CHECK_EQ(fixture.renderer_plane().live(), 0u);
  CHECK_EQ(fixture.qemu().live_descriptors(), 0u);
  CHECK(fixture.plane().invariants_hold());
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::invalid_state);
  CHECK_STATUS(fixture.plane().destroy(3u), Status::ok);
  CHECK(!fixture.plane().holds_doorbell(5u));
  av::GuestRing(fixture.qemu().guest_ram(ram), 12u);
  CHECK_STATUS(fixture.create(10u, "test"), Status::ok);
  CHECK_STATUS(fixture.bind(10u, setup(5u)), Status::ok);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  fixture.qemu().fail_renderer_start_at(1u);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  CHECK(!fixture.plane().alive());
  CHECK_EQ(fixture.plane().epoch(), 2u);
  CHECK_EQ(fixture.qemu().raised(5u), 2u);
  fixture.plane().renderer_lost();
  CHECK_EQ(fixture.qemu().raised(5u), 2u);
  CHECK_STATUS(fixture.create(11u, "test"), Status::invalid_state);
  CHECK_STATUS(fixture.bind(10u, setup(5u)), Status::invalid_state); }

TEST(renderer_context_plane_renderer_lost, stops_restarting_a_renderer_that_keeps_dying)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  for (std::uint32_t loss = 0u; loss < RendererContextPlane::max_losses; loss++) {
      fixture.qemu().renderer_gone();
      fixture.plane().renderer_lost();
      fixture.plane().take_answers();
      CHECK(fixture.plane().alive());
  }
  CHECK_EQ(fixture.qemu().renderer_starts(), RendererContextPlane::max_losses + 1u);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  CHECK(!fixture.plane().alive());
  CHECK_EQ(fixture.qemu().renderer_starts(), RendererContextPlane::max_losses + 1u);
  CHECK(std::strstr(fixture.qemu().last_log(), "keeps dying") != nullptr);
  CHECK(fixture.plane().invariants_hold());
  fixture.wait(RendererContextPlane::loss_window_ns);
  fixture.plane().renderer_lost();
  CHECK(!fixture.plane().alive());
  CHECK_STATUS(fixture.create(3u, "test"), Status::invalid_state); }

TEST(renderer_context_plane_renderer_lost, a_death_a_whole_window_after_the_others_is_restarted)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  for (std::uint32_t loss = 0u; loss < RendererContextPlane::max_losses; loss++) {
      fixture.qemu().renderer_gone();
      fixture.plane().renderer_lost();
      fixture.plane().take_answers();
  }
  fixture.wait(RendererContextPlane::loss_window_ns);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  fixture.plane().take_answers();
  CHECK(fixture.plane().alive());
  CHECK_EQ(fixture.qemu().renderer_starts(), RendererContextPlane::max_losses + 2u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_renderer_lost, a_death_a_nanosecond_inside_the_window_still_counts)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  for (std::uint32_t loss = 0u; loss < RendererContextPlane::max_losses; loss++) {
      fixture.qemu().renderer_gone();
      fixture.plane().renderer_lost();
      fixture.plane().take_answers();
  }
  fixture.wait(RendererContextPlane::loss_window_ns - 1u);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  CHECK(!fixture.plane().alive());
  CHECK_EQ(fixture.qemu().renderer_starts(), RendererContextPlane::max_losses + 1u); }

TEST(renderer_context_plane_blobs, mirrors_guest_blobs_and_their_release)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.qemu().guest_ram(ram + 0x8000u)[0] = 0x3Cu;
  CHECK_STATUS(fixture.guest_blob(20u, 0x8000u, 0x1000u), Status::ok);
  CHECK_STATUS(fixture.guest_blob(21u, 0x9000u, 0x1000u), Status::ok);
  CHECK(fixture.renderer_blobs().contains(20u));
  CHECK(fixture.renderer_blobs().contains(21u));
  av::BlobWindow pages;
  CHECK_STATUS(fixture.renderer_blobs().backing(20u, pages), Status::ok);
  std::uint64_t bytes = 0u;
  CHECK(pages.extent(0u, bytes) == fixture.qemu().guest_ram(ram + 0x8000u));
  CHECK_EQ(bytes, 0x1000u);
  CHECK_EQ(fixture.peer().resources().live_descriptors(), 1u);
  CHECK_EQ(fixture.qemu().live_descriptors(), 0u);
  fixture.release(20u);
  CHECK(!fixture.renderer_blobs().contains(20u));
  CHECK(fixture.renderer_blobs().contains(21u));
  fixture.release(21u);
  CHECK(!fixture.renderer_blobs().contains(21u));
  const std::uint32_t sent = fixture.peer().delivered();
  fixture.plane().blob_released(99u);
  CHECK_EQ(fixture.peer().delivered(), sent);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_shared, a_guest_release_reaches_the_renderer_s_executor)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  const std::uint32_t before = fixture.ops().shared_releases();
  fixture.plane().shared_released(nullptr, 0x2Au);
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.ops().shared_releases() == before; spins++)
      sched_yield();
  CHECK_EQ(fixture.ops().shared_releases(), before + 1u);
  CHECK(fixture.ops().last_shared_release() == 0x2Au);
  CHECK(fixture.ops().last_domain() != 0u);
  CHECK(fixture.plane().alive());
  fixture.plane().shared_released(nullptr, 0u);
  for (std::uint32_t spins = 0u; spins < 50000000u && fixture.ops().shared_releases() == before + 1u; spins++)
      sched_yield();
  CHECK_EQ(fixture.ops().shared_releases(), before + 2u);
  CHECK(fixture.ops().last_shared_release() == 0u); }

TEST(renderer_context_plane_shared, a_release_with_no_renderer_is_told_to_nobody)
{ Fixture fixture;
  const std::uint32_t sent = fixture.peer().delivered();
  fixture.plane().shared_released(nullptr, 0x2Au);
  CHECK_EQ(fixture.peer().delivered(), sent);
  CHECK_EQ(fixture.ops().shared_releases(), 0u); }

TEST(renderer_context_plane_shared, a_release_the_renderer_cannot_take_gives_it_up)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.qemu().kill_renderer();
  CHECK_EQ(fixture.plane().epoch(), 1u);
  fixture.plane().shared_released(nullptr, 0x2Au);
  CHECK_EQ(fixture.plane().epoch(), 2u);
  CHECK_EQ(fixture.qemu().renderer_starts(), 2u);
  fixture.plane().take_answers();
  CHECK(fixture.plane().alive());
  CHECK(std::strstr(fixture.qemu().last_log(), "did not answer") != nullptr);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_blobs, blobs_made_before_the_start_are_told_at_the_start)
{ Fixture fixture;
  CHECK_STATUS(fixture.guest_blob(20u, 0x8000u, 0x1000u), Status::ok);
  CHECK_STATUS(fixture.guest_blob(22u, 0x9000u, 0x1000u), Status::ok);
  fixture.release(22u);
  CHECK_EQ(fixture.peer().delivered(), 0u);
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK(fixture.renderer_blobs().contains(20u));
  CHECK(!fixture.renderer_blobs().contains(22u));
  CHECK_EQ(fixture.renderer_blobs().live(), 1u); }

TEST(renderer_context_plane_blobs, a_blob_outside_every_region_is_left_out_and_the_renderer_goes_on)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.qemu().add_guest_ram(0x800000u, 0x1000u);
  av::GpuRequestBuilder entries(0u);
  entries.u64(0x800000u).u32(0x1000u).u32(0u);
  av::MockRequest    mock(entries.bytes(), entries.size());
  av::ControlRequest request(fixture.qemu(), &mock);
  CHECK_STATUS(fixture.blobs().create_guest(30u, 0x1000u, request, 24u, 1u), Status::ok);
  fixture.plane().blob_created(30u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK_EQ(fixture.qemu().renderer_starts(), 1u);
  CHECK(fixture.plane().alive());
  CHECK(!fixture.renderer_blobs().contains(30u));
  CHECK(std::strstr(fixture.qemu().last_log(), "not given to it") != nullptr);
  const std::uint32_t delivered = fixture.peer().delivered();
  fixture.release(30u);
  CHECK_EQ(fixture.peer().delivered(), delivered);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_blobs, announcing_a_blob_the_table_does_not_hold_leaves_it_out)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.plane().blob_created(77u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().alive());
  fixture.plane().blob_released(77u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_blobs, a_start_skips_a_blob_it_cannot_tell_and_tells_the_rest)
{ Fixture fixture;
  fixture.qemu().add_guest_ram(0x800000u, 0x1000u);
  av::GpuRequestBuilder entries(0u);
  entries.u64(0x800000u).u32(0x1000u).u32(0u);
  av::MockRequest    mock(entries.bytes(), entries.size());
  av::ControlRequest request(fixture.qemu(), &mock);
  CHECK_STATUS(fixture.blobs().create_guest(30u, 0x1000u, request, 24u, 1u), Status::ok);
  fixture.plane().blob_created(30u);
  CHECK_STATUS(fixture.guest_blob(20u, 0x8000u, 0x1000u), Status::ok);
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK(fixture.plane().alive());
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(!fixture.renderer_blobs().contains(30u));
  CHECK(fixture.renderer_blobs().contains(20u)); }

TEST(renderer_context_plane_blobs, a_release_that_cannot_be_sent_ends_the_renderer)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK_STATUS(fixture.guest_blob(20u, 0x8000u, 0x1000u), Status::ok);
  CHECK_STATUS(fixture.guest_blob(21u, 0x9000u, 0x1000u), Status::ok);
  fixture.qemu().renderer_gone();
  fixture.release(20u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  fixture.plane().take_answers();
  CHECK(fixture.plane().alive());
  CHECK_EQ(fixture.plane().epoch(), 2u);
  CHECK(!fixture.renderer_blobs().contains(20u));
  CHECK(fixture.renderer_blobs().contains(21u)); }

TEST(renderer_context_plane_blobs, remembers_every_blob_it_is_told_of_and_forgets_each_on_release)
{ Fixture fixture;
  constexpr std::uint32_t count = 1100u;
  for (std::uint32_t id = 1u; id <= count; id++) fixture.plane().blob_created(id);
  char            bytes[256];
  av::StateWriter writer(bytes, sizeof bytes);
  fixture.plane().report(writer);
  CHECK(std::strstr(writer.dump(), "blobs=1100") != nullptr);
  CHECK(fixture.plane().invariants_hold());
  for (std::uint32_t id = 1u; id <= count; id++) fixture.plane().blob_released(id);
  char            after[256];
  av::StateWriter reported(after, sizeof after);
  fixture.plane().report(reported);
  CHECK(std::strstr(reported.dump(), "blobs=0") != nullptr);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_interrupts, follows_the_guests_interrupts_on_and_off)
{ Fixture fixture;
  fixture.connect_interrupts();
  CHECK_EQ(fixture.peer().delivered(), 0u);
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK_EQ(fixture.peer().resources().interrupt_lines(), lines);
  CHECK(fixture.peer().host().fence_interrupts_connected());
  CHECK_EQ(fixture.qemu().live_descriptors(), 0u);
  fixture.plane().interrupts_changed(false);
  CHECK_EQ(fixture.peer().resources().interrupt_lines(), 0u);
  CHECK(!fixture.peer().host().fence_interrupts_connected());
  fixture.plane().interrupts_changed(true);
  CHECK_EQ(fixture.peer().resources().interrupt_lines(), lines);
  fixture.qemu().renderer_gone();
  fixture.plane().interrupts_changed(false);
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK_EQ(fixture.plane().epoch(), 2u);
  CHECK_EQ(fixture.peer().resources().interrupt_lines(), 0u);
  CHECK(!fixture.peer().host().fence_interrupts_connected());
  fixture.plane().take_answers();
  fixture.qemu().renderer_gone();
  fixture.plane().interrupts_changed(true);
  CHECK_EQ(fixture.plane().epoch(), 3u);
  fixture.plane().take_answers();
  CHECK_EQ(fixture.peer().resources().interrupt_lines(), lines); }

TEST(renderer_context_plane_export_image, keeps_each_slots_dma_buf_until_the_image_changes)
{ Fixture fixture;
  fixture.ops().editable().export_image = &export_published;
  AvExportedImage image = {};
  CHECK(!fixture.plane().export_image(uuid, 0x77u, image));
  CHECK_STATUS(fixture.start(), Status::ok);
  const int executor_image = fresh_descriptor();
  published = Published{true, AvExportedImage{executor_image, 0u, 64u, 32u, 256u, 16u, 0x34325258u, 0u, 5u}};
  CHECK(fixture.plane().export_image(uuid, 0x77u, image));
  CHECK(image.fd >= 0);
  CHECK(image.fd != executor_image);
  CHECK(fixture.qemu().descriptor_open(image.fd));
  CHECK_EQ(image.slot, 0u);
  CHECK_EQ(image.width, 64u);
  CHECK_EQ(image.height, 32u);
  CHECK_EQ(image.stride, 256u);
  CHECK_EQ(image.offset, 16u);
  CHECK_EQ(image.fourcc, 0x34325258u);
  CHECK_EQ(image.modifier, 5u);
  CHECK_EQ(fixture.qemu().live_descriptors(), 1u);
  const int held = image.fd;
  AvExportedImage again = {};
  CHECK(fixture.plane().export_image(uuid, 0x77u, again));
  CHECK_EQ(again.fd, held);
  CHECK_EQ(fixture.qemu().live_descriptors(), 1u);
  published.image.height = 48u;
  CHECK(fixture.plane().export_image(uuid, 0x77u, again));
  CHECK_EQ(again.height, 48u);
  CHECK(fixture.qemu().descriptor_open(again.fd));
  CHECK_EQ(fixture.qemu().live_descriptors(), 1u);
  published.image.slot = 1u;
  CHECK(fixture.plane().export_image(uuid, 0x77u, again));
  CHECK_EQ(again.slot, 1u);
  CHECK_EQ(fixture.qemu().live_descriptors(), 2u);
  published.found = false;
  CHECK(!fixture.plane().export_image(uuid, 0x77u, again));
  CHECK_EQ(fixture.qemu().live_descriptors(), 2u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  CHECK_EQ(fixture.qemu().live_descriptors(), 0u);
  fixture.plane().take_answers();
  fixture.peer().fall_silent();
  CHECK(!fixture.plane().export_image(uuid, 0x77u, again));
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK_EQ(fixture.plane().epoch(), 3u);
  ::close(executor_image);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_export_image, a_garbled_answer_or_an_image_never_sent_shows_nothing)
{ MockHost qemu;
  av::ScriptedRendererPeer peer(qemu);
  av::BlobTable blobs(qemu);
  av::FenceInterrupts interrupts(qemu);
  RendererContextPlane plane(qemu, blobs, interrupts);
  static std::uint8_t region[0x1000];
  qemu.add_guest_region(0u, region, sizeof region);
  qemu.connect_renderer(peer);
  CHECK_STATUS(plane.configure(renderer_path, executor_path), Status::ok);
  CHECK_STATUS(plane.start(uuid, capset()), Status::ok);
  std::uint8_t datagram[av::RendererMessageHeader::encoded_size + av::ExportedImageMessage::encoded_size] = {};
  CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::exported_image,
                                         av::ExportedImageMessage::encoded_size, 3u)
                   .encode(datagram, sizeof datagram),
               Status::ok);
  CHECK_STATUS(av::ExportedImageMessage(false, 1u, 64u, 32u, 256u, 0u, 0x34325258u, 0u)
                   .encode(datagram + av::RendererMessageHeader::encoded_size, av::ExportedImageMessage::encoded_size),
               Status::ok);
  peer.queue(datagram, sizeof datagram, 0u);
  AvExportedImage image = {};
  CHECK(!plane.export_image(uuid, 0x77u, image));
  CHECK_EQ(qemu.renderer_kills(), 0u);
  CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::exported_image,
                                         av::ExportedImageMessage::encoded_size, 4u)
                   .encode(datagram, sizeof datagram),
               Status::ok);
  peer.queue(datagram, sizeof datagram, 1u);
  CHECK(!plane.export_image(uuid, 0x77u, image));
  CHECK_EQ(qemu.renderer_kills(), 1u);
  CHECK_EQ(qemu.live_descriptors(), 0u);
  plane.take_answers();
  CHECK(plane.alive());
  CHECK_EQ(plane.epoch(), 2u);
  CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::exported_image,
                                         av::ExportedImageMessage::encoded_size, 7u)
                   .encode(datagram, sizeof datagram),
               Status::ok);
  datagram[av::RendererMessageHeader::encoded_size] = 2u;
  peer.queue(datagram, sizeof datagram, 0u);
  CHECK(!plane.export_image(uuid, 0x77u, image));
  CHECK_EQ(qemu.renderer_kills(), 2u);
  CHECK_EQ(qemu.live_descriptors(), 0u); }

TEST(renderer_context_plane_interrupts, lines_qemu_has_no_notifier_for_are_sent_absent)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.plane().interrupts_changed(true);
  CHECK_EQ(fixture.peer().resources().interrupt_lines(), 0u);
  CHECK(fixture.peer().host().fence_interrupts_connected());
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u); }

TEST(renderer_context_plane, reads_no_image)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  std::uint32_t pixels[4] = {};
  CHECK(!fixture.plane().read_image(uuid, 9u, pixels, 8u, 2u, 2u)); }

TEST(renderer_context_plane, reads_no_staged_frame)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK(!fixture.plane().reads_frames());
  AvFrameView view = {};
  CHECK(!fixture.plane().map_frame(uuid, av::SurfacePoint(9u, 1u), 1u, view));
  CHECK(view.pixels == nullptr);
  fixture.plane().unmap_frame(uuid, av::SurfacePoint(9u, 1u)); }

TEST(renderer_context_plane, reports_its_renderer_and_what_it_holds)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK_STATUS(fixture.guest_blob(20u, 0x8000u, 0x1000u), Status::ok);
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  fixture.plane().take_answers();
  char            bytes[256];
  av::StateWriter writer(bytes, sizeof bytes);
  fixture.plane().report(writer);
  CHECK(std::strcmp(writer.dump(), "renderer/0 alive=true epoch=2 losses=1 blobs=1 held_creates=0 asked_creates=0 contexts=1\n"
                                  "contexts/0 live=1\n"
                                  "contexts/0/context/3 name=test") == 0); }

TEST(renderer_context_plane_invariants, each_broken_promise_is_seen)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK(fixture.plane().invariants_hold());
  RendererContextPlaneProbe::count_losses(fixture.plane(), RendererContextPlane::max_losses + 1u);
  CHECK(!fixture.plane().invariants_hold());
  RendererContextPlaneProbe::count_losses(fixture.plane(), RendererContextPlane::max_losses);
  CHECK(fixture.plane().invariants_hold());
  RendererContextPlaneProbe::unconfigure(fixture.plane());
  CHECK(!fixture.plane().invariants_hold()); }

TEST(renderer_context_plane, exports_no_surface)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK(!fixture.plane().exports_surfaces());
  AvExportedImage image = {};
  CHECK(!fixture.plane().export_surface(uuid, 9u, 0u, image));
  std::uint64_t writes = 1u;
  int           sync_fd = 1;
  CHECK(!fixture.plane().sync_surface(uuid, 9u, 0u, writes, sync_fd)); }

TEST(renderer_context_plane, owns_no_memory_domain_of_its_own_and_composes_nothing)
{ Fixture fixture;
  CHECK_EQ(fixture.plane().memory_domain(), 0u);
  CHECK(!fixture.plane().composes());
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK_EQ(fixture.plane().memory_domain(), 0u);
  CHECK(!fixture.plane().composes()); }

TEST(renderer_context_plane, exports_images_only_on_the_main_loop_that_owns_its_link)
{ Fixture fixture;
  CHECK(!fixture.plane().exports_off_main_loop()); }

TEST(renderer_context_plane_blobs, a_blob_with_no_id_is_kept_until_released_and_its_release_ends_the_renderer)
{ Fixture fixture;
  fixture.plane().blob_created(0u);
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK(fixture.plane().alive());
  fixture.plane().blob_released(0u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK_EQ(fixture.plane().epoch(), 2u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_blobs, a_blob_the_plane_has_no_room_to_remember_is_logged_and_left_out)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  for (std::uint32_t id = 20u; id < 28u; id++) CHECK_STATUS(fixture.guest_blob(id, 0x8000u + (id - 20u) * 0x1000u, 0x1000u), Status::ok);
  CHECK(fixture.renderer_blobs().contains(27u));
  av::GpuRequestBuilder entries(0u);
  entries.u64(ram + 0x9000u).u32(0x1000u).u32(0u);
  av::MockRequest    mock(entries.bytes(), entries.size());
  av::ControlRequest request(fixture.qemu(), &mock);
  CHECK_STATUS(fixture.blobs().create_guest(40u, 0x1000u, request, 24u, 1u), Status::ok);
  fixture.qemu().fail_allocation_at(1u);
  fixture.plane().blob_created(40u);
  CHECK(fixture.plane().alive());
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(!fixture.renderer_blobs().contains(40u));
  CHECK(std::strstr(fixture.qemu().last_log(), "no memory to give a blob") != nullptr);
  CHECK(fixture.plane().invariants_hold());
  fixture.blobs().release_all(); }

TEST(renderer_context_plane_blobs, a_renderer_that_is_gone_when_a_blob_is_told_is_given_up_on)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.qemu().renderer_gone();
  CHECK_STATUS(fixture.guest_blob(20u, 0x8000u, 0x1000u), Status::ok);
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK_EQ(fixture.plane().epoch(), 2u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_blobs, a_blob_in_more_runs_than_a_message_can_name_is_left_out_and_the_renderer_goes_on)
{ MockHost                 qemu;
  MockExecutorOps          ops(both);
  av::LoopbackRendererPeer peer(qemu, ops.table());
  av::BlobTable            blobs(qemu);
  av::FenceInterrupts      interrupts(qemu);
  RendererContextPlane     plane(qemu, blobs, interrupts);
  constexpr std::uint64_t  step = 0x1000u;
  constexpr std::uint64_t  runs = av::GuestBlobMessage::max_extents + 1u;
  constexpr std::uint64_t  size = runs * step;
  qemu.add_guest_ram(0x10000000u, size);
  qemu.add_guest_region(0u, qemu.guest_ram(0x10000000u), size);
  qemu.set_hostmem_size(0x10000u);
  qemu.connect_renderer(peer);
  CHECK_STATUS(blobs.initialize(), Status::ok);
  CHECK_STATUS(interrupts.initialize(), Status::ok);
  CHECK_STATUS(plane.configure(renderer_path, executor_path), Status::ok);
  CHECK_STATUS(plane.initialize(), Status::ok);
  CHECK_STATUS(plane.start(uuid, capset()), Status::ok);
  qemu.split_guest_memory_every(step);
  av::GpuRequestBuilder entries(0u);
  entries.u64(0x10000000u).u32(static_cast<std::uint32_t>(size)).u32(0u);
  av::MockRequest    mock(entries.bytes(), entries.size());
  av::ControlRequest request(qemu, &mock);
  CHECK_STATUS(blobs.create_guest(20u, size, request, 24u, 1u), Status::ok);
  plane.blob_created(20u);
  CHECK(plane.alive());
  CHECK_EQ(qemu.renderer_kills(), 0u);
  CHECK(std::strstr(qemu.last_log(), "not given to it") != nullptr);
  plane.destroy_all();
  blobs.release_all(); }

TEST(renderer_context_plane_invariants, a_broken_blob_list_or_context_is_seen)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK_STATUS(fixture.guest_blob(20u, 0x8000u, 0x1000u), Status::ok);
  CHECK(fixture.plane().invariants_hold());
  RendererContextPlaneProbe::corrupt_mirrored(fixture.plane(), 12u);
  CHECK(!fixture.plane().invariants_hold());
  RendererContextPlaneProbe::corrupt_mirrored(fixture.plane(), 8u);
  CHECK(fixture.plane().invariants_hold());
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok);
  CHECK(fixture.plane().invariants_hold());
  RendererContextPlaneProbe::lose_context(fixture.plane(), 3u);
  CHECK(!fixture.plane().invariants_hold());
  RendererContextPlaneProbe::strand_context(fixture.plane(), 3u);
  CHECK(!fixture.plane().invariants_hold()); }

namespace {

class ScriptedPlane {
public:
    explicit ScriptedPlane(std::uint32_t regions)
        : peer_(qemu_), blobs_(qemu_), interrupts_(qemu_), plane_(qemu_, blobs_, interrupts_), replies_(qemu_, plane_)
    {
        qemu_.add_guest_ram(ram, ram_size);
        for (std::uint32_t region = 0u; region < regions; region++)
            qemu_.add_guest_region(region, qemu_.guest_ram(ram), ram_size);
        qemu_.set_hostmem_size(0x10000u);
        qemu_.connect_renderer(peer_);
        static_cast<void>(blobs_.initialize());
        static_cast<void>(interrupts_.initialize());
        static_cast<void>(plane_.configure(renderer_path, executor_path));
        static_cast<void>(plane_.initialize());
    }
    ~ScriptedPlane()
    {
        plane_.destroy_all();
        blobs_.release_all();
    }

    MockHost                         &qemu() { return qemu_; }
    av::ScriptedRendererPeer         &peer() { return peer_; }
    RendererContextPlane             &plane() { return plane_; }
    Status                            start() { return plane_.start(uuid, capset()); }
    Replies &replies() { return replies_; }
    Status   create(std::uint32_t id, const char *name) { return replies_.create(id, name); }
    Status   bind(std::uint32_t id, const av::ContextSetup &with) { return replies_.bind(id, with, capset()); }

    void blob(std::uint32_t id, std::uint64_t offset, std::uint32_t size = 0x1000u)
    {
        av::GpuRequestBuilder entries(0u);
        entries.u64(ram + offset).u32(size).u32(0u);
        av::MockRequest    mock(entries.bytes(), entries.size());
        av::ControlRequest request(qemu_, &mock);
        CHECK_STATUS(blobs_.create_guest(id, size, request, 24u, 1u), Status::ok);
        plane_.blob_created(id);
    }

private:
    MockHost                 qemu_;
    av::ScriptedRendererPeer peer_;
    av::BlobTable            blobs_;
    av::FenceInterrupts      interrupts_;
    RendererContextPlane     plane_;
    Replies                  replies_;
};

}

TEST(renderer_context_plane_start, a_renderer_lost_while_the_blobs_are_told_ends_the_start)
{ ScriptedPlane scripted(1u);
  scripted.blob(20u, 0x8000u);
  scripted.blob(21u, 0x9000u);
  scripted.blob(22u, 0xA000u);
  scripted.peer().die_on_delivery(3u);
  CHECK_STATUS(scripted.start(), Status::not_found);
  CHECK(!scripted.plane().alive());
  CHECK_EQ(scripted.qemu().renderer_kills(), 1u);
  CHECK_EQ(scripted.peer().delivered(), 3u); }

TEST(renderer_context_plane_start, a_region_the_host_cannot_hand_over_or_the_renderer_cannot_take_ends_the_start)
{ { ScriptedPlane failing(1u);
    failing.qemu().fail_guest_region_at(1u);
    CHECK_STATUS(failing.start(), Status::no_memory);
    CHECK(!failing.plane().alive());
    CHECK_EQ(failing.qemu().renderer_kills(), 1u);
    CHECK_EQ(failing.qemu().live_descriptors(), 0u); }
  { ScriptedPlane absurd(0u);
    absurd.qemu().add_guest_region(0x1000000u, absurd.qemu().guest_ram(ram), 0x1000u);
    CHECK_STATUS(absurd.start(), Status::invalid_parameter);
    CHECK(!absurd.plane().alive());
    CHECK_EQ(absurd.qemu().renderer_kills(), 1u);
    CHECK_EQ(absurd.qemu().live_descriptors(), 0u); }
  { ScriptedPlane dying(2u);
    dying.peer().die_on_delivery(2u);
    CHECK_STATUS(dying.start(), Status::not_found);
    CHECK(!dying.plane().alive());
    CHECK_EQ(dying.qemu().renderer_kills(), 1u);
    CHECK_EQ(dying.qemu().live_descriptors(), 0u); } }

TEST(renderer_context_plane_copy_surface, the_renderer_copies_between_the_surfaces_or_the_copy_is_refused)
{ Fixture fixture;
  fixture.ops().serve_copy(9u, 10u, true);
  CHECK_STATUS(fixture.start(), Status::ok);
  CHECK(fixture.plane().copies_surfaces());
  const AvCopyRegion regions[2] = {{0u, 0u, 0u, 0u, 4u, 4u}, {4u, 0u, 4u, 0u, 4u, 4u}};
  const auto         copied = [&fixture, &regions](std::uint64_t destination) {
      std::atomic<bool> done{false};
      bool              copies = false;
      std::thread       present([&] {
          copies = fixture.plane().copy_surface(uuid, av::SurfacePair(9u, destination), regions, 2u, copy_wait_ms);
          done = true;
      });
      CHECK(av::pump_main_loop(fixture.qemu(), [&fixture, &done] {
          fixture.peer().settle();
          fixture.plane().take_answers();
          return done.load();
      }));
      present.join();
      return copies;
  };
  CHECK(copied(10u));
  CHECK_EQ(fixture.ops().copies_taken(), 1u);
  CHECK_EQ(fixture.ops().copy_regions_taken(), 2u);
  CHECK(!copied(11u));
  CHECK_EQ(fixture.ops().copies_taken(), 2u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane, reads_no_surface_texture)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  AvFrameView view = {};
  CHECK(!fixture.plane().reads_surfaces());
  CHECK(!fixture.plane().map_surface(uuid, 9u, 50u, view));
  fixture.plane().unmap_surface(uuid, 9u); }

namespace {

constexpr std::uint64_t started_at = 1000u;
constexpr std::uint64_t waited_key = 0x99u;

class PostingPlane {
public:
    PostingPlane()
        : peer_(qemu_), blobs_(qemu_), interrupts_(qemu_), plane_(qemu_, blobs_, interrupts_), replies_(qemu_, plane_),
          region_{}
    {
        qemu_.add_guest_region(0u, region_, sizeof region_);
        qemu_.add_display_heads(2u);
        qemu_.connect_renderer(peer_);
        qemu_.set_clock(started_at);
    }
    ~PostingPlane() { plane_.destroy_all(); }

    MockHost                 &qemu() { return qemu_; }
    av::ScriptedRendererPeer &peer() { return peer_; }
    RendererContextPlane     &plane() { return plane_; }
    Replies &replies() { return replies_; }
    Status   create(std::uint32_t id, const char *name) { return replies_.create(id, name); }
    Status   bind(std::uint32_t id, const av::ContextSetup &with) { return replies_.bind(id, with, capset()); }

    Status start()
    {
        const Status configured = plane_.configure(renderer_path, executor_path);
        return configured == Status::ok ? plane_.start(uuid, capset()) : configured;
    }
    std::uint64_t key_at(std::uint32_t index) const
    {
        av::ExportImageMessage message;
        if (peer_.kind_at(index) != av::RendererMessageHeader::Kind::export_image ||
            message.decode(peer_.body_at(index), peer_.body_length_at(index), 0u) != Status::ok)
            return 0u;
        return message.key();
    }
    void answer_export(std::uint64_t sequence, bool fresh, std::uint32_t slot, std::uint32_t width,
                       std::uint32_t descriptors)
    {
        std::uint8_t datagram[av::RendererMessageHeader::encoded_size + av::ExportedImageMessage::encoded_size] = {};
        CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::exported_image,
                                               av::ExportedImageMessage::encoded_size, sequence)
                         .encode(datagram, sizeof datagram),
                     Status::ok);
        CHECK_STATUS(av::ExportedImageMessage(fresh, slot, width, 32u, width * 4u, 0u, 0x34325258u, 0u)
                         .encode(datagram + av::RendererMessageHeader::encoded_size,
                                 av::ExportedImageMessage::encoded_size),
                     Status::ok);
        peer_.queue(datagram, sizeof datagram, descriptors);
    }
    bool exchange_export()
    {
        answer_export(peer_.sequence_at(peer_.delivered() - 1u) + 1u, true, 1u, 32u, 1u);
        AvExportedImage image = {};
        return plane_.export_image(uuid, waited_key, image);
    }

private:
    MockHost                 qemu_;
    av::ScriptedRendererPeer peer_;
    av::BlobTable            blobs_;
    av::FenceInterrupts      interrupts_;
    RendererContextPlane     plane_;
    Replies                  replies_;
    alignas(4096) std::uint8_t region_[0x1000];
};

}

TEST(renderer_context_plane_post_export, one_export_per_head_is_in_flight_and_the_newest_key_asked_meanwhile_follows_its_answer)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  CHECK_EQ(rig.peer().delivered(), sent + 1u);
  CHECK_EQ(rig.key_at(sent), 0x10u);
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + RendererContextPlane::answer_patience_ns);
  CHECK_EQ(RendererContextPlane::answer_patience_ns, std::uint64_t{av::GpuResponse::patience_ms} * 1000000u);
  CHECK(rig.plane().post_export(uuid, 0u, 0x11u));
  CHECK(rig.plane().post_export(uuid, 0u, 0x12u));
  CHECK_EQ(rig.peer().delivered(), sent + 1u);
  CHECK(rig.plane().post_export(uuid, 1u, 0x20u));
  CHECK_EQ(rig.peer().delivered(), sent + 2u);
  CHECK_EQ(rig.key_at(sent + 1u), 0x20u);
  rig.answer_export(rig.peer().sequence_at(sent), true, 0u, 64u, 1u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().images_shown(0u), 1u);
  CHECK_EQ(rig.qemu().last_image(0u).width, 64u);
  CHECK_EQ(rig.qemu().last_image(0u).slot, 0u);
  CHECK_EQ(rig.qemu().images_shown(1u), 0u);
  CHECK_EQ(rig.peer().delivered(), sent + 3u);
  CHECK_EQ(rig.key_at(sent + 2u), 0x12u);
  rig.plane().take_answers();
  CHECK_EQ(rig.peer().delivered(), sent + 3u);
  rig.answer_export(rig.peer().sequence_at(sent + 1u), true, 1u, 96u, 1u);
  rig.answer_export(rig.peer().sequence_at(sent + 2u), false, 0u, 64u, 0u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().images_shown(1u), 1u);
  CHECK_EQ(rig.qemu().last_image(1u).width, 96u);
  CHECK_EQ(rig.qemu().images_shown(0u), 2u);
  CHECK_EQ(rig.peer().delivered(), sent + 3u);
  CHECK_EQ(rig.qemu().live_descriptors(), 2u);
  CHECK_EQ(rig.qemu().renderer_kills(), 0u);
  CHECK(rig.plane().invariants_hold()); }

TEST(renderer_context_plane_post_export, an_export_unanswered_for_as_long_as_the_guest_waits_ends_the_renderer)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  rig.qemu().set_clock(started_at + 2000u);
  CHECK(rig.plane().post_export(uuid, 1u, 0x20u));
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + RendererContextPlane::answer_patience_ns);
  rig.qemu().set_clock(started_at + RendererContextPlane::answer_patience_ns - 1u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().renderer_kills(), 0u);
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + RendererContextPlane::answer_patience_ns);
  rig.qemu().set_clock(started_at + RendererContextPlane::answer_patience_ns);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().renderer_kills(), 1u);
  rig.plane().take_answers();
  CHECK(rig.plane().alive());
  CHECK_EQ(rig.plane().epoch(), 2u);
  CHECK(rig.plane().invariants_hold());
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 0u, 0x11u));
  CHECK_EQ(rig.peer().delivered(), sent + 1u);
  CHECK_EQ(rig.key_at(sent), 0x11u); }

TEST(renderer_context_plane_post_export, the_deadline_follows_the_oldest_export_still_out)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  rig.qemu().set_clock(started_at + 2000u);
  CHECK(rig.plane().post_export(uuid, 1u, 0x20u));
  rig.answer_export(rig.peer().sequence_at(sent), true, 0u, 64u, 1u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + 2000u + RendererContextPlane::answer_patience_ns);
  rig.qemu().set_clock(started_at + 3000u);
  CHECK(rig.plane().post_export(uuid, 0u, 0x11u));
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + 2000u + RendererContextPlane::answer_patience_ns);
  rig.answer_export(rig.peer().sequence_at(sent + 1u), true, 1u, 64u, 1u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + 3000u + RendererContextPlane::answer_patience_ns);
  CHECK_EQ(rig.qemu().renderer_kills(), 0u); }

TEST(renderer_context_plane_post_export, an_answer_arriving_while_a_request_waits_is_taken_and_the_wait_goes_on)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  CHECK(rig.plane().post_export(uuid, 0u, 0x12u));
  rig.answer_export(rig.peer().sequence_at(sent), true, 0u, 64u, 1u);
  CHECK(rig.exchange_export());
  CHECK_EQ(rig.qemu().images_shown(0u), 1u);
  CHECK_EQ(rig.key_at(sent + 1u), waited_key);
  CHECK_EQ(rig.key_at(sent + 2u), 0x12u);
  CHECK_EQ(rig.qemu().renderer_kills(), 0u);
  CHECK(rig.plane().invariants_hold()); }

TEST(renderer_context_plane_post_export, an_answer_taken_while_a_request_waits_makes_the_renderer_due_at_once)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + RendererContextPlane::answer_patience_ns);
  rig.qemu().set_clock(started_at + 1000u);
  rig.answer_export(rig.peer().sequence_at(sent), true, 0u, 64u, 1u);
  CHECK(rig.exchange_export());
  CHECK_EQ(rig.qemu().images_shown(0u), 1u);
  CHECK(!rig.plane().exporting(0u));
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + 1000u);
  CHECK_EQ(rig.qemu().renderer_kills(), 0u);
  CHECK(rig.plane().invariants_hold()); }

TEST(renderer_context_plane_post_export, a_garbled_answer_ends_the_renderer_whether_a_request_waits_or_not)
{ { PostingPlane rig;
    CHECK_STATUS(rig.start(), Status::ok);
    const std::uint32_t sent = rig.peer().delivered();
    CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
    rig.answer_export(rig.peer().sequence_at(sent), true, 0u, 64u, 0u);
    rig.plane().take_answers();
    CHECK_EQ(rig.qemu().renderer_kills(), 1u);
    CHECK_EQ(rig.qemu().images_shown(0u), 0u);
    CHECK(rig.plane().invariants_hold()); }
  PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  rig.answer_export(rig.peer().sequence_at(sent), false, 0u, 64u, 2u);
  AvExportedImage image = {};
  CHECK(!rig.plane().export_image(uuid, waited_key, image));
  CHECK_EQ(rig.qemu().renderer_kills(), 1u);
  CHECK_EQ(rig.qemu().live_descriptors(), 0u); }

TEST(renderer_context_plane_post_export, a_descriptor_with_an_answer_that_uses_none_is_closed_and_ends_the_renderer)
{ const av::ExportedImageMessage unused[] = {av::ExportedImageMessage(),
                                             av::ExportedImageMessage(false, 0u, 64u, 32u, 256u, 0u, 0x34325258u, 0u)};
  for (const av::ExportedImageMessage &exported : unused) {
      PostingPlane rig;
      CHECK_STATUS(rig.start(), Status::ok);
      const std::uint32_t sent = rig.peer().delivered();
      CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
      std::uint8_t datagram[av::RendererMessageHeader::encoded_size + av::ExportedImageMessage::encoded_size] = {};
      CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::exported_image,
                                             av::ExportedImageMessage::encoded_size, rig.peer().sequence_at(sent))
                       .encode(datagram, sizeof datagram),
                   Status::ok);
      CHECK_STATUS(exported.encode(datagram + av::RendererMessageHeader::encoded_size,
                                   av::ExportedImageMessage::encoded_size),
                   Status::ok);
      rig.peer().queue(datagram, sizeof datagram, 1u);
      rig.plane().take_answers();
      CHECK_EQ(rig.qemu().images_shown(0u), 0u);
      CHECK_EQ(rig.qemu().renderer_kills(), 1u);
      CHECK_EQ(rig.qemu().live_descriptors(), 0u);
      CHECK(rig.plane().invariants_hold());
  } }

TEST(renderer_context_plane_post_export, after_a_reset_an_answer_is_kept_but_not_shown_and_the_key_asked_meanwhile_is_dropped)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  CHECK(rig.plane().post_export(uuid, 0u, 0x12u));
  rig.plane().destroy_all();
  rig.answer_export(rig.peer().sequence_at(sent), true, 0u, 64u, 1u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().images_shown(0u), 0u);
  CHECK_EQ(rig.peer().delivered(), sent + 1u);
  CHECK_EQ(rig.qemu().live_descriptors(), 1u);
  CHECK(rig.plane().post_export(uuid, 0u, 0x13u));
  rig.answer_export(rig.peer().sequence_at(sent + 1u), false, 0u, 64u, 0u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().images_shown(0u), 1u);
  CHECK(rig.plane().post_export(uuid, 0u, 0x14u));
  std::uint8_t nothing[av::RendererMessageHeader::encoded_size + av::ExportedImageMessage::encoded_size] = {};
  CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::exported_image,
                                         av::ExportedImageMessage::encoded_size, rig.peer().sequence_at(sent + 2u))
                   .encode(nothing, sizeof nothing),
               Status::ok);
  CHECK_STATUS(av::ExportedImageMessage().encode(nothing + av::RendererMessageHeader::encoded_size,
                                                 av::ExportedImageMessage::encoded_size),
               Status::ok);
  rig.peer().queue(nothing, sizeof nothing, 0u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().images_shown(0u), 1u);
  CHECK_EQ(rig.qemu().renderer_kills(), 0u);
  CHECK(rig.plane().invariants_hold()); }

TEST(renderer_context_plane_post_export, an_answer_out_at_a_reset_is_never_shown_and_a_key_posted_after_it_still_is)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  rig.plane().destroy_all();
  CHECK(rig.plane().post_export(uuid, 0u, 0x13u));
  CHECK_EQ(rig.peer().delivered(), sent + 1u);
  rig.answer_export(rig.peer().sequence_at(sent), true, 0u, 64u, 1u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().images_shown(0u), 0u);
  CHECK_EQ(rig.qemu().live_descriptors(), 1u);
  CHECK_EQ(rig.peer().delivered(), sent + 2u);
  CHECK_EQ(rig.key_at(sent + 1u), 0x13u);
  rig.answer_export(rig.peer().sequence_at(sent + 1u), true, 1u, 96u, 1u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().images_shown(0u), 1u);
  CHECK_EQ(rig.qemu().last_image(0u).width, 96u);
  CHECK_EQ(rig.qemu().last_image(0u).slot, 1u);
  CHECK_EQ(rig.qemu().live_descriptors(), 2u);
  CHECK_EQ(rig.qemu().renderer_kills(), 0u);
  CHECK(rig.plane().invariants_hold()); }

TEST(renderer_context_plane_post_export, an_answer_for_a_disabled_scanout_ends_nothing_and_its_slot_serves_the_next)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 1u, 0x20u));
  CHECK(rig.plane().post_export(uuid, 1u, 0x21u));
  rig.qemu().add_display_heads(1u);
  rig.answer_export(rig.peer().sequence_at(sent), true, 0u, 64u, 1u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().images_shown(1u), 0u);
  CHECK_EQ(rig.qemu().live_descriptors(), 1u);
  CHECK_EQ(rig.qemu().renderer_kills(), 0u);
  CHECK_EQ(rig.peer().delivered(), sent + 2u);
  CHECK_EQ(rig.key_at(sent + 1u), 0x21u);
  rig.qemu().add_display_heads(2u);
  rig.answer_export(rig.peer().sequence_at(sent + 1u), false, 0u, 64u, 0u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().images_shown(1u), 1u);
  CHECK_EQ(rig.qemu().last_image(1u).width, 64u);
  CHECK(rig.qemu().last_image(1u).fd >= 0);
  CHECK_EQ(rig.qemu().live_descriptors(), 1u);
  CHECK_EQ(rig.qemu().renderer_kills(), 0u);
  CHECK(rig.plane().invariants_hold()); }

TEST(renderer_context_plane_post_export, is_refused_with_no_renderer_or_head_and_a_send_that_fails_ends_the_renderer)
{ PostingPlane rig;
  CHECK(!rig.plane().post_export(uuid, 0u, 0x10u));
  rig.plane().take_answers();
  CHECK_STATUS(rig.start(), Status::ok);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(!rig.plane().post_export(uuid, RendererContextPlane::max_heads, 0x10u));
  CHECK_EQ(rig.peer().delivered(), sent);
  rig.answer_export(77u, true, 0u, 64u, 1u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().images_shown(0u), 0u);
  CHECK_EQ(rig.qemu().live_descriptors(), 0u);
  rig.qemu().fail_renderer_send_at(1u);
  CHECK(!rig.plane().post_export(uuid, 0u, 0x10u));
  CHECK_EQ(rig.qemu().renderer_kills(), 1u);
  rig.plane().take_answers();
  CHECK(rig.plane().alive());
  rig.qemu().renderer_gone();
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().renderer_kills(), 2u); }

TEST(renderer_context_plane_post_export, a_newest_key_the_renderer_cannot_be_sent_ends_it)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  CHECK(rig.plane().post_export(uuid, 0u, 0x12u));
  rig.answer_export(rig.peer().sequence_at(sent), true, 0u, 64u, 1u);
  rig.qemu().fail_renderer_send_at(1u);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().images_shown(0u), 1u);
  CHECK_EQ(rig.qemu().renderer_kills(), 1u);
  rig.plane().take_answers();
  CHECK(rig.plane().alive());
  CHECK(rig.plane().invariants_hold()); }

TEST(renderer_context_plane_invariants, an_export_out_or_asked_for_with_no_renderer_is_seen)
{ { PostingPlane rig;
    CHECK_STATUS(rig.start(), Status::ok);
    RendererContextPlaneProbe::post_while_lost(rig.plane(), false);
    CHECK(!rig.plane().invariants_hold()); }
  PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  RendererContextPlaneProbe::post_while_lost(rig.plane(), true);
  CHECK(!rig.plane().invariants_hold()); }

namespace {

constexpr std::uint8_t  empty_request[24] = {};
constexpr std::uint32_t blob_id = 0x01000002u;

av::HostMemoryRequest upload() { return av::HostMemoryRequest(av::HostMemoryRequest::Kind::upload, 0u); }

class BlobMemory {
public:
    BlobMemory(MockHost &qemu, RendererContextPlane &plane)
        : qemu_(qemu), table_(qemu), recorder_(qemu), held_(qemu), service_(qemu)
    {
        CHECK_STATUS(table_.initialize(plane, service_, held_, recorder_), Status::ok);
    }
    ~BlobMemory() { table_.release_all(); }

    av::HostBlobTable &table() { return table_; }

    Status ask(av::MockRequest &request, std::uint32_t id, std::uint64_t size)
    {
        av::ControlRequest control(qemu_, &request);
        std::uint32_t      ticket = av::HeldRequests::no_ticket;
        const Status       held = held_.hold(control, status_answer(), ticket);
        if (held != Status::ok) return held;
        const Status handed = table_.create(id, 3u, upload(), size, 0u, ticket);
        if (handed != Status::ok) held_.conclude(ticket, handed);
        return handed;
    }

private:
    MockHost         &qemu_;
    av::HostBlobTable table_;
    av::WireRecorder  recorder_;
    av::HeldRequests  held_;
    av::ServiceThread service_;
};

}

TEST(renderer_context_plane_memory, is_asked_of_the_renderer_without_waiting_and_its_answer_concludes_the_blob)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  BlobMemory memory(fixture.qemu(), fixture.plane());
  fixture.ops().set_memory_caching(AV_MEMORY_WRITE_COMBINED);
  av::MockRequest     request(empty_request, sizeof empty_request);
  const std::uint32_t delivered = fixture.peer().delivered();
  CHECK_STATUS(memory.ask(request, blob_id, 0x2000u), Status::ok);
  CHECK(!request.answered());
  CHECK_EQ(memory.table().pending(), 1u);
  CHECK_EQ(fixture.peer().delivered(), delivered + 1u);
  fixture.plane().take_answers();
  CHECK_STATUS(answer_of(request), Status::ok);
  CHECK_EQ(memory.table().pending(), 0u);
  const MockExecutorOps::MemoryRequest asked = fixture.ops().last_memory_request();
  CHECK_EQ(asked.key, blob_id);
  CHECK_EQ(asked.size, 0x2000u);
  CHECK_EQ(asked.request, upload().encoded());
  CHECK(fixture.renderer_owners().owns(3u, blob_id));
  std::uint32_t caching = 0u;
  CHECK_STATUS(memory.table().map(blob_id, 0u, caching), Status::ok);
  static_cast<std::uint8_t *>(fixture.qemu().placed_at(0u))[0x1001] = 0x4Bu;
  CHECK_EQ(fixture.ops().memory_bytes(asked.domain, blob_id)[0x1001], 0x4Bu);
  CHECK_STATUS(memory.table().unmap(blob_id), Status::ok);
  CHECK_STATUS(memory.table().release(blob_id), Status::ok);
  fixture.peer().settle();
  CHECK_EQ(fixture.ops().memory_frees(), 1u);
  CHECK_EQ(fixture.ops().held_memory(), 0u);
  CHECK(!fixture.renderer_owners().owns(3u, blob_id));
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_memory, memory_the_renderer_does_not_give_is_out_of_memory_and_ends_nothing)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  BlobMemory memory(fixture.qemu(), fixture.plane());
  fixture.ops().refuse_memory_at(1u);
  av::MockRequest request(empty_request, sizeof empty_request);
  CHECK_STATUS(memory.ask(request, blob_id, 0x1000u), Status::ok);
  fixture.plane().take_answers();
  CHECK_STATUS(answer_of(request), Status::no_memory);
  CHECK_EQ(memory.table().live(), 0u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().alive());
  CHECK_EQ(fixture.qemu().live_descriptors(), 0u); }

TEST(renderer_context_plane_memory, memory_unanswered_for_as_long_as_the_guest_waits_ends_the_renderer_and_the_blob)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  BlobMemory memory(rig.qemu(), rig.plane());
  rig.peer().fall_silent();
  av::MockRequest request(empty_request, sizeof empty_request);
  CHECK_STATUS(memory.ask(request, blob_id, 0x1000u), Status::ok);
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + RendererContextPlane::answer_patience_ns);
  rig.qemu().set_clock(started_at + 3000u);
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + RendererContextPlane::answer_patience_ns);
  rig.qemu().set_clock(started_at + RendererContextPlane::answer_patience_ns - 1u);
  rig.plane().take_answers();
  CHECK(!request.answered());
  rig.peer().speak_again();
  rig.qemu().set_clock(started_at + RendererContextPlane::answer_patience_ns);
  rig.plane().take_answers();
  CHECK_EQ(rig.qemu().renderer_kills(), 1u);
  rig.plane().take_answers();
  CHECK(rig.plane().alive());
  CHECK_STATUS(answer_of(request), Status::no_memory);
  CHECK_EQ(memory.table().live(), 0u);
  CHECK_EQ(memory.table().pending(), 0u);
  CHECK(rig.plane().invariants_hold()); }

TEST(renderer_context_plane_memory, the_deadline_stays_with_an_older_export_when_memory_is_asked_later)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  BlobMemory memory(rig.qemu(), rig.plane());
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  rig.qemu().set_clock(started_at + 3000u);
  av::MockRequest request(empty_request, sizeof empty_request);
  CHECK_STATUS(memory.ask(request, blob_id, 0x1000u), Status::ok);
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + RendererContextPlane::answer_patience_ns);
  rig.plane().take_answers();
  CHECK_STATUS(answer_of(request), Status::ok);
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + RendererContextPlane::answer_patience_ns); }

TEST(renderer_context_plane_memory, an_answer_arriving_while_a_request_waits_concludes_the_blob_and_the_wait_goes_on)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  BlobMemory memory(rig.qemu(), rig.plane());
  av::MockRequest request(empty_request, sizeof empty_request);
  CHECK_STATUS(memory.ask(request, blob_id, 0x1000u), Status::ok);
  CHECK(!request.answered());
  CHECK(rig.exchange_export());
  CHECK_STATUS(answer_of(request), Status::ok);
  CHECK(memory.table().contains(blob_id));
  CHECK_EQ(rig.qemu().renderer_kills(), 0u); }

TEST(renderer_context_plane_memory, an_export_answer_taken_while_a_request_waits_keeps_the_renderer_due_when_memory_is_asked_after)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  BlobMemory memory(rig.qemu(), rig.plane());
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  rig.qemu().set_clock(started_at + 1000u);
  rig.answer_export(rig.peer().sequence_at(sent), true, 0u, 64u, 1u);
  CHECK(rig.exchange_export());
  CHECK_EQ(rig.qemu().images_shown(0u), 1u);
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + 1000u);
  CHECK(rig.plane().post_export(uuid, 1u, 0x20u));
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + 1000u);
  rig.peer().fall_silent();
  av::MockRequest request(empty_request, sizeof empty_request);
  CHECK_STATUS(memory.ask(request, blob_id, 0x1000u), Status::ok);
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + 1000u);
  rig.plane().take_answers();
  CHECK(!request.answered());
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + 1000u + RendererContextPlane::answer_patience_ns);
  CHECK_EQ(rig.qemu().renderer_kills(), 0u);
  CHECK(rig.plane().invariants_hold());
  rig.plane().renderer_lost();
  CHECK_STATUS(answer_of(request), Status::no_memory);
  CHECK_EQ(memory.table().live(), 0u); }

TEST(renderer_context_plane_post_export, an_early_wake_left_by_a_lost_renderer_fires_once_on_the_next_and_ends_nothing)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  rig.qemu().set_clock(started_at + 1000u);
  rig.answer_export(rig.peer().sequence_at(sent), true, 0u, 64u, 1u);
  CHECK(rig.exchange_export());
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + 1000u);
  rig.plane().renderer_lost();
  CHECK(!rig.plane().alive());
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + 1000u);
  rig.qemu().set_clock(started_at + 2000u);
  rig.plane().take_answers();
  CHECK(rig.plane().alive());
  CHECK_EQ(rig.qemu().renderer_kills(), 0u);
  CHECK(rig.plane().post_export(uuid, 1u, 0x20u));
  CHECK_EQ(rig.qemu().armed_renderer_deadline(), started_at + 2000u + RendererContextPlane::answer_patience_ns);
  CHECK_EQ(rig.qemu().renderer_kills(), 0u);
  CHECK(rig.plane().exporting(1u));
  CHECK(rig.plane().invariants_hold()); }

TEST(renderer_context_plane_memory, a_blob_released_or_reset_while_its_memory_is_asked_gives_the_memory_back_when_it_comes)
{ { PostingPlane rig;
    CHECK_STATUS(rig.start(), Status::ok);
    BlobMemory memory(rig.qemu(), rig.plane());
    av::MockRequest request(empty_request, sizeof empty_request);
    CHECK_STATUS(memory.ask(request, blob_id, 0x1000u), Status::ok);
    CHECK_STATUS(memory.table().release(blob_id), Status::ok);
    CHECK(memory.table().contains(blob_id));
    rig.plane().take_answers();
    CHECK_STATUS(answer_of(request), Status::ok);
    CHECK(!memory.table().contains(blob_id));
    CHECK(rig.peer().kind_at(rig.peer().delivered() - 1u) == av::RendererMessageHeader::Kind::free_memory);
    CHECK_EQ(rig.qemu().live_descriptors(), 0u); }
  PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  BlobMemory memory(rig.qemu(), rig.plane());
  av::MockRequest request(empty_request, sizeof empty_request);
  CHECK_STATUS(memory.ask(request, blob_id, 0x1000u), Status::ok);
  memory.table().release_all();
  rig.plane().take_answers();
  CHECK_STATUS(answer_of(request), Status::no_memory);
  CHECK(rig.peer().kind_at(rig.peer().delivered() - 1u) == av::RendererMessageHeader::Kind::free_memory);
  CHECK_EQ(rig.qemu().live_descriptors(), 0u);
  CHECK_EQ(rig.qemu().renderer_kills(), 0u); }

TEST(renderer_context_plane_memory, a_free_that_cannot_be_sent_while_an_answer_is_taken_ends_the_renderer_once_afterwards)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  BlobMemory memory(rig.qemu(), rig.plane());
  av::MockRequest request(empty_request, sizeof empty_request);
  CHECK_STATUS(memory.ask(request, blob_id, 0x1000u), Status::ok);
  CHECK_STATUS(memory.table().release(blob_id), Status::ok);
  rig.qemu().fail_renderer_send_at(1u);
  rig.plane().take_answers();
  CHECK_STATUS(answer_of(request), Status::ok);
  CHECK_EQ(rig.qemu().renderer_kills(), 1u);
  CHECK_EQ(rig.plane().epoch(), 2u);
  rig.plane().take_answers();
  CHECK(rig.plane().alive());
  CHECK(rig.plane().invariants_hold()); }

TEST(renderer_context_plane_memory, a_garbled_answer_closes_what_came_with_it_fails_the_blob_and_ends_the_renderer)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  BlobMemory memory(rig.qemu(), rig.plane());
  rig.peer().fall_silent();
  av::MockRequest request(empty_request, sizeof empty_request);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK_STATUS(memory.ask(request, blob_id, 0x1000u), Status::ok);
  std::uint8_t datagram[av::RendererMessageHeader::encoded_size + av::AllocatedMemoryMessage::encoded_size] = {};
  CHECK_STATUS(av::AllocatedMemoryMessage(AV_MEMORY_WRITE_BACK, 0x1000u)
                   .encode(datagram + av::RendererMessageHeader::encoded_size, av::AllocatedMemoryMessage::encoded_size),
               Status::ok);
  CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::allocated_memory,
                                         av::AllocatedMemoryMessage::encoded_size, 99u)
                   .encode(datagram, sizeof datagram),
               Status::ok);
  rig.peer().queue(datagram, sizeof datagram, 1u);
  CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::allocated_memory,
                                         av::AllocatedMemoryMessage::encoded_size, rig.peer().sequence_at(sent))
                   .encode(datagram, sizeof datagram),
               Status::ok);
  rig.peer().queue(datagram, sizeof datagram, 2u);
  rig.peer().speak_again();
  rig.plane().take_answers();
  CHECK_STATUS(answer_of(request), Status::no_memory);
  CHECK_EQ(rig.qemu().renderer_kills(), 1u);
  CHECK_EQ(memory.table().live(), 0u);
  CHECK_EQ(rig.qemu().live_descriptors(), 0u); }

TEST(renderer_context_plane_memory, a_descriptor_with_memory_not_given_is_closed_fails_the_blob_and_ends_the_renderer)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  BlobMemory memory(rig.qemu(), rig.plane());
  rig.peer().fall_silent();
  av::MockRequest request(empty_request, sizeof empty_request);
  const std::uint32_t sent = rig.peer().delivered();
  CHECK_STATUS(memory.ask(request, blob_id, 0x1000u), Status::ok);
  std::uint8_t datagram[av::RendererMessageHeader::encoded_size + av::AllocatedMemoryMessage::encoded_size] = {};
  CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::allocated_memory,
                                         av::AllocatedMemoryMessage::encoded_size, rig.peer().sequence_at(sent))
                   .encode(datagram, sizeof datagram),
               Status::ok);
  CHECK_STATUS(av::AllocatedMemoryMessage().encode(datagram + av::RendererMessageHeader::encoded_size,
                                                   av::AllocatedMemoryMessage::encoded_size),
               Status::ok);
  rig.peer().queue(datagram, sizeof datagram, 1u);
  rig.peer().speak_again();
  rig.plane().take_answers();
  CHECK_STATUS(answer_of(request), Status::no_memory);
  CHECK_EQ(rig.qemu().renderer_kills(), 1u);
  CHECK_EQ(memory.table().live(), 0u);
  CHECK_EQ(rig.qemu().live_descriptors(), 0u); }

TEST(renderer_context_plane_memory, a_renderer_lost_while_memory_is_asked_fails_the_blob_at_once)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  BlobMemory memory(rig.qemu(), rig.plane());
  rig.peer().fall_silent();
  av::MockRequest request(empty_request, sizeof empty_request);
  CHECK_STATUS(memory.ask(request, blob_id, 0x1000u), Status::ok);
  rig.peer().speak_again();
  rig.qemu().renderer_gone();
  rig.plane().renderer_lost();
  CHECK_STATUS(answer_of(request), Status::no_memory);
  CHECK_EQ(memory.table().live(), 0u);
  rig.plane().take_answers();
  CHECK(rig.plane().alive());
  CHECK(rig.plane().invariants_hold());
  rig.qemu().renderer_gone();
  rig.plane().free_memory(blob_id);
  CHECK_EQ(rig.qemu().renderer_kills(), 1u);
  CHECK_EQ(rig.plane().epoch(), 3u); }

TEST(renderer_context_plane_memory, what_cannot_be_asked_of_the_renderer_fails_where_it_stands_and_asks_nothing)
{ PostingPlane rig;
  { BlobMemory      memory(rig.qemu(), rig.plane());
    av::MockRequest request(empty_request, sizeof empty_request);
    CHECK_STATUS(memory.ask(request, blob_id, 0x1000u), Status::ok);
    CHECK_STATUS(answer_of(request), Status::no_memory);
    rig.plane().free_memory(blob_id);
    CHECK_EQ(rig.peer().delivered(), 0u); }
  CHECK_STATUS(rig.start(), Status::ok);
  BlobMemory          memory(rig.qemu(), rig.plane());
  av::ServiceThread   service(rig.qemu());
  const std::uint32_t sent = rig.peer().delivered();
  av::HostBlobErrand  alias(memory.table(), rig.plane(), av::HostBlobErrand::Kind::alias, blob_id, 1u);
  CHECK_STATUS(rig.plane().hand_memory(alias, service), Status::ok);
  CHECK_STATUS(alias.status(), Status::no_memory);
  av::HostBlobErrand placed(memory.table(), rig.plane(), av::HostBlobErrand::Kind::create, blob_id, 2u);
  placed.ask(3u, av::HostMemoryRequest(av::HostMemoryRequest::Kind::placed, 0u), 0x1000u, 0x7F3A00001000u, 0u);
  CHECK_STATUS(rig.plane().hand_memory(placed, service), Status::ok);
  CHECK_STATUS(placed.status(), Status::not_supported);
  av::HostBlobErrand nameless(memory.table(), rig.plane(), av::HostBlobErrand::Kind::lend, blob_id, 3u);
  nameless.ask(0u, upload(), 0x1000u, 0u, 0u);
  CHECK_STATUS(rig.plane().hand_memory(nameless, service), Status::ok);
  CHECK_STATUS(nameless.status(), Status::no_memory);
  CHECK_EQ(rig.peer().delivered(), sent);
  av::HostBlobErrand unsent(memory.table(), rig.plane(), av::HostBlobErrand::Kind::lend, blob_id, 4u);
  unsent.ask(3u, upload(), 0x1000u, 0u, 0u);
  rig.qemu().fail_allocation_at(1u);
  CHECK_STATUS(rig.plane().hand_memory(unsent, service), Status::no_memory);
  CHECK_EQ(rig.peer().delivered(), sent);
  rig.qemu().fail_renderer_send_at(1u);
  CHECK_STATUS(rig.plane().hand_memory(unsent, service), Status::no_memory);
  CHECK_EQ(rig.qemu().renderer_kills(), 1u);
  rig.plane().take_answers();
  CHECK(rig.plane().alive());
  AvHostMemory refused = {-1, 0u, 0u};
  CHECK_STATUS(rig.plane().allocate_memory(3u, blob_id, 0x1000u, upload().encoded(), refused), Status::no_memory);
  CHECK_STATUS(rig.plane().allocate_memory(3u, blob_id, 0x1000u,
                                           av::HostMemoryRequest(av::HostMemoryRequest::Kind::placed, 0u).encoded(),
                                           refused),
               Status::not_supported);
  CHECK_EQ(refused.fd, -1); }

TEST(renderer_context_plane_invariants, memory_asked_with_no_renderer_is_seen)
{ PostingPlane rig;
  CHECK_STATUS(rig.start(), Status::ok);
  CHECK(rig.plane().invariants_hold());
  RendererContextPlaneProbe::corrupt_asked(rig.plane(), 7u);
  CHECK(!rig.plane().invariants_hold());
  RendererContextPlaneProbe::corrupt_asked(rig.plane(), 0u);
  CHECK(rig.plane().invariants_hold());
  BlobMemory         memory(rig.qemu(), rig.plane());
  av::HostBlobErrand errand(memory.table(), rig.plane(), av::HostBlobErrand::Kind::lend, blob_id, 1u);
  RendererContextPlaneProbe::ask_while_lost(rig.plane(), errand);
  CHECK(!rig.plane().invariants_hold()); }

TEST(renderer_context_plane_exporting, a_head_is_exporting_while_an_export_is_out_or_asked_for_and_until_the_last_is_answered)
{ PostingPlane rig;
  CHECK(!rig.plane().exporting(0u));
  CHECK_STATUS(rig.start(), Status::ok);
  CHECK(!rig.plane().exporting(0u));
  const std::uint32_t sent = rig.peer().delivered();
  CHECK(rig.plane().post_export(uuid, 0u, 0x10u));
  CHECK(rig.plane().exporting(0u));
  CHECK(!rig.plane().exporting(1u));
  CHECK(!rig.plane().exporting(RendererContextPlane::max_heads));
  CHECK(rig.plane().post_export(uuid, 0u, 0x11u));
  rig.answer_export(rig.peer().sequence_at(sent), true, 0u, 64u, 1u);
  rig.plane().take_answers();
  CHECK(rig.plane().exporting(0u));
  rig.answer_export(rig.peer().sequence_at(sent + 1u), true, 0u, 64u, 1u);
  rig.plane().take_answers();
  CHECK(!rig.plane().exporting(0u));
  CHECK(rig.plane().post_export(uuid, 1u, 0x20u));
  CHECK(rig.plane().exporting(1u));
  rig.plane().renderer_lost();
  CHECK(!rig.plane().exporting(1u));
  CHECK(rig.plane().invariants_hold()); }

TEST(renderer_context_plane_destroy, is_told_without_waiting_and_keeps_what_the_context_pinned_until_the_renderer_answers)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok);
  const std::uint32_t waits = fixture.qemu().renderer_waits();
  CHECK_STATUS(fixture.plane().destroy(3u), Status::ok);
  CHECK_EQ(fixture.qemu().renderer_waits(), waits);
  CHECK(!fixture.plane().holds(3u));
  CHECK(!fixture.plane().holds_doorbell(5u));
  CHECK_EQ(fixture.qemu().live_doorbells(), 0u);
  CHECK_EQ(fixture.plane().live(), 0u);
  CHECK_EQ(fixture.plane().reaping(), 1u);
  CHECK(fixture.plane().retiring_pins(ring));
  CHECK(fixture.plane().awaits_retiring_writer(fence));
  CHECK(!fixture.plane().retiring_pins(other_ring));
  CHECK(!fixture.plane().awaits_retiring_writer(other_fence));
  CHECK_STATUS(fixture.blobs().release(ring), Status::invalid_state);
  CHECK(fixture.qemu().armed_renderer_deadline() != 0u);
  CHECK(fixture.plane().invariants_hold());
  fixture.plane().take_answers();
  CHECK_EQ(fixture.qemu().renderer_waits(), waits);
  CHECK_EQ(fixture.plane().reaping(), 0u);
  CHECK(!fixture.plane().retiring_pins(ring));
  CHECK_STATUS(fixture.blobs().release(ring), Status::ok);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_destroy, a_context_named_again_while_its_old_self_retires_is_a_new_context)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok);
  CHECK_STATUS(fixture.plane().destroy(3u), Status::ok);
  CHECK_EQ(fixture.plane().reaping(), 1u);
  fixture.plane().blob_released(ring);
  CHECK_STATUS(fixture.blobs().retire(ring), Status::ok);
  CHECK(fixture.blobs().contains(ring) || fixture.plane().retiring_pins(ring));
  CHECK_STATUS(fixture.create(3u, "again"), Status::ok);
  CHECK(fixture.plane().holds(3u));
  CHECK_EQ(fixture.plane().reaping(), 0u);
  CHECK(fixture.renderer_plane().holds(3u));
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_destroy, a_reset_tells_every_context_without_waiting_once)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.create(4u, "test"), Status::ok);
  CHECK_STATUS(fixture.create(8u, "test"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok);
  CHECK_STATUS(fixture.bind(4u, setup(6u, av::SubApi::vulkan, other_ring, other_fence)), Status::ok);
  const std::uint32_t waits = fixture.qemu().renderer_waits();
  fixture.peer().fall_silent();
  fixture.plane().destroy_all();
  CHECK_EQ(fixture.qemu().renderer_waits(), waits);
  CHECK_EQ(fixture.plane().live(), 0u);
  CHECK_EQ(fixture.plane().reaping(), 3u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().retiring_pins(other_ring));
  fixture.wait(RendererContextPlane::answer_patience_ns);
  fixture.plane().take_answers();
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK_EQ(fixture.plane().reaping(), 0u);
  CHECK(!fixture.plane().retiring_pins(other_ring));
  CHECK_STATUS(fixture.blobs().release(other_ring), Status::ok);
  CHECK_EQ(fixture.qemu().renderer_starts(), 2u);
  CHECK_EQ(fixture.qemu().renderer_waits(), waits);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_destroy, a_destroy_still_out_when_the_renderer_is_lost_lets_go_at_once)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok);
  CHECK_STATUS(fixture.plane().destroy(3u), Status::ok);
  CHECK_EQ(fixture.plane().reaping(), 1u);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  CHECK_EQ(fixture.plane().reaping(), 0u);
  CHECK_STATUS(fixture.blobs().release(ring), Status::ok);
  CHECK_EQ(fixture.qemu().raised(5u), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_destroy, a_destroy_the_renderer_cannot_be_sent_ends_it_and_lets_go)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok);
  fixture.qemu().fail_renderer_send_at(1u);
  CHECK_STATUS(fixture.plane().destroy(3u), Status::ok);
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK_EQ(fixture.plane().live(), 0u);
  CHECK_EQ(fixture.plane().reaping(), 0u);
  CHECK_STATUS(fixture.blobs().release(ring), Status::ok); }

TEST(renderer_context_plane_destroy, a_garbled_reply_to_a_destroy_ends_the_renderer)
{ ScriptedPlane scripted(1u);
  CHECK_STATUS(scripted.start(), Status::ok);
  CHECK_STATUS(scripted.create(3u, "test"), Status::ok);
  scripted.peer().fall_silent();
  CHECK_STATUS(scripted.plane().destroy(3u), Status::ok);
  CHECK_EQ(scripted.plane().reaping(), 1u);
  const std::uint64_t sequence = scripted.peer().sequence_at(scripted.peer().delivered() - 1u);
  scripted.peer().queue_reply(sequence + 7u, sequence + 7u, Status::ok);
  scripted.plane().take_answers();
  CHECK_EQ(scripted.plane().reaping(), 1u);
  CHECK_EQ(scripted.qemu().renderer_kills(), 0u);
  scripted.peer().queue_reply(sequence, sequence + 1u, Status::ok);
  scripted.plane().take_answers();
  CHECK_EQ(scripted.qemu().renderer_kills(), 1u);
  CHECK_EQ(scripted.plane().reaping(), 0u);
  CHECK(scripted.plane().invariants_hold()); }

TEST(renderer_context_plane_renderer_lost, the_new_renderer_is_greeted_without_waiting_and_comes_alive_on_its_answer)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.connect_interrupts();
  fixture.rings();
  const std::uint32_t waits = fixture.qemu().renderer_waits();
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  CHECK_EQ(fixture.qemu().renderer_waits(), waits);
  CHECK(!fixture.plane().alive());
  CHECK_EQ(fixture.plane().epoch(), 2u);
  CHECK_EQ(fixture.qemu().renderer_starts(), 2u);
  CHECK(fixture.qemu().armed_renderer_deadline() != 0u);
  CHECK(fixture.plane().invariants_hold());
  CHECK_STATUS(create_unheld(fixture.plane(), 3u, "early"), Status::invalid_state);
  fixture.plane().take_answers();
  CHECK(fixture.plane().alive());
  CHECK_EQ(fixture.qemu().renderer_waits(), waits);
  CHECK(fixture.renderer_blobs().contains(ring));
  CHECK(fixture.renderer_blobs().contains(other_fence));
  CHECK_EQ(fixture.peer().resources().interrupt_lines(), lines);
  CHECK_EQ(fixture.plane().sub_apis(), both);
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok);
  CHECK_EQ(fixture.qemu().renderer_waits(), waits);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_renderer_lost, a_new_renderer_that_never_answers_the_greeting_is_ended_and_not_started_again)
{ ScriptedPlane scripted(1u);
  CHECK_STATUS(scripted.start(), Status::ok);
  scripted.peer().fall_silent();
  scripted.qemu().renderer_gone();
  scripted.plane().renderer_lost();
  scripted.plane().take_answers();
  CHECK(!scripted.plane().alive());
  CHECK_EQ(scripted.qemu().renderer_kills(), 0u);
  const std::uint64_t now = scripted.qemu().monotonic_nanoseconds();
  CHECK_EQ(scripted.qemu().armed_renderer_deadline(), now + RendererContextPlane::greeting_patience_ns);
  scripted.qemu().set_clock(now + RendererContextPlane::greeting_patience_ns - 1u);
  scripted.plane().take_answers();
  CHECK_EQ(scripted.qemu().renderer_kills(), 0u);
  scripted.qemu().set_clock(now + RendererContextPlane::greeting_patience_ns);
  scripted.plane().take_answers();
  CHECK(!scripted.plane().alive());
  CHECK_EQ(scripted.qemu().renderer_kills(), 1u);
  CHECK_EQ(scripted.qemu().renderer_starts(), 2u);
  CHECK(std::strstr(scripted.qemu().last_log(), "could not be started again") != nullptr);
  CHECK(scripted.plane().invariants_hold());
  scripted.plane().take_answers();
  scripted.plane().renderer_lost();
  CHECK_EQ(scripted.qemu().renderer_starts(), 2u);
  CHECK_STATUS(scripted.create(3u, "test"), Status::invalid_state); }

TEST(renderer_context_plane_renderer_lost, a_new_renderer_that_dies_or_cannot_be_greeted_is_not_started_again)
{ { Fixture fixture;
    CHECK_STATUS(fixture.start(), Status::ok);
    fixture.qemu().renderer_gone();
    fixture.plane().renderer_lost();
    fixture.qemu().renderer_gone();
    fixture.plane().renderer_lost();
    CHECK(!fixture.plane().alive());
    CHECK_EQ(fixture.qemu().renderer_starts(), 2u);
    CHECK(std::strstr(fixture.qemu().last_log(), "could not be started again") != nullptr);
    CHECK(fixture.plane().invariants_hold()); }
  { Fixture fixture;
    CHECK_STATUS(fixture.start(), Status::ok);
    fixture.qemu().renderer_gone();
    fixture.plane().renderer_lost();
    fixture.qemu().renderer_gone();
    fixture.plane().take_answers();
    CHECK(!fixture.plane().alive());
    CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
    CHECK_EQ(fixture.qemu().renderer_starts(), 2u); }
  Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.qemu().fail_renderer_send_at(1u);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  CHECK(!fixture.plane().alive());
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK(std::strstr(fixture.qemu().last_log(), "could not be started again") != nullptr);
  fixture.plane().take_answers();
  CHECK_EQ(fixture.qemu().renderer_starts(), 2u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_renderer_lost, a_garbled_greeting_or_memory_the_new_renderer_cannot_take_ends_it)
{ { ScriptedPlane scripted(1u);
    CHECK_STATUS(scripted.start(), Status::ok);
    scripted.peer().fall_silent();
    scripted.qemu().renderer_gone();
    scripted.plane().renderer_lost();
    const std::uint64_t sequence = scripted.peer().sequence_at(scripted.peer().delivered() - 1u);
    CHECK(scripted.peer().kind_at(scripted.peer().delivered() - 1u) == av::RendererMessageHeader::Kind::hello);
    std::uint8_t garbled[av::RendererMessageHeader::encoded_size + 1u] = {};
    CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::ready, 1u, sequence)
                     .encode(garbled, sizeof garbled),
                 Status::ok);
    scripted.peer().queue(garbled, sizeof garbled, 0u);
    scripted.plane().take_answers();
    CHECK(!scripted.plane().alive());
    CHECK_EQ(scripted.qemu().renderer_kills(), 1u);
    CHECK(std::strstr(scripted.qemu().last_log(), "could not be started again") != nullptr);
    CHECK(scripted.plane().invariants_hold()); }
  ScriptedPlane scripted(1u);
  CHECK_STATUS(scripted.start(), Status::ok);
  scripted.qemu().renderer_gone();
  scripted.plane().renderer_lost();
  scripted.qemu().fail_guest_region_at(1u);
  scripted.plane().take_answers();
  CHECK(!scripted.plane().alive());
  CHECK_EQ(scripted.qemu().renderer_kills(), 1u);
  CHECK_EQ(scripted.qemu().live_descriptors(), 0u); }

TEST(renderer_context_plane_invariants, a_context_retiring_or_a_greeting_out_beside_the_wrong_renderer_is_seen)
{ { Fixture fixture;
    CHECK_STATUS(fixture.start(), Status::ok);
    CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
    CHECK(fixture.plane().invariants_hold());
    RendererContextPlaneProbe::retire_while_lost(fixture.plane(), 3u);
    CHECK(!fixture.plane().invariants_hold()); }
  Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  RendererContextPlaneProbe::greet_while_alive(fixture.plane());
  CHECK(!fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_renderer_lost, a_greeting_answer_nobody_waits_for_is_dropped_and_ends_nothing)
{ ScriptedPlane scripted(1u);
  CHECK_STATUS(scripted.start(), Status::ok);
  std::uint8_t stray[av::RendererMessageHeader::encoded_size + av::ReadyMessage::encoded_size] = {};
  CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::ready, av::ReadyMessage::encoded_size, 99u)
                   .encode(stray, sizeof stray),
               Status::ok);
  scripted.peer().queue(stray, sizeof stray, 0u);
  scripted.plane().take_answers();
  CHECK(scripted.plane().alive());
  CHECK_EQ(scripted.qemu().renderer_kills(), 0u);
  scripted.peer().fall_silent();
  scripted.qemu().renderer_gone();
  scripted.plane().renderer_lost();
  scripted.peer().queue(stray, sizeof stray, 0u);
  scripted.plane().take_answers();
  CHECK(!scripted.plane().alive());
  CHECK_EQ(scripted.qemu().renderer_kills(), 0u);
  CHECK(scripted.plane().invariants_hold()); }

TEST(renderer_context_plane_destroy, a_reply_to_a_destroy_with_a_garbled_body_ends_the_renderer)
{ ScriptedPlane scripted(1u);
  CHECK_STATUS(scripted.start(), Status::ok);
  CHECK_STATUS(scripted.create(3u, "test"), Status::ok);
  scripted.peer().fall_silent();
  CHECK_STATUS(scripted.plane().destroy(3u), Status::ok);
  const std::uint64_t sequence = scripted.peer().sequence_at(scripted.peer().delivered() - 1u);
  std::uint8_t garbled[av::RendererMessageHeader::encoded_size + 1u] = {};
  CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::reply, 1u, sequence)
                   .encode(garbled, sizeof garbled),
               Status::ok);
  scripted.peer().queue(garbled, sizeof garbled, 1u);
  scripted.plane().take_answers();
  CHECK_EQ(scripted.qemu().renderer_kills(), 1u);
  CHECK_EQ(scripted.plane().reaping(), 0u);
  CHECK_EQ(scripted.qemu().live_descriptors(), 0u); }

namespace {

class WitnessedErrand final : public av::Errand {
public:
    explicit WitnessedErrand(MockHost &host) : host_(host) {}

    std::uint32_t runs = 0u;
    std::uint32_t finishes = 0u;
    bool          ran_here = false;

private:
    void run() override
    {
        runs++;
        ran_here = host_.holds_main_loop();
    }
    void finish(bool) override { finishes++; }

    MockHost &host_;
};

}

TEST(renderer_context_plane_hand_off, runs_and_concludes_an_errand_where_it_stands_without_the_service_thread)
{ Fixture           fixture;
  av::ServiceThread service(fixture.qemu());
  WitnessedErrand   errand(fixture.qemu());
  CHECK(!service.running());
  CHECK_STATUS(fixture.plane().hand_off(errand, service), Status::ok);
  CHECK_EQ(errand.runs, 1u);
  CHECK_EQ(errand.finishes, 1u);
  CHECK(errand.ran_here);
  CHECK_EQ(service.outstanding(), 0u);
  CHECK_EQ(fixture.qemu().run_main_loop(), 0u); }

TEST(renderer_context_plane_renderer_lost, a_context_created_while_the_new_renderer_is_greeted_is_answered_when_it_comes_alive)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.connect_interrupts();
  fixture.rings();
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  CHECK(!fixture.plane().alive());
  GuestCreates guest(fixture.qemu(), fixture.plane());
  const std::uint32_t waits = fixture.qemu().renderer_waits();
  const av::GpuRequestBuilder first = ctx_create(3u);
  av::MockRequest held(first.bytes(), first.size());
  guest.create(held);
  CHECK(!held.answered());
  CHECK_EQ(guest.held(), 1u);
  av::MockRequest again(first.bytes(), first.size());
  guest.create(again);
  CHECK_EQ(again.response_type(), err_invalid_context_id);
  CHECK(!fixture.plane().holds(3u));
  CHECK_EQ(fixture.qemu().renderer_waits(), waits);
  char            bytes[256];
  av::StateWriter writer(bytes, sizeof bytes);
  fixture.plane().report(writer);
  CHECK(std::strstr(writer.dump(), "held_creates=1") != nullptr);
  CHECK(fixture.plane().invariants_hold());
  fixture.plane().take_answers();
  CHECK(fixture.plane().alive());
  CHECK(!held.answered());
  CHECK(!fixture.plane().holds(3u));
  CHECK(fixture.plane().invariants_hold());
  fixture.plane().take_answers();
  CHECK(held.answered());
  CHECK_EQ(held.response_type(), ok_nodata);
  CHECK_EQ(guest.held(), 0u);
  CHECK(fixture.plane().holds(3u));
  CHECK_EQ(fixture.renderer_plane().live(), 1u);
  CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::ok);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_renderer_lost, a_context_held_through_a_greeting_that_times_out_fails_or_dies_is_refused_as_before)
{ { ScriptedPlane scripted(1u);
    CHECK_STATUS(scripted.start(), Status::ok);
    scripted.peer().fall_silent();
    scripted.qemu().renderer_gone();
    scripted.plane().renderer_lost();
    GuestCreates guest(scripted.qemu(), scripted.plane());
    const av::GpuRequestBuilder create = ctx_create(3u);
    av::MockRequest held(create.bytes(), create.size());
    guest.create(held);
    const std::uint64_t now = scripted.qemu().monotonic_nanoseconds();
    scripted.qemu().set_clock(now + RendererContextPlane::greeting_patience_ns - 1u);
    scripted.plane().take_answers();
    CHECK(!held.answered());
    CHECK(scripted.plane().invariants_hold());
    scripted.qemu().set_clock(now + RendererContextPlane::greeting_patience_ns);
    scripted.plane().take_answers();
    CHECK_EQ(scripted.qemu().renderer_kills(), 1u);
    CHECK(held.answered());
    CHECK_EQ(held.response_type(), err_out_of_memory);
    CHECK_EQ(guest.held(), 0u);
    CHECK(!scripted.plane().holds(3u));
    CHECK(scripted.plane().invariants_hold()); }
  { ScriptedPlane scripted(1u);
    CHECK_STATUS(scripted.start(), Status::ok);
    scripted.peer().fall_silent();
    scripted.qemu().renderer_gone();
    scripted.plane().renderer_lost();
    const std::uint64_t sequence = scripted.peer().sequence_at(scripted.peer().delivered() - 1u);
    GuestCreates guest(scripted.qemu(), scripted.plane());
    const av::GpuRequestBuilder create = ctx_create(3u);
    av::MockRequest held(create.bytes(), create.size());
    guest.create(held);
    std::uint8_t garbled[av::RendererMessageHeader::encoded_size + 1u] = {};
    CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::ready, 1u, sequence)
                     .encode(garbled, sizeof garbled),
                 Status::ok);
    scripted.peer().queue(garbled, sizeof garbled, 0u);
    scripted.plane().take_answers();
    CHECK(!scripted.plane().alive());
    CHECK_EQ(held.response_type(), err_out_of_memory);
    CHECK(scripted.plane().invariants_hold()); }
  Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  GuestCreates guest(fixture.qemu(), fixture.plane());
  const av::GpuRequestBuilder create = ctx_create(3u);
  av::MockRequest held(create.bytes(), create.size());
  guest.create(held);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  CHECK_EQ(held.response_type(), err_out_of_memory);
  CHECK_EQ(fixture.qemu().renderer_starts(), 2u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_renderer_lost, a_context_held_through_the_greeting_is_let_go_by_its_destroy_or_a_reset)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  GuestCreates guest(fixture.qemu(), fixture.plane());
  const av::GpuRequestBuilder third = ctx_create(3u), fourth = ctx_create(4u), fifth = ctx_create(5u);
  av::MockRequest three(third.bytes(), third.size()), four(fourth.bytes(), fourth.size()),
      five(fifth.bytes(), fifth.size());
  guest.create(three);
  guest.create(four);
  CHECK_STATUS(fixture.plane().destroy(4u), Status::ok);
  CHECK_EQ(four.response_type(), err_out_of_memory);
  CHECK(!three.answered());
  fixture.plane().take_answers();
  fixture.plane().take_answers();
  CHECK_EQ(three.response_type(), ok_nodata);
  CHECK(fixture.plane().holds(3u));
  CHECK(!fixture.plane().holds(4u));
  CHECK_EQ(fixture.renderer_plane().live(), 1u);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  guest.create(five);
  fixture.plane().destroy_all();
  CHECK_EQ(five.response_type(), err_out_of_memory);
  fixture.plane().take_answers();
  CHECK(!fixture.plane().holds(5u));
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_renderer_lost, a_create_held_beyond_the_contexts_or_without_memory_is_refused_at_once)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  GuestCreates guest(fixture.qemu(), fixture.plane());
  const av::GpuRequestBuilder create = ctx_create(3u);
  av::MockRequest refused(create.bytes(), create.size());
  fixture.qemu().fail_allocation_at(1u);
  guest.create(refused);
  CHECK_EQ(refused.response_type(), err_out_of_memory);
  RendererContextPlaneProbe::fill_held_creates(fixture.plane(), RendererContextPlane::max_contexts);
  av::MockRequest full(create.bytes(), create.size());
  guest.create(full);
  CHECK_EQ(full.response_type(), err_out_of_memory);
  CHECK_EQ(guest.held(), 0u);
  fixture.plane().destroy_all(); }

TEST(renderer_context_plane_invariants, a_create_held_with_no_renderer_coming_is_seen)
{ { Fixture fixture;
    CHECK_STATUS(fixture.start(), Status::ok);
    RendererContextPlaneProbe::hold_while_dead(fixture.plane());
    CHECK(!fixture.plane().invariants_hold()); }
  Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  RendererContextPlaneProbe::corrupt_held_creates(fixture.plane(), 7u);
  CHECK(!fixture.plane().invariants_hold());
  RendererContextPlaneProbe::corrupt_held_creates(fixture.plane(), 0u); }

TEST(renderer_context_plane_renderer_lost, a_context_the_dead_renderer_made_but_never_bound_is_lost_with_it)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.create(8u, "never bound"), Status::ok);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  fixture.plane().take_answers();
  CHECK(fixture.plane().alive());
  CHECK(fixture.plane().holds(8u));
  const std::uint32_t sent = fixture.peer().delivered();
  CHECK_STATUS(fixture.bind(8u, setup(5u)), Status::invalid_state);
  CHECK_EQ(fixture.peer().delivered(), sent);
  CHECK(!fixture.plane().holds_doorbell(5u));
  CHECK_EQ(fixture.qemu().live_doorbells(), 0u);
  CHECK_STATUS(fixture.plane().destroy(8u), Status::ok);
  CHECK_EQ(fixture.peer().delivered(), sent);
  CHECK_EQ(fixture.plane().reaping(), 0u);
  CHECK_EQ(fixture.plane().live(), 0u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_create, a_guests_create_and_bind_are_answered_when_the_renderer_answers_without_a_wait_on_the_main_loop)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.connect_interrupts();
  fixture.rings();
  GuestCreates        guest(fixture.qemu(), fixture.plane());
  const std::uint32_t waits = fixture.qemu().renderer_waits();
  const std::uint64_t asked_at = fixture.qemu().monotonic_nanoseconds();
  const av::GpuRequestBuilder create = ctx_create(3u);
  av::MockRequest made(create.bytes(), create.size());
  guest.create(made);
  CHECK(!made.answered());
  CHECK_EQ(guest.held(), 1u);
  CHECK(!fixture.plane().holds(3u));
  CHECK_EQ(fixture.qemu().armed_renderer_deadline(), asked_at + RendererContextPlane::request_patience_ns);
  char            bytes[256];
  av::StateWriter writer(bytes, sizeof bytes);
  fixture.plane().report(writer);
  CHECK(std::strstr(writer.dump(), "asked_creates=1") != nullptr);
  CHECK(fixture.plane().invariants_hold());
  fixture.plane().take_answers();
  CHECK_EQ(made.response_type(), ok_nodata);
  CHECK_EQ(guest.held(), 0u);
  CHECK(fixture.plane().holds(3u));
  CHECK(fixture.renderer_plane().holds(3u));
  const av::GpuRequestBuilder submit = ctx_submit(3u, setup(5u));
  av::MockRequest bound(submit.bytes(), submit.size());
  guest.submit(bound);
  CHECK(!bound.answered());
  CHECK(fixture.plane().holds_doorbell(5u));
  CHECK_EQ(fixture.qemu().armed_renderer_deadline(), asked_at + RendererContextPlane::request_patience_ns);
  CHECK(fixture.plane().invariants_hold());
  fixture.plane().take_answers();
  CHECK_EQ(bound.response_type(), ok_nodata);
  CHECK_EQ(guest.held(), 0u);
  CHECK(fixture.plane().holds_doorbell(5u));
  CHECK(fixture.renderer_plane().holds_doorbell(5u));
  const av::GpuRequestBuilder other = ctx_create(4u);
  av::MockRequest second(other.bytes(), other.size());
  guest.create(second);
  fixture.plane().take_answers();
  fixture.peer().host().fail_allocation_at(1u);
  const av::GpuRequestBuilder refused = ctx_submit(4u, setup(6u, av::SubApi::vulkan, other_ring, other_fence));
  av::MockRequest no_memory(refused.bytes(), refused.size());
  guest.submit(no_memory);
  fixture.plane().take_answers();
  CHECK_EQ(no_memory.response_type(), err_out_of_memory);
  CHECK(!fixture.plane().holds_doorbell(6u));
  CHECK_EQ(fixture.qemu().live_doorbells(), 1u);
  CHECK_EQ(fixture.qemu().renderer_waits(), waits);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_create, a_create_asked_beyond_the_free_slots_or_without_memory_is_refused_at_once)
{ { Fixture fixture;
    CHECK_STATUS(fixture.start(), Status::ok);
    RendererContextPlaneProbe::fill_slots(fixture.plane(), 1u);
    CHECK_STATUS(fixture.replies().ask_create(3u, "test"), Status::ok);
    const std::uint32_t sent = fixture.peer().delivered();
    CHECK_STATUS(fixture.replies().ask_create(4u, "test"), Status::no_space);
    CHECK_EQ(fixture.peer().delivered(), sent);
    CHECK_EQ(fixture.replies().held(), 1u);
    fixture.plane().take_answers();
    CHECK(fixture.plane().holds(3u));
    CHECK_EQ(fixture.plane().live(), RendererContextPlane::max_contexts);
    fixture.plane().stop(); }
  Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.qemu().fail_allocation_at(1u);
  CHECK_STATUS(fixture.replies().ask_create(3u, "test"), Status::no_memory);
  CHECK_EQ(fixture.replies().held(), 0u);
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok); }

TEST(renderer_context_plane_create, a_context_let_go_while_its_create_is_asked_is_ended_in_the_renderer_once_it_is_made)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  GuestCreates guest(fixture.qemu(), fixture.plane());
  const av::GpuRequestBuilder third = ctx_create(3u), fourth = ctx_create(4u);
  av::MockRequest three(third.bytes(), third.size()), twice(third.bytes(), third.size()),
      four(fourth.bytes(), fourth.size());
  guest.create(three);
  guest.create(twice);
  CHECK_EQ(twice.response_type(), err_invalid_context_id);
  CHECK_STATUS(fixture.plane().destroy(3u), Status::ok);
  CHECK_EQ(three.response_type(), err_out_of_memory);
  guest.create(four);
  CHECK_STATUS(fixture.plane().destroy(3u), Status::not_found);
  CHECK(!four.answered());
  fixture.plane().destroy_all();
  CHECK_EQ(four.response_type(), err_out_of_memory);
  CHECK_EQ(guest.held(), 0u);
  CHECK(fixture.plane().invariants_hold());
  const std::uint32_t sent = fixture.peer().delivered();
  fixture.plane().take_answers();
  CHECK(!fixture.plane().holds(3u));
  CHECK(!fixture.plane().holds(4u));
  CHECK_EQ(fixture.peer().delivered(), sent + 2u);
  CHECK_EQ(fixture.plane().reaping(), 0u);
  CHECK_EQ(fixture.renderer_plane().live(), 0u);
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK_STATUS(fixture.create(3u, "again"), Status::ok);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_renderer_lost, a_create_or_bind_still_asked_when_the_renderer_dies_or_stops_is_refused)
{ { Fixture fixture;
    CHECK_STATUS(fixture.start(), Status::ok);
    fixture.rings();
    CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
    GuestCreates guest(fixture.qemu(), fixture.plane());
    const av::GpuRequestBuilder fourth = ctx_create(4u), submit = ctx_submit(3u, setup(5u));
    av::MockRequest four(fourth.bytes(), fourth.size()), bound(submit.bytes(), submit.size());
    guest.create(four);
    guest.submit(bound);
    fixture.qemu().renderer_gone();
    fixture.plane().renderer_lost();
    CHECK_EQ(four.response_type(), err_out_of_memory);
    CHECK_EQ(bound.response_type(), err_invalid_parameter);
    CHECK_EQ(guest.held(), 0u);
    CHECK(!fixture.plane().holds_doorbell(5u));
    CHECK_EQ(fixture.qemu().live_doorbells(), 0u);
    CHECK_EQ(fixture.qemu().raised(5u), 0u);
    CHECK(fixture.plane().invariants_hold());
    fixture.plane().take_answers();
    CHECK(fixture.plane().alive());
    CHECK(!fixture.plane().holds(4u));
    CHECK_STATUS(fixture.bind(3u, setup(5u)), Status::invalid_state); }
  Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  GuestCreates guest(fixture.qemu(), fixture.plane());
  const av::GpuRequestBuilder fourth = ctx_create(4u), submit = ctx_submit(3u, setup(5u));
  av::MockRequest four(fourth.bytes(), fourth.size()), bound(submit.bytes(), submit.size());
  guest.create(four);
  guest.submit(bound);
  fixture.plane().stop();
  CHECK_EQ(four.response_type(), err_out_of_memory);
  CHECK_EQ(bound.response_type(), err_invalid_parameter);
  CHECK_EQ(guest.held(), 0u);
  CHECK_EQ(fixture.qemu().live_doorbells(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_create, a_create_or_bind_the_renderer_cannot_be_sent_ends_it_and_is_refused)
{ { Fixture fixture;
    CHECK_STATUS(fixture.start(), Status::ok);
    fixture.qemu().renderer_gone();
    GuestCreates guest(fixture.qemu(), fixture.plane());
    const av::GpuRequestBuilder create = ctx_create(3u);
    av::MockRequest made(create.bytes(), create.size());
    guest.create(made);
    CHECK_EQ(made.response_type(), err_out_of_memory);
    CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
    CHECK(!fixture.plane().holds(3u));
    CHECK(fixture.plane().invariants_hold()); }
  Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  fixture.qemu().renderer_gone();
  GuestCreates guest(fixture.qemu(), fixture.plane());
  const av::GpuRequestBuilder submit = ctx_submit(3u, setup(5u));
  av::MockRequest bound(submit.bytes(), submit.size());
  guest.submit(bound);
  CHECK_EQ(bound.response_type(), err_invalid_parameter);
  CHECK_EQ(fixture.qemu().renderer_kills(), 1u);
  CHECK(!fixture.plane().holds_doorbell(5u));
  CHECK_EQ(fixture.qemu().live_doorbells(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_create, a_garbled_reply_to_a_create_or_bind_ends_the_renderer_and_refuses_it)
{ { ScriptedPlane scripted(1u);
    CHECK_STATUS(scripted.start(), Status::ok);
    scripted.peer().fall_silent();
    CHECK_STATUS(scripted.replies().ask_create(3u, "test"), Status::ok);
    const std::uint64_t sequence = scripted.peer().sequence_at(scripted.peer().delivered() - 1u);
    scripted.peer().queue_reply(sequence, sequence + 1u, Status::ok);
    scripted.plane().take_answers();
    CHECK_STATUS(scripted.replies().last(), Status::invalid_state);
    CHECK_EQ(scripted.qemu().renderer_kills(), 1u);
    CHECK(!scripted.plane().holds(3u));
    CHECK(scripted.plane().invariants_hold()); }
  ScriptedPlane scripted(1u);
  av::GuestRing(scripted.qemu().guest_ram(ram), 12u);
  scripted.blob(ring, 0u, 0x2000u);
  scripted.blob(fence, fence_offset);
  CHECK_STATUS(scripted.start(), Status::ok);
  CHECK_STATUS(scripted.create(3u, "test"), Status::ok);
  scripted.peer().fall_silent();
  CHECK_STATUS(scripted.replies().ask_bind(3u, setup(5u), capset()), Status::ok);
  const std::uint64_t sequence = scripted.peer().sequence_at(scripted.peer().delivered() - 1u);
  std::uint8_t garbled[av::RendererMessageHeader::encoded_size + 1u] = {};
  CHECK_STATUS(av::RendererMessageHeader(av::RendererMessageHeader::Kind::reply, 1u, sequence)
                   .encode(garbled, sizeof garbled),
               Status::ok);
  scripted.peer().queue(garbled, sizeof garbled, 1u);
  scripted.plane().take_answers();
  CHECK_STATUS(scripted.replies().last(), Status::invalid_state);
  CHECK_EQ(scripted.qemu().renderer_kills(), 1u);
  CHECK_EQ(scripted.qemu().live_doorbells(), 0u);
  CHECK(scripted.plane().invariants_hold()); }

TEST(renderer_context_plane_bind, a_context_let_go_while_its_bind_is_asked_is_refused_and_the_late_answer_ends_nothing)
{ Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.rings();
  CHECK_STATUS(fixture.create(3u, "test"), Status::ok);
  CHECK_STATUS(fixture.create(8u, "test"), Status::ok);
  CHECK_STATUS(fixture.replies().ask_bind(3u, setup(5u, av::SubApi::opengl), capset()), Status::ok);
  CHECK(fixture.replies().waiting());
  fixture.plane().take_answers();
  CHECK_STATUS(fixture.replies().last(), Status::ok);
  CHECK_STATUS(fixture.replies().ask_bind(8u, setup(6u, av::SubApi::vulkan, other_ring, other_fence), capset()),
               Status::ok);
  CHECK_STATUS(fixture.plane().destroy(8u), Status::ok);
  CHECK_STATUS(fixture.replies().last(), Status::invalid_state);
  CHECK_EQ(fixture.plane().reaping(), 1u);
  CHECK(fixture.plane().invariants_hold());
  fixture.plane().take_answers();
  CHECK_EQ(fixture.plane().reaping(), 0u);
  CHECK_EQ(fixture.qemu().live_doorbells(), 1u);
  CHECK(!fixture.renderer_plane().holds(8u));
  CHECK_EQ(fixture.qemu().renderer_kills(), 0u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(renderer_context_plane_create, a_create_answered_or_greeted_when_no_slot_is_left_is_refused)
{ { Fixture fixture;
    CHECK_STATUS(fixture.start(), Status::ok);
    CHECK_STATUS(fixture.replies().ask_create(3u, "test"), Status::ok);
    RendererContextPlaneProbe::fill_slots(fixture.plane());
    fixture.plane().take_answers();
    CHECK_STATUS(fixture.replies().last(), Status::no_space);
    CHECK(!fixture.plane().holds(3u));
    fixture.plane().stop(); }
  Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  fixture.qemu().renderer_gone();
  fixture.plane().renderer_lost();
  CHECK_STATUS(fixture.replies().ask_create(3u, "test"), Status::ok);
  RendererContextPlaneProbe::fill_slots(fixture.plane());
  fixture.plane().take_answers();
  CHECK(fixture.plane().alive());
  CHECK_STATUS(fixture.replies().last(), Status::no_space);
  CHECK(!fixture.plane().holds(3u));
  fixture.plane().stop(); }

TEST(renderer_context_plane_invariants, a_create_asked_of_no_renderer_is_seen)
{ { Fixture fixture;
    CHECK_STATUS(fixture.start(), Status::ok);
    RendererContextPlaneProbe::ask_while_dead(fixture.plane());
    CHECK(!fixture.plane().invariants_hold()); }
  Fixture fixture;
  CHECK_STATUS(fixture.start(), Status::ok);
  RendererContextPlaneProbe::corrupt_asked_creates(fixture.plane(), 7u);
  CHECK(!fixture.plane().invariants_hold());
  RendererContextPlaneProbe::corrupt_asked_creates(fixture.plane(), 0u); }

namespace {

constexpr std::uint64_t copy_deadline = started_at + std::uint64_t{copy_wait_ms} * 1000000u;

class CopyingPlane {
public:
    CopyingPlane() : copied_(false), present_()
    {
        CHECK_STATUS(rig_.plane().configure(renderer_path, executor_path), Status::ok);
        CHECK_STATUS(rig_.plane().initialize(), Status::ok);
        CHECK_STATUS(rig_.start(), Status::ok);
        rig_.peer().fall_silent();
        sent_ = rig_.peer().delivered();
    }
    ~CopyingPlane() { static_cast<void>(copied()); }

    PostingPlane         &rig() { return rig_; }
    MockHost             &qemu() { return rig_.qemu(); }
    RendererContextPlane &plane() { return rig_.plane(); }
    std::uint32_t         requests() const { return rig_.peer().delivered() - sent_; }
    std::uint64_t         sequence() const { return rig_.peer().sequence_at(rig_.peer().delivered() - 1u); }

    void post()
    {
        present_ = std::thread([this] {
            const AvCopyRegion region = {1u, 2u, 3u, 4u, 5u, 6u};
            copied_ = plane().copy_surface(uuid, av::SurfacePair(9u, 10u), &region, 1u, copy_wait_ms);
        });
        CHECK(qemu().wait_for_main_loop_work(1u, 5000u));
    }
    void send()
    {
        post();
        CHECK_EQ(qemu().run_main_loop(), 1u);
    }
    bool copied()
    {
        if (present_.joinable()) present_.join();
        return copied_;
    }

private:
    mutable PostingPlane rig_;
    std::uint32_t        sent_ = 0u;
    bool                 copied_;
    std::thread          present_;
};

}

TEST(renderer_context_plane_copy_surface, is_sent_from_the_main_loop_and_waits_for_the_reply_to_its_sequence)
{ CopyingPlane copying;
  copying.post();
  CHECK_EQ(copying.requests(), 0u);
  CHECK_EQ(copying.qemu().run_main_loop(), 1u);
  CHECK_EQ(copying.requests(), 1u);
  av::ScriptedRendererPeer &peer = copying.rig().peer();
  const std::uint32_t       last = peer.delivered() - 1u;
  CHECK(peer.kind_at(last) == av::RendererMessageHeader::Kind::copy_surface);
  av::CopySurfaceMessage message;
  CHECK_STATUS(message.decode(peer.body_at(last), peer.body_length_at(last), peer.descriptors_at(last)), Status::ok);
  CHECK(message.surfaces() == av::SurfacePair(9u, 10u));
  CHECK_EQ(message.count(), 1u);
  CHECK_EQ(message.regions()[0].height(), 6u);
  peer.queue_reply(copying.sequence(), Status::ok, 0u);
  copying.plane().take_answers();
  CHECK(copying.copied());
  copying.send();
  peer.queue_reply(copying.sequence(), Status::not_found, 0u);
  copying.plane().take_answers();
  CHECK(!copying.copied());
  CHECK_EQ(copying.qemu().renderer_kills(), 0u);
  CHECK(copying.plane().invariants_hold()); }

TEST(renderer_context_plane_copy_surface, one_unanswered_in_time_is_refused_and_its_late_answer_changes_nothing)
{ CopyingPlane copying;
  copying.send();
  const std::uint64_t late = copying.sequence();
  copying.qemu().set_clock(copy_deadline);
  CHECK(!copying.copied());
  copying.plane().take_answers();
  CHECK_EQ(copying.qemu().renderer_kills(), 0u);
  copying.send();
  copying.rig().peer().queue_reply(late, Status::ok, 0u);
  copying.plane().take_answers();
  CHECK_EQ(copying.qemu().renderer_kills(), 0u);
  CHECK(copying.plane().alive());
  copying.rig().peer().queue_reply(copying.sequence(), Status::not_found, 0u);
  copying.plane().take_answers();
  CHECK(!copying.copied());
  CHECK(copying.plane().invariants_hold()); }

TEST(renderer_context_plane_copy_surface, one_withdrawn_before_the_main_loop_ran_is_never_sent)
{ CopyingPlane copying;
  copying.post();
  copying.qemu().set_clock(copy_deadline);
  CHECK(!copying.copied());
  CHECK_EQ(copying.qemu().run_main_loop(), 1u);
  CHECK_EQ(copying.requests(), 0u); }

TEST(renderer_context_plane_copy_surface, copies_again_once_a_lost_renderer_is_back)
{ CopyingPlane copying;
  copying.send();
  copying.rig().peer().speak_again();
  copying.qemu().renderer_gone();
  copying.plane().renderer_lost();
  CHECK(!copying.copied());
  copying.plane().take_answers();
  CHECK(copying.plane().alive());
  CHECK_EQ(copying.plane().epoch(), 2u);
  copying.send();
  copying.rig().peer().queue_reply(copying.sequence(), Status::ok, 0u);
  copying.plane().take_answers();
  CHECK(copying.copied());
  CHECK(copying.plane().invariants_hold()); }

TEST(renderer_context_plane_copy_surface, one_unanswered_long_after_its_wait_ended_ends_the_renderer)
{ CopyingPlane copying;
  copying.send();
  constexpr std::uint64_t overdue = started_at + RendererContextPlane::copy_patience_ns;
  CHECK_EQ(copying.qemu().armed_renderer_deadline(), overdue);
  copying.qemu().set_clock(copy_deadline);
  CHECK(!copying.copied());
  copying.send();
  copying.rig().peer().queue_reply(copying.sequence(), Status::no_space, 0u);
  copying.plane().take_answers();
  CHECK(!copying.copied());
  CHECK_EQ(copying.qemu().armed_renderer_deadline(), overdue);
  copying.qemu().set_clock(overdue - 1u);
  copying.plane().take_answers();
  CHECK_EQ(copying.qemu().renderer_kills(), 0u);
  copying.qemu().set_clock(overdue);
  copying.plane().take_answers();
  CHECK_EQ(copying.qemu().renderer_kills(), 1u);
  CHECK_EQ(copying.qemu().renderer_starts(), 2u);
  CHECK(copying.plane().invariants_hold()); }

TEST(renderer_context_plane_copy_surface, one_stuck_behind_an_answered_copy_ends_the_renderer_although_later_ones_find_no_space)
{ CopyingPlane            copying;
  constexpr std::uint64_t wait = std::uint64_t{copy_wait_ms} * 1000000u;
  std::uint64_t           sent[4] = {};
  for (std::uint32_t round = 0u; round < 4u; round++) {
      copying.send();
      sent[round] = copying.sequence();
      if (round == 2u) copying.rig().peer().queue_reply(sent[0], Status::ok, 0u);
      if (round == 3u) copying.rig().peer().queue_reply(sent[3], Status::no_space, 0u);
      copying.plane().take_answers();
      copying.qemu().set_clock(started_at + (round + 1u) * wait);
      CHECK(!copying.copied());
  }
  CHECK_EQ(copying.qemu().renderer_kills(), 0u);
  CHECK_EQ(copying.qemu().armed_renderer_deadline(), started_at + wait + RendererContextPlane::copy_patience_ns);
  copying.plane().take_answers();
  CHECK_EQ(copying.qemu().renderer_kills(), 1u); }

TEST(renderer_context_plane_copy_surface, one_sent_with_four_unanswered_is_still_answered_before_they_end_the_renderer)
{ CopyingPlane copying;
  for (std::uint32_t round = 0u; round < 4u; round++) {
      copying.send();
      copying.qemu().set_clock(started_at + (round + 1u) * std::uint64_t{copy_wait_ms} * 1000000u);
      CHECK(!copying.copied());
  }
  copying.send();
  CHECK_EQ(copying.qemu().armed_renderer_deadline(), started_at + RendererContextPlane::copy_patience_ns);
  copying.rig().peer().queue_reply(copying.sequence(), Status::ok, 0u);
  copying.plane().take_answers();
  CHECK(copying.copied());
  CHECK_EQ(copying.qemu().renderer_kills(), 1u); }

TEST(renderer_context_plane_copy_surface, slow_copies_answered_after_their_waits_never_end_the_renderer)
{ CopyingPlane  copying;
  std::uint64_t now = started_at;
  std::uint64_t late = 0u;
  for (std::uint32_t round = 0u; round < 6u; round++) {
      copying.send();
      const std::uint64_t sent = copying.sequence();
      now += std::uint64_t{copy_wait_ms} * 1000000u;
      copying.qemu().set_clock(now);
      CHECK(!copying.copied());
      if (late != 0u) copying.rig().peer().queue_reply(late, Status::ok, 0u);
      copying.plane().take_answers();
      late = sent;
  }
  CHECK_EQ(copying.qemu().renderer_kills(), 0u);
  CHECK(copying.plane().alive()); }

TEST(renderer_context_plane_send_copy, with_no_copy_asked_sends_nothing_and_sends_one_only_once)
{ CopyingPlane copying;
  copying.plane().send_copy();
  CHECK_EQ(copying.requests(), 0u);
  copying.send();
  copying.plane().send_copy();
  CHECK_EQ(copying.requests(), 1u);
  copying.rig().peer().queue_reply(copying.sequence(), Status::ok, 0u);
  copying.plane().take_answers();
  CHECK(copying.copied()); }

TEST(renderer_context_plane_refuse_copies, ends_the_copy_out_and_the_renderer_goes_on)
{ CopyingPlane copying;
  copying.send();
  copying.plane().refuse_copies();
  CHECK(!copying.copied());
  copying.rig().peer().queue_reply(copying.sequence(), Status::ok, 0u);
  copying.plane().take_answers();
  CHECK_EQ(copying.qemu().renderer_kills(), 0u);
  CHECK(copying.plane().alive());
  CHECK(copying.plane().invariants_hold()); }

TEST(renderer_context_plane_abandon_copies, ends_the_copy_out_and_refuses_the_next_at_once)
{ CopyingPlane copying;
  copying.send();
  copying.plane().abandon_copies();
  CHECK(!copying.copied());
  const AvCopyRegion region = {0u, 0u, 0u, 0u, 16u, 2u};
  CHECK(!copying.plane().copy_surface(nullptr, av::SurfacePair(9u, 10u), &region, 1u, 2000u));
  CHECK_EQ(copying.requests(), 1u);
  CHECK_EQ(copying.qemu().renderer_kills(), 0u);
  CHECK(copying.plane().invariants_hold());
  RendererContextPlaneProbe::release_copy_handles(copying.plane()); }

TEST(renderer_context_plane_copy_surface, a_renderer_that_dies_refuses_the_copy_at_once_and_the_next_until_it_is_back)
{ CopyingPlane copying;
  copying.send();
  copying.qemu().renderer_gone();
  copying.plane().renderer_lost();
  CHECK(!copying.copied());
  CHECK(!copying.plane().alive());
  const std::uint32_t requests = copying.requests();
  copying.send();
  CHECK(!copying.copied());
  CHECK_EQ(copying.requests(), requests);
  CHECK(copying.plane().invariants_hold()); }

TEST(renderer_context_plane_copy_surface, a_send_that_fails_or_a_garbled_reply_ends_the_renderer_and_refuses_the_copy)
{ { CopyingPlane copying;
    copying.post();
    copying.qemu().fail_renderer_send_at(1u);
    CHECK_EQ(copying.qemu().run_main_loop(), 1u);
    CHECK(!copying.copied());
    CHECK_EQ(copying.qemu().renderer_kills(), 1u); }
  CopyingPlane copying;
  copying.send();
  copying.rig().peer().queue_reply(copying.sequence(), copying.sequence() + 1u, Status::ok);
  copying.plane().take_answers();
  CHECK(!copying.copied());
  CHECK_EQ(copying.qemu().renderer_kills(), 1u);
  CHECK(copying.plane().invariants_hold()); }

TEST(renderer_context_plane_copy_surface, a_stop_ends_the_copy_out_and_later_ones_are_refused_without_the_main_loop)
{ CopyingPlane copying;
  copying.send();
  copying.plane().stop();
  CHECK(!copying.copied());
  const AvCopyRegion region = {0u, 0u, 0u, 0u, 4u, 4u};
  CHECK(!copying.plane().copy_surface(uuid, av::SurfacePair(9u, 10u), &region, 1u, copy_wait_ms));
  CHECK_EQ(copying.qemu().run_main_loop(), 0u); }

TEST(renderer_context_plane_invariants, a_copy_numbered_with_none_sent_breaks_them)
{ CopyingPlane copying;
  CHECK(copying.plane().invariants_hold());
  RendererContextPlaneProbe::number_copy(copying.plane(), 5u);
  CHECK(!copying.plane().invariants_hold());
  RendererContextPlaneProbe::number_copy(copying.plane(), 0u);
  CHECK(copying.plane().invariants_hold()); }

TEST(renderer_context_plane_invariants, a_copy_watched_with_no_renderer_breaks_them)
{ CopyingPlane copying;
  copying.plane().stop();
  CHECK(copying.plane().invariants_hold());
  RendererContextPlaneProbe::watch_copy(copying.plane(), 5u);
  CHECK(!copying.plane().invariants_hold());
  RendererContextPlaneProbe::watch_copy(copying.plane(), 0u);
  CHECK(copying.plane().invariants_hold()); }

TEST(renderer_context_plane_initialize, without_a_lock_for_the_copies_is_out_of_memory)
{ PostingPlane rig;
  CHECK_STATUS(rig.plane().initialize(), Status::invalid_state);
  CHECK_STATUS(rig.plane().configure(renderer_path, executor_path), Status::ok);
  rig.qemu().fail_mutex_at(1u);
  CHECK_STATUS(rig.plane().initialize(), Status::no_memory);
  CHECK_STATUS(rig.plane().initialize(), Status::ok); }
