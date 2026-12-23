#include "core/support/status.hpp"
#include "device/context/context_reply.hpp"
#include "core/trace/state_writer.hpp"
#include "device/abi/av_executor.h"
#include "device/context/local_context_plane.hpp"
#include "device/fence/fence_interrupts.hpp"
#include "device/memory/blob_table.hpp"
#include "device/memory/host_blob_table.hpp"
#include "device/threading/errand.hpp"
#include "device/threading/service_thread.hpp"
#include "harness/context/guest_blob_maker.hpp"
#include "device/recording/wire_recorder.hpp"
#include "proto/resources/surface_pair.hpp"
#include "proto/resources/surface_point.hpp"
#include "harness/context/local_context_plane_probe.hpp"
#include "harness/executor/mock_executor_ops.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/mock_host.hpp"
#include "harness/memory/host_blob_maker.hpp"
#include "proto/resources/host_blob_id.hpp"
#include "harness/context/ring_blob_writer.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/context/context_capacity.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/context/gpu_identity.hpp"
#include "proto/context/protocol_version.hpp"
#include "proto/resources/host_memory_request.hpp"

#include <cstdint>
#include <cstring>
#include <sched.h>
#include <unistd.h>

namespace av {

struct DeviceContextTableProbe {
    static ExecutorShares &shares(DeviceContextTable &table) { return table.shares_; }
};

}

using av::BlobTable;
using av::FenceInterrupts;
using av::LocalContextPlane;
using av::LocalContextPlaneProbe;
using av::MockExecutorOps;
using av::MockHost;
using av::Status;

namespace {

constexpr std::uint32_t vulkan_only = 1u << static_cast<std::uint32_t>(av::SubApi::vulkan);
constexpr std::uint32_t ring = 1u;
constexpr std::uint32_t fence = 2u;
constexpr std::uint64_t memory_name = 0x7F3A00001000u;

Status create_unheld(av::ContextPlane &plane, std::uint32_t id, const char *name)
{
    av::ContextReply unheld;
    return plane.create(id, name, unheld);
}

Status bind_unheld(av::ContextPlane &plane, std::uint32_t id, const av::ContextSetup &setup, const av::CapsetInfo &capset)
{
    av::ContextReply unheld;
    return plane.bind(id, setup, capset, unheld);
}

class Fixture {
public:
    explicit Fixture(std::uint32_t sub_apis = vulkan_only)
        : blobs_(host_), maker_(host_, blobs_), owners_(host_), interrupts_(host_), recorder_(host_), ops_(sub_apis),
          plane_(host_, blobs_, owners_, interrupts_, recorder_), host_maker_(host_, owners_)
    {
        host_.set_hostmem_size(0x10000u);
        static_cast<void>(blobs_.initialize());
        static_cast<void>(maker_.create(ring, 0x2000u));
        static_cast<void>(maker_.create(fence, 0x1000u));
        av::RingBlobWriter(blobs_).write_header(ring, 12u);
    }
    ~Fixture()
    {
        plane_.destroy_all();
        static_cast<void>(host_maker_.settle());
    }

    MockHost          &host() { return host_; }
    LocalContextPlane &plane() { return plane_; }
    MockExecutorOps   &ops() { return ops_; }
    av::HostBlobTable &owners() { return owners_; }
    void               rings(std::uint32_t first, std::uint32_t count)
    {
        for (std::uint32_t id = first; id < first + 2u * count; id += 2u) {
            static_cast<void>(maker_.create(id, 0x2000u));
            static_cast<void>(maker_.create(id + 1u, 0x1000u));
            av::RingBlobWriter(blobs_).write_header(id, 12u);
        }
    }
    av::HostBlobMaker &host_maker() { return host_maker_; }

private:
    MockHost          host_;
    BlobTable         blobs_;
    av::GuestBlobMaker maker_;
    av::HostBlobTable owners_;
    FenceInterrupts   interrupts_;
    av::WireRecorder  recorder_;
    MockExecutorOps   ops_;
    LocalContextPlane plane_;
    av::HostBlobMaker host_maker_;
};

const std::uint8_t uuid[av::GpuIdentity::uuid_bytes] = {7u};

av::CapsetInfo capset()
{
    return av::CapsetInfo(av::ProtocolVersion(1u, 0u), 1u, 64u, 12u, 24u, 0u,
                          av::GpuIdentity(0u, 0u, 0u, uuid, 0u, 0u, ""));
}

av::ContextSetup setup(std::uint32_t doorbell)
{
    return av::ContextSetup(av::ProtocolVersion(1u, 0u), av::SubApi::vulkan, ring, 12u, fence, doorbell, 0u);
}

}

TEST(local_context_plane, answers_what_the_library_it_accepted_offers)
{ Fixture fixture;
  CHECK_STATUS(fixture.plane().accept(nullptr), Status::ok);
  CHECK_EQ(fixture.plane().sub_apis(), 0u);
  fixture.ops().editable().abi_version = 0u;
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::invalid_parameter);
  fixture.ops().editable().abi_version = AV_EXECUTOR_ABI_VERSION;
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  CHECK_EQ(fixture.plane().sub_apis(), vulkan_only);
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::invalid_state); }

TEST(local_context_plane, starting_opens_the_domain_with_the_capset_s_vram_reserve)
{ Fixture fixture;
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  const std::uint8_t other_gpu[16] = {1u};
  av::CapsetInfo capset;
  capset.reserve_vram(4096u);
  CHECK_STATUS(fixture.plane().start(other_gpu, capset), Status::ok);
  CHECK_EQ(fixture.ops().last_vram_reserve_mib(), 4096u); }

TEST(local_context_plane, starting_opens_the_domain_with_the_host_ram_the_capset_declares)
{ Fixture fixture;
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  const std::uint8_t other_gpu[16] = {1u};
  const av::CapsetInfo capset(av::ProtocolVersion(av::ProtocolVersion::current_major, av::ProtocolVersion::current_minor),
                              1u, 64u, 12u, 24u, 0u,
                              av::GpuIdentity(0x1002u, 0x7550u, av::GpuIdentity::discrete_gpu, other_gpu, 1u << 30,
                                              13ull << 30, "gpu"));
  CHECK_STATUS(fixture.plane().start(other_gpu, capset), Status::ok);
  CHECK_EQ(fixture.ops().last_host_ram_bytes(), 13ull << 30); }

TEST(local_context_plane, starting_hands_the_executor_the_host_ram_floor_the_capset_carries)
{ Fixture fixture;
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  const std::uint8_t other_gpu[16] = {1u};
  av::CapsetInfo capset(av::ProtocolVersion(av::ProtocolVersion::current_major, av::ProtocolVersion::current_minor),
                        1u, 64u, 12u, 24u, 0u,
                        av::GpuIdentity(0x1002u, 0x7550u, av::GpuIdentity::discrete_gpu, other_gpu, 1u << 30,
                                        13ull << 30, "gpu"));
  capset.floor_host_ram(7ull << 30);
  CHECK_STATUS(fixture.plane().start(other_gpu, capset), Status::ok);
  CHECK_EQ(fixture.ops().last_host_ram_floor_bytes(), 7ull << 30); }

TEST(local_context_plane, starting_tells_the_executor_the_guest_pat_is_honoured_only_when_the_capset_says_so)
{ const std::uint8_t other_gpu[16] = {1u};
  av::CapsetInfo capset(av::ProtocolVersion(av::ProtocolVersion::current_major, av::ProtocolVersion::current_minor),
                        1u, 64u, 12u, 24u, 0u,
                        av::GpuIdentity(0x8086u, 0x3185u, av::GpuIdentity::integrated_gpu, other_gpu, 1u << 30,
                                        4ull << 30, "gpu"));
  Fixture plain;
  CHECK_STATUS(plain.plane().accept(&plain.ops().table()), Status::ok);
  CHECK_STATUS(plain.plane().start(other_gpu, capset), Status::ok);
  CHECK_EQ(plain.ops().last_domain_flags(), 0u);
  capset.announce(av::CapsetInfo::feature_guest_pat_honoured);
  Fixture honoured;
  CHECK_STATUS(honoured.plane().accept(&honoured.ops().table()), Status::ok);
  CHECK_STATUS(honoured.plane().start(other_gpu, capset), Status::ok);
  CHECK_EQ(honoured.ops().last_domain_flags(), std::uint32_t{AV_DOMAIN_GUEST_PAT_HONOURED}); }

TEST(local_context_plane, shares_memory_as_its_executor_answers_for_the_domain_it_opened)
{ Fixture sharing;
  CHECK_STATUS(sharing.plane().accept(&sharing.ops().table()), Status::ok);
  CHECK(!sharing.plane().shares_memory());
  CHECK_EQ(sharing.ops().sharing_questions(), 0u);
  CHECK_STATUS(sharing.plane().start(uuid, capset()), Status::ok);
  CHECK(sharing.plane().shares_memory());
  CHECK_EQ(sharing.ops().last_sharing_domain(), sharing.plane().memory_domain());
  Fixture unshared;
  unshared.ops().share_no_memory();
  CHECK_STATUS(unshared.plane().accept(&unshared.ops().table()), Status::ok);
  CHECK_STATUS(unshared.plane().start(uuid, capset()), Status::ok);
  CHECK(unshared.plane().memory_domain() != 0u);
  CHECK(!unshared.plane().shares_memory());
  CHECK_EQ(unshared.ops().sharing_questions(), 1u); }

TEST(local_context_plane, a_plane_with_no_executor_or_no_domain_shares_no_memory)
{ Fixture none;
  CHECK_STATUS(none.plane().accept(nullptr), Status::ok);
  CHECK_STATUS(none.plane().start(uuid, capset()), Status::ok);
  CHECK(!none.plane().shares_memory());
  Fixture refused;
  refused.ops().refuse_domain_at(1u);
  CHECK_STATUS(refused.plane().accept(&refused.ops().table()), Status::ok);
  CHECK_STATUS(refused.plane().start(uuid, capset()), Status::ok);
  CHECK_EQ(refused.plane().memory_domain(), 0u);
  CHECK(!refused.plane().shares_memory());
  CHECK_EQ(refused.ops().sharing_questions(), 0u); }

TEST(local_context_plane, a_placed_request_is_made_on_the_worker_of_the_context_that_asked_and_by_no_other)
{ Fixture fixture;
  const av::HostMemoryRequest placed(av::HostMemoryRequest::Kind::placed, 3u);
  const std::uint32_t         blob = av::HostBlobId::first;
  CHECK_STATUS(fixture.plane().initialize(), Status::ok);
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  CHECK_STATUS(fixture.host_maker().initialize(fixture.plane()), Status::ok);
  CHECK_STATUS(fixture.host_maker().create(blob, 3u, placed, 0x2000u, memory_name), Status::no_memory);
  CHECK_STATUS(create_unheld(fixture.plane(), 3u, "test"), Status::ok);
  CHECK_STATUS(fixture.host_maker().create(blob, 3u, placed, 0x2000u, memory_name), Status::no_memory);
  CHECK_EQ(fixture.ops().placements(), 0u);
  CHECK_STATUS(bind_unheld(fixture.plane(), 3u, setup(5u), capset()), Status::ok);
  Status asked = Status::no_memory;
  for (std::uint32_t attempt = 0u; attempt < 5000u && asked == Status::no_memory; attempt++) {
      asked = fixture.host_maker().create(blob, 3u, placed, 0x2000u, memory_name);
      if (asked == Status::no_memory) ::usleep(1000u);
  }
  CHECK_STATUS(asked, Status::ok);
  CHECK(fixture.owners().owns(3u, blob));
  CHECK_EQ(fixture.ops().placements(), 1u);
  CHECK_EQ(fixture.ops().last_placement().request, placed.encoded());
  CHECK_EQ(fixture.ops().last_placement().size, 0x2000u);
  CHECK_EQ(fixture.ops().last_placement().key, memory_name);
  CHECK_EQ(fixture.host().unclaimed_violations(), 0u);
  fixture.ops().refuse_placement_at(1u);
  CHECK_STATUS(fixture.host_maker().create(blob + 1u, 3u, placed, 0x2000u, memory_name + 8u), Status::no_memory);
  CHECK(!fixture.owners().contains(blob + 1u)); }

TEST(local_context_plane, a_placed_heap_request_is_routed_like_a_placed_one_and_not_allocated)
{ Fixture fixture;
  AvHostMemory memory = {-1, 0u, 0u};
  const av::HostMemoryRequest heap(av::HostMemoryRequest::Kind::placed_heap, 0u);
  CHECK_STATUS(fixture.plane().initialize(), Status::ok);
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  CHECK_STATUS(fixture.host_maker().initialize(fixture.plane()), Status::ok);
  CHECK_STATUS(fixture.host_maker().create(av::HostBlobId::first, 3u, heap, 0x2000u, memory_name), Status::no_memory);
  CHECK_STATUS(fixture.plane().allocate_memory(3u, 0x01000000u, 0x2000u, heap.encoded(), memory), Status::not_supported);
  CHECK_EQ(fixture.ops().memory_allocations(), 0u); }

TEST(local_context_plane, allocates_and_frees_host_memory_in_the_device_s_domain)
{ Fixture fixture;
  AvHostMemory memory = {-1, 0u, 0u};
  CHECK_STATUS(fixture.plane().allocate_memory(3u, 0x01000000u, 0x2000u, 1u, memory), Status::no_memory);
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  CHECK_STATUS(fixture.plane().allocate_memory(3u, 0x01000000u, 0x2000u, 1u, memory), Status::no_memory);
  CHECK_EQ(fixture.ops().memory_allocations(), 0u);
  fixture.plane().free_memory(0x01000000u);
  CHECK_EQ(fixture.ops().memory_frees(), 0u);
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  CHECK_STATUS(fixture.plane().allocate_memory(3u, 0x01000000u, 0x2000u, 1u, memory), Status::ok);
  CHECK(fixture.host().descriptor_open(memory.fd));
  CHECK_EQ(memory.size, 0x2000u);
  CHECK_EQ(memory.caching, static_cast<std::uint32_t>(AV_MEMORY_WRITE_BACK));
  const MockExecutorOps::MemoryRequest asked = fixture.ops().last_memory_request();
  CHECK_EQ(asked.domain, fixture.ops().last_opened_domain());
  CHECK_EQ(asked.key, 0x01000000u);
  CHECK_EQ(asked.size, 0x2000u);
  CHECK_EQ(asked.request, 1u);
  fixture.ops().refuse_memory_at(1u);
  AvHostMemory refused = {-1, 0u, 0u};
  CHECK_STATUS(fixture.plane().allocate_memory(3u, 0x01000001u, 0x1000u, 1u, refused), Status::no_memory);
  CHECK_EQ(refused.fd, -1);
  fixture.plane().free_memory(0x01000000u);
  CHECK_EQ(fixture.ops().memory_frees(), 1u);
  CHECK_EQ(fixture.ops().live_memory(), 0u);
  fixture.host().close_descriptor(memory.fd); }

TEST(local_context_plane, reads_staged_frames_through_its_library)
{ Fixture fixture;
  const av::SurfacePoint frame(3u, 9u);
  CHECK(!fixture.plane().reads_frames());
  AvFrameView view = {};
  CHECK(!fixture.plane().map_frame(uuid, frame, 1u, view));
  static const std::uint8_t pixels[16] = {};
  fixture.ops().serve_frame(3u, 9u, AvFrameView{pixels, 16u, 4u, 1u, 0u});
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  CHECK(fixture.plane().reads_frames());
  CHECK(!fixture.plane().map_frame(uuid, frame, 1u, view));
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  CHECK(!fixture.plane().map_frame(uuid, av::SurfacePoint(3u, 8u), 1u, view));
  CHECK(fixture.plane().map_frame(uuid, frame, 1u, view));
  CHECK(view.pixels == pixels);
  CHECK_EQ(view.width, 4u);
  fixture.plane().unmap_frame(uuid, frame);
  CHECK_EQ(fixture.ops().frame_unmaps(), 1u);
  CHECK(!fixture.plane().map_frame(uuid, frame, 1u, view)); }

TEST(local_context_plane, initialize_fails_only_when_a_lock_cannot_be_made)
{ { Fixture fixture;
    fixture.host().fail_mutex_at(1u);
    CHECK_STATUS(fixture.plane().initialize(), Status::no_memory); }
  { Fixture fixture;
    fixture.host().fail_mutex_at(2u);
    CHECK_STATUS(fixture.plane().initialize(), Status::no_memory); }
  Fixture fixture;
  CHECK_STATUS(fixture.plane().initialize(), Status::ok);
  CHECK_STATUS(fixture.plane().initialize(), Status::ok);
  CHECK(fixture.plane().invariants_hold()); }

TEST(local_context_plane, runs_contexts_through_its_table)
{ Fixture fixture;
  av::ContextPlane &plane = fixture.plane();
  CHECK_STATUS(plane.initialize(), Status::ok);
  CHECK_STATUS(plane.accept(&fixture.ops().table()), Status::ok);
  CHECK_STATUS(plane.start(uuid, capset()), Status::ok);
  CHECK_STATUS(create_unheld(fixture.plane(), 0u, "test"), Status::invalid_parameter);
  CHECK_STATUS(create_unheld(fixture.plane(), 3u, "test"), Status::ok);
  CHECK_STATUS(create_unheld(fixture.plane(), 3u, "test"), Status::conflict);
  CHECK(fixture.plane().holds(3u));
  CHECK(!fixture.plane().holds(4u));
  CHECK_EQ(fixture.plane().live(), 1u);
  CHECK_STATUS(bind_unheld(fixture.plane(), 4u, setup(5u), capset()), Status::invalid_parameter);
  CHECK(!fixture.plane().holds_doorbell(5u));
  CHECK_STATUS(bind_unheld(fixture.plane(), 3u, setup(5u), capset()), Status::ok);
  CHECK(LocalContextPlaneProbe::table(fixture.plane()).find(3u)->binding().bound());
  CHECK(fixture.plane().holds_doorbell(5u));
  CHECK_STATUS(create_unheld(fixture.plane(), 6u, "test"), Status::ok);
  CHECK(!LocalContextPlaneProbe::table(fixture.plane()).can_share(6u, 3u));
  CHECK(fixture.plane().invariants_hold());
  CHECK_STATUS(fixture.plane().destroy(3u), Status::ok);
  CHECK_STATUS(fixture.plane().destroy(3u), Status::not_found);
  CHECK(!fixture.plane().holds_doorbell(5u));
  CHECK_EQ(fixture.plane().live(), 1u);
  CHECK(fixture.host().wait_for_main_loop_work(1u, 5000u));
  CHECK_EQ(fixture.host().run_main_loop(), 1u); }

TEST(local_context_plane, a_direct3d_context_binds_as_a_lane_of_a_bound_direct3d_session_up_to_the_lane_limit)
{ Fixture fixture(static_cast<std::uint32_t>(av::SubApi::d3d));
  constexpr std::uint32_t lanes = av::context_capacity::lanes, first_blob = 10u, first_lane = 20u;
  const av::CapsetInfo d3d(av::ProtocolVersion(av::ProtocolVersion::current_major, 0u), static_cast<std::uint32_t>(av::SubApi::d3d), 64u, 12u,
                           24u, 0u, av::GpuIdentity(0u, 0u, 0u, uuid, 0u, 0u, ""));
  const auto lane = [](std::uint32_t index, std::uint32_t session) {
      return av::ContextSetup(av::ProtocolVersion(av::ProtocolVersion::current_major, 0u), av::SubApi::d3d, first_blob + 2u * index, 12u,
                              first_blob + 2u * index + 1u, 6u + index, 0u, av::GlContextOptions().sharing(session));
  };
  CHECK_STATUS(fixture.plane().initialize(), Status::ok);
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  CHECK_STATUS(fixture.plane().start(uuid, d3d), Status::ok);
  fixture.rings(first_blob, lanes + 1u);
  CHECK_STATUS(create_unheld(fixture.plane(), 3u, "session"), Status::ok);
  for (std::uint32_t index = 0u; index <= lanes; index++)
      CHECK_STATUS(create_unheld(fixture.plane(), first_lane + index, "lane"), Status::ok);
  CHECK_STATUS(bind_unheld(fixture.plane(), first_lane, lane(0u, 3u), d3d), Status::invalid_parameter);
  const av::ContextSetup session(av::ProtocolVersion(av::ProtocolVersion::current_major, 0u), av::SubApi::d3d, ring, 12u, fence, 5u, 0u);
  CHECK_STATUS(bind_unheld(fixture.plane(), 3u, session, d3d), Status::ok);
  av::ExecutorShares &shares = av::DeviceContextTableProbe::shares(LocalContextPlaneProbe::table(fixture.plane()));
  for (std::uint32_t spins = 0u; spins < 50000000u && shares.published() == 0u; spins++) sched_yield();
  CHECK_EQ(shares.published(), 1u);
  for (std::uint32_t index = 0u; index < lanes; index++) {
      CHECK_STATUS(bind_unheld(fixture.plane(), first_lane + index, lane(index, 3u), d3d), Status::ok);
      CHECK_EQ(LocalContextPlaneProbe::table(fixture.plane()).find(first_lane + index)->lane_of(), 3u);
  }
  CHECK_STATUS(bind_unheld(fixture.plane(), first_lane + lanes, lane(lanes, 3u), d3d), Status::invalid_parameter);
  CHECK_STATUS(bind_unheld(fixture.plane(), first_lane + lanes, lane(lanes, first_lane), d3d), Status::invalid_parameter);
  CHECK(!fixture.plane().holds_doorbell(6u + lanes));
  CHECK(!LocalContextPlaneProbe::table(fixture.plane()).find(first_lane + lanes)->binding().bound());
  CHECK(fixture.plane().invariants_hold()); }

TEST(local_context_plane, opens_the_device_s_domain_once_and_closes_it_as_it_goes)
{ MockExecutorOps ops(vulkan_only);
  { MockHost          host;
    BlobTable         blobs(host);
    av::HostBlobTable owners(host);
    FenceInterrupts   interrupts(host);
    av::WireRecorder  recorder(host);
    LocalContextPlane plane(host, blobs, owners, interrupts, recorder);
    CHECK_STATUS(plane.initialize(), Status::ok);
    CHECK_STATUS(plane.accept(&ops.table()), Status::ok);
    CHECK_STATUS(plane.start(uuid, capset()), Status::ok);
    CHECK_STATUS(plane.start(uuid, capset()), Status::ok);
    CHECK_EQ(ops.domains_opened(), 1u);
    CHECK_EQ(ops.last_domain_gpu(), 7u);
    plane.destroy_all();
    CHECK_EQ(ops.domains_closed(), 0u); }
  CHECK_EQ(ops.domains_closed(), 1u);
  MockHost          host;
  BlobTable         blobs(host);
  av::HostBlobTable owners(host);
  FenceInterrupts   interrupts(host);
  av::WireRecorder  recorder(host);
  LocalContextPlane plane(host, blobs, owners, interrupts, recorder);
  CHECK_STATUS(plane.accept(&ops.table()), Status::ok);
  ops.refuse_domain_at(1u);
  CHECK_STATUS(plane.start(uuid, capset()), Status::ok);
  CHECK_EQ(ops.domains_opened(), 1u); }

TEST(local_context_plane_stop, destroys_the_contexts_and_closes_the_domain_and_a_start_opens_it_again)
{ Fixture fixture;
  CHECK_STATUS(fixture.plane().initialize(), Status::ok);
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  fixture.plane().stop();
  CHECK_EQ(fixture.ops().domains_closed(), 0u);
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  CHECK_STATUS(create_unheld(fixture.plane(), 3u, "test"), Status::ok);
  fixture.plane().stop();
  CHECK_EQ(fixture.plane().live(), 0u);
  CHECK_EQ(fixture.ops().domains_closed(), 1u);
  CHECK_EQ(fixture.plane().memory_domain(), 0u);
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  CHECK_EQ(fixture.ops().domains_opened(), 2u);
  CHECK(fixture.plane().invariants_hold()); }

TEST(local_context_plane, a_guest_release_tells_the_library_in_the_device_s_domain)
{ Fixture fixture;
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  CHECK_STATUS(fixture.plane().initialize(), Status::ok);
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  fixture.plane().shared_released(uuid, 7u);
  CHECK_EQ(fixture.ops().shared_releases(), 1u);
  CHECK(fixture.ops().last_shared_release() == 7u);
  CHECK(fixture.ops().last_domain() != 0u);
  fixture.plane().shared_released(uuid, 0u);
  CHECK_EQ(fixture.ops().shared_releases(), 2u);
  CHECK(fixture.ops().last_shared_release() == 0u); }

TEST(local_context_plane, an_image_nothing_published_is_neither_exported_nor_read)
{ Fixture fixture;
  CHECK_STATUS(fixture.plane().initialize(), Status::ok);
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  AvExportedImage image = {};
  CHECK(!fixture.plane().export_image(uuid, 9u, image));
  std::uint32_t pixels[4] = {};
  CHECK(!fixture.plane().read_image(uuid, 9u, pixels, 8u, 2u, 2u)); }

TEST(local_context_plane, reports_its_contexts)
{ Fixture fixture;
  CHECK_STATUS(fixture.plane().initialize(), Status::ok);
  char bytes[512];
  av::StateWriter writer(bytes, sizeof bytes);
  writer.open("device", 0u);
  fixture.plane().report(writer);
  CHECK(std::strstr(writer.dump(), "contexts/0 live=0") != nullptr);
  CHECK(std::strstr(writer.dump(), "shared/0") == nullptr); }

TEST(local_context_plane, the_renderers_hooks_change_nothing_in_process)
{ Fixture fixture;
  CHECK_STATUS(fixture.plane().initialize(), Status::ok);
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  CHECK_STATUS(create_unheld(fixture.plane(), 3u, "test"), Status::ok);
  CHECK_STATUS(bind_unheld(fixture.plane(), 3u, setup(5u), capset()), Status::ok);
  const std::uint32_t threads = fixture.host().live_threads();
  av::ContextPlane &plane = fixture.plane();
  plane.blob_created(ring);
  plane.blob_released(fence);
  plane.interrupts_changed(false);
  plane.interrupts_changed(true);
  plane.renderer_lost();
  CHECK_EQ(plane.live(), 1u);
  CHECK(plane.holds(3u));
  CHECK(plane.holds_doorbell(5u));
  CHECK(LocalContextPlaneProbe::table(fixture.plane()).find(3u)->binding().bound());
  CHECK_EQ(fixture.host().live_threads(), threads);
  CHECK_EQ(fixture.host().live_doorbells(), 1u);
  CHECK_EQ(fixture.host().raised(5u), 0u);
  CHECK(plane.invariants_hold()); }

TEST(local_context_plane, exports_surfaces_through_its_library)
{ Fixture fixture;
  CHECK(!fixture.plane().exports_surfaces());
  AvExportedImage image = {};
  CHECK(!fixture.plane().export_surface(uuid, 5u, 0u, image));
  fixture.ops().serve_surface(5u, AvExportedImage{11, 0u, 8u, 8u, 32u, 0u, 0x34325241u, 0u, 0u}, 3u, 12);
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  CHECK(fixture.plane().exports_surfaces());
  CHECK(!fixture.plane().export_surface(uuid, 5u, 0u, image));
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  CHECK(fixture.plane().export_surface(uuid, 5u, 0u, image));
  CHECK_EQ(image.fd, 11);
  CHECK_EQ(image.width, 8u);
  std::uint64_t writes = 0u;
  int           sync_fd = -1;
  CHECK(!fixture.plane().sync_surface(uuid, 6u, 0u, writes, sync_fd));
  CHECK(fixture.plane().sync_surface(uuid, 5u, 0u, writes, sync_fd));
  CHECK_EQ(writes, 3u);
  CHECK_EQ(sync_fd, 12); }

TEST(local_context_plane, names_the_domain_its_library_opened_and_composes_as_the_library_does)
{ Fixture fixture;
  CHECK_EQ(fixture.plane().memory_domain(), 0u);
  CHECK(!fixture.plane().composes());
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  CHECK_EQ(fixture.plane().memory_domain(), 0u);
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  CHECK(fixture.plane().memory_domain() != 0u);
  CHECK_EQ(fixture.plane().memory_domain(), fixture.ops().last_opened_domain());
  CHECK(!fixture.plane().composes());
  fixture.ops().editable().compose_planes = +[](void *, std::uint32_t, const AvScanoutPlane *, std::uint32_t,
                                                std::uint32_t, std::uint32_t, AvExportedImage *) -> std::uint32_t {
      return AV_EXECUTED;
  };
  CHECK(fixture.plane().composes()); }

TEST(local_context_plane, exports_images_from_any_thread)
{ Fixture fixture;
  CHECK(fixture.plane().exports_off_main_loop()); }

TEST(local_context_plane, posts_no_export_and_has_no_answers_to_take)
{ Fixture fixture;
  CHECK(!fixture.plane().post_export(uuid, 0u, 0x51u));
  CHECK(!fixture.plane().exporting(0u));
  fixture.plane().take_answers();
  CHECK(fixture.plane().invariants_hold()); }

TEST(local_context_plane, copies_surfaces_through_its_library_once_it_has_a_domain)
{ Fixture fixture;
  CHECK(!fixture.plane().copies_surfaces());
  const AvCopyRegion regions[1] = {{0u, 0u, 0u, 0u, 4u, 4u}};
  CHECK(!fixture.plane().copy_surface(uuid, av::SurfacePair(5u, 6u), regions, 1u, 50u));
  fixture.ops().serve_copy(5u, 6u, true);
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  CHECK(fixture.plane().copies_surfaces());
  CHECK(!fixture.plane().copy_surface(uuid, av::SurfacePair(5u, 6u), regions, 1u, 50u));
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  CHECK(fixture.plane().copy_surface(uuid, av::SurfacePair(5u, 6u), regions, 1u, 50u));
  CHECK_EQ(fixture.ops().copy_wait(), 50u);
  CHECK(!fixture.plane().copy_surface(uuid, av::SurfacePair(5u, 7u), regions, 1u, 50u)); }

TEST(local_context_plane, reads_a_surface_texture_through_its_library_once_it_has_a_domain)
{ Fixture fixture;
  static std::uint32_t pixels[4];
  fixture.ops().serve_texture(5u, AvFrameView{reinterpret_cast<const std::uint8_t *>(pixels), 16u, 4u, 1u, 0u});
  AvFrameView view = {};
  CHECK(!fixture.plane().map_surface(uuid, 5u, 50u, view));
  CHECK(!fixture.plane().reads_surfaces());
  CHECK_STATUS(fixture.plane().accept(&fixture.ops().table()), Status::ok);
  CHECK(fixture.plane().reads_surfaces());
  CHECK(!fixture.plane().map_surface(uuid, 5u, 50u, view));
  CHECK_STATUS(fixture.plane().start(uuid, capset()), Status::ok);
  CHECK(fixture.plane().map_surface(uuid, 5u, 50u, view));
  CHECK(!fixture.plane().map_surface(uuid, 6u, 50u, view));
  fixture.plane().unmap_surface(uuid, 5u);
  CHECK_EQ(fixture.ops().texture_unmaps(), 1u); }

namespace {

class WitnessedErrand final : public av::Errand {
public:
    explicit WitnessedErrand(MockHost &host) : host_(host) {}

    std::uint32_t runs = 0u;
    std::uint32_t finishes = 0u;
    bool          ran_on_main_loop = true;
    bool          finished_on_main_loop = false;

private:
    void run() override
    {
        runs++;
        ran_on_main_loop = host_.holds_main_loop();
    }
    void finish(bool) override
    {
        finishes++;
        finished_on_main_loop = host_.holds_main_loop();
    }

    MockHost &host_;
};

}

TEST(local_context_plane_hand_off, an_errand_runs_on_the_service_thread_and_concludes_on_the_main_loop)
{ Fixture           fixture;
  av::ServiceThread service(fixture.host());
  WitnessedErrand   errand(fixture.host());
  CHECK_STATUS(fixture.plane().hand_off(errand, service), Status::invalid_state);
  CHECK_EQ(errand.runs, 0u);
  CHECK_STATUS(service.start(), Status::ok);
  CHECK_STATUS(fixture.plane().hand_off(errand, service), Status::ok);
  service.stop();
  CHECK_EQ(errand.runs, 1u);
  CHECK(!errand.ran_on_main_loop);
  CHECK_EQ(errand.finishes, 1u);
  CHECK(errand.finished_on_main_loop);
  CHECK_EQ(service.outstanding(), 0u); }
