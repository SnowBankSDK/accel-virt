#include "core/support/status.hpp"
#include "core/trace/state_writer.hpp"
#include "device/context/device_context.hpp"
#include "proto/resources/host_blob_id.hpp"
#include "device/export/export_connection.hpp"
#include "device/export/export_service.hpp"
#include "device/present/present_engine.hpp"
#include "harness/export/export_connection_probe.hpp"
#include "harness/memory/host_blob_table_probe.hpp"
#include "device/context/context_reply.hpp"
#include "device/context/device_context_table.hpp"
#include "device/memory/blob_resource.hpp"
#include "device/memory/blob_table.hpp"
#include "device/module/driver_status.hpp"
#include "device/module/virtio_gpu_av.hpp"
#include "proto/virtio_gpu/display_mode_set.hpp"
#include "device/recording/record_kind.hpp"
#include "device/recording/record_kinds.hpp"
#include "core/support/text_buffer.hpp"
#include "harness/context/local_context_plane_probe.hpp"
#include "harness/executor/driver_patience.hpp"
#include "harness/executor/mock_executor_ops.hpp"
#include "harness/export/fake_export_consumer.hpp"
#include "harness/display/display_heads_probe.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/virtio_gpu/scanout_plane_request.hpp"
#include "harness/host/gpu_request_builder.hpp"
#include "harness/host/host_violation.hpp"
#include "harness/host/loopback_renderer_peer.hpp"
#include "harness/host/mock_host.hpp"
#include "harness/recording/recorded_file.hpp"
#include "harness/host/main_loop_pump.hpp"
#include "harness/host/mock_request.hpp"
#include "harness/context/ring_blob_writer.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/context/protocol_version.hpp"
#include "proto/context/sub_api.hpp"
#include "proto/export/export_answer.hpp"
#include "proto/export/export_request.hpp"
#include "proto/pages/vblank_record.hpp"
#include "proto/dma/present_operation.hpp"
#include "proto/dma/present_region.hpp"
#include "proto/resources/surface_pair.hpp"
#include "proto/virtio_gpu/present_copy_request.hpp"
#include "proto/virtio_gpu/queued_present_request.hpp"
#include "proto/wire/wire_writer.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <thread>
#include <time.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using av::DriverStatus;
using av::GpuRequestBuilder;
using av::HostViolation;
using av::MockHost;
using av::MockRequest;
using av::Status;
using av::TextBuffer;
using av::VirtioGpuAv;
using av::ExportConnection;
using av::ExportService;
using av::PresentEngine;

namespace av {

struct DeviceContextTableProbe {
    static void place(DeviceContextTable &table, std::uint32_t id)
    {
        for (ObjectStorage<DeviceContext> &slot : table.slots_)
            if (!slot.constructed()) {
                static_cast<void>(slot.construct(table.host_, table.blobs_, table.owners_, table.interrupts_,
                                                 table.library_, table.shares_, table.recorder_, table.ordering_, table.pulse_, id, "test"));
                static_cast<void>(slot.object().start());
                return;
            }
    }
};

struct BlobTableProbe {
    static void place(BlobTable &table, std::uint32_t id)
    {
        BlobResource *blob = nullptr;
        static_cast<void>(table.blobs_.create(blob, table.host_, id));
    }
};

struct FenceInterruptsProbe {
    static void connect_without_lock(FenceInterrupts &interrupts) { interrupts.connected_ = true; }
    static void repair(FenceInterrupts &interrupts) { interrupts.connected_ = false; }
};

struct ExportServiceProbe {
    static ExportConnection &connection(ExportService &service, std::uint32_t index)
    {
        return service.connections_[index].object();
    }
};

struct PresentEngineProbe {
    static void set_first(PresentEngine &engine, std::uint32_t first) { engine.first_ = first; }
    static void *thread(PresentEngine &engine) { return engine.thread_; }
    static void *exited(PresentEngine &engine) { return engine.exited_; }
    static void  release_handles(PresentEngine &engine, av::Host &host)
    {
        host.destroy_event(engine.wake_);
        host.destroy_event(engine.exited_);
        host.destroy_mutex(engine.lock_);
        engine.wake_ = nullptr;
        engine.exited_ = nullptr;
        engine.lock_ = nullptr;
    }
};

struct RemoteCopyProbe {
    static bool abandoned(const RemoteCopy &copy) { return copy.abandoned_; }
};

struct RendererContextPlaneProbe {
    static bool copies_abandoned(const RendererContextPlane &plane) { return RemoteCopyProbe::abandoned(plane.copy_); }
};

struct VirtioGpuAvProbe {
    static bool copies_abandoned(const VirtioGpuAv &device)
    {
        return RendererContextPlaneProbe::copies_abandoned(device.remote_);
    }
    static void place_host_blob(VirtioGpuAv &device, std::uint32_t id)
    {
        HostBlobTableProbe(device.host_blobs_).place(id, 4096u, 0u);
        HostBlobTableProbe(device.host_blobs_).misplace(0u, 8192u);
    }
    static PresentEngine &presents(VirtioGpuAv &device) { return device.presents_; }
    static void break_presents(VirtioGpuAv &device, std::uint32_t first) { PresentEngineProbe::set_first(device.presents_, first); }
    static void describe_export(VirtioGpuAv &device, int descriptor)
    {
        ExportConnectionProbe::describe(ExportServiceProbe::connection(device.exports_, 5u), descriptor);
    }
    static Status accept_export(VirtioGpuAv &device, int connection) { return device.exports_.accept(connection, true); }
    static void break_interrupts(VirtioGpuAv &device) { FenceInterruptsProbe::connect_without_lock(device.interrupts_); }
    static void repair_interrupts(VirtioGpuAv &device) { FenceInterruptsProbe::repair(device.interrupts_); }
    static Status connect_behind_the_status(VirtioGpuAv &device) { return device.interrupts_.connect(); }
    static void   disconnect_behind_the_status(VirtioGpuAv &device) { device.interrupts_.disconnect(); }
    static av::DisplayHeads &heads(VirtioGpuAv &device) { return device.heads_; }
    static void write_ring_header(VirtioGpuAv &device, std::uint32_t id)
    {
        RingBlobWriter(device.blobs_).write_header(id, 12u);
    }
    static void orphan_blob(VirtioGpuAv &device, std::uint32_t id) { BlobTableProbe::place(device.blobs_, id); }
    static void orphan_context(VirtioGpuAv &device, std::uint32_t id)
    {
        av::ContextReply unheld;
        static_cast<void>(device.contexts_->create(id, "test", unheld));
    }
    static void duplicate_context(VirtioGpuAv &device, std::uint32_t id)
    {
        av::ContextReply unheld;
        static_cast<void>(device.contexts_->create(id, "test", unheld));
        DeviceContextTableProbe::place(LocalContextPlaneProbe::table(device.local_), id);
    }
};

}

namespace {

constexpr std::uint8_t first[16] = {1};
constexpr std::uint8_t second[16] = {2};

}

TEST(virtio_gpu_av_realize, binds_once_and_contexts_follow)
{ MockHost host;
  host.add_gpu(first);
  host.add_gpu(second);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK(!device.realized());
  CHECK_STATUS(device.create_context(1u, "test"), Status::invalid_state);
  CHECK_STATUS(device.realize("02000000-0000-0000-0000-000000000000", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  CHECK(device.realized());
  CHECK(device.invariants_hold());
  CHECK_EQ(device.gpu_index(), 1u);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::invalid_state);
  CHECK_STATUS(device.create_context(1u, "test"), Status::invalid_state);
  device.status(DriverStatus::driver_ok);
  CHECK_STATUS(device.create_context(1u, "test"), Status::ok);
  CHECK_STATUS(device.create_context(2u, "test"), Status::ok);
  CHECK(device.invariants_hold());
  CHECK_EQ(device.contexts(), 2u);
  CHECK_STATUS(device.destroy_context(1u), Status::ok);
  CHECK_STATUS(device.destroy_context(1u), Status::not_found);
  CHECK(host.wait_for_main_loop_work(1u, 5000u));
  CHECK_EQ(host.run_main_loop(), 1u);
  CHECK_EQ(device.contexts(), 1u);
  device.reset();
  CHECK(device.invariants_hold());
  CHECK_EQ(device.contexts(), 0u);
  CHECK_EQ(host.live_threads(), 1u); }

TEST(virtio_gpu_av_realize, pci_identity_is_the_bound_gpus_and_nothing_before_realize)
{ MockHost host;
  host.add_gpu(first);
  host.add_gpu(second);
  host.place_gpu_on_pci(0u, MockHost::PciBus{0u, 0x03u, 0u, 0u});
  host.place_gpu_on_pci(1u, MockHost::PciBus{0u, 0x7Bu, 0u, 0u});
  host.add_file("/sys/bus/pci/devices/0000:03:00.0/vendor", "0x1002\n", 7u);
  host.add_file("/sys/bus/pci/devices/0000:03:00.0/device", "0x7550\n", 7u);
  host.add_file("/sys/bus/pci/devices/0000:03:00.0/revision", "0xc0\n", 5u);
  host.add_file("/sys/bus/pci/devices/0000:7b:00.0/vendor", "0x1002\n", 7u);
  host.add_file("/sys/bus/pci/devices/0000:7b:00.0/device", "0x13c0\n", 7u);
  host.add_file("/sys/bus/pci/devices/0000:7b:00.0/revision", "0xc9\n", 5u);
  VirtioGpuAv device(host);
  AvPciIdentity identity = {};
  CHECK(!device.pci_identity(identity));
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("02000000-0000-0000-0000-000000000000", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  CHECK(device.pci_identity(identity));
  CHECK_EQ(identity.vendor_id, 0x1002u);
  CHECK_EQ(identity.device_id, 0x13C0u);
  CHECK_EQ(identity.revision, 0xC9u);
  device.reset(); }

TEST(virtio_gpu_av_realize, a_binding_failure_leaves_it_unrealized)
{ MockHost host;
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::not_found);
  CHECK(!device.realized());
  CHECK(device.invariants_hold()); }

TEST(virtio_gpu_av_realize, blob_on_is_refused_because_the_device_answers_blob_requests_itself)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  char bytes[128];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", true, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::invalid_parameter);
  CHECK(std::strcmp(message.text(), "virtio-gpu-av: blob=on is not supported; the device answers blob requests itself") == 0);
  CHECK(!device.realized());
  CHECK_EQ(host.logged(), 1u); }

TEST(virtio_gpu_av_control, answers_blob_requests_and_reset_releases_every_blob)
{ MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x10000u);
  host.add_guest_ram(0x100000u, 0x1000u);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  GpuRequestBuilder create(0x010Cu);
  create.u32(1u).u32(1u).u32(0u).u32(1u).u64(0u).u64(0x1000u).u64(0x100000u).u32(0x1000u).u32(0u);
  MockRequest request(create.bytes(), create.size());
  CHECK(device.control(&request, 0x010Cu));
  CHECK_EQ(request.response_type(), 0x1100u);
  CHECK_EQ(device.blobs(), 1u);
  CHECK(device.invariants_hold());
  GpuRequestBuilder display_info(0x0100u);
  MockRequest base(display_info.bytes(), display_info.size());
  CHECK(!device.control(&base, 0x0100u));
  CHECK(!base.answered());
  device.reset();
  CHECK_EQ(device.blobs(), 0u);
  CHECK_EQ(host.live_guest_mappings(), 0u);
  CHECK(device.invariants_hold()); }

TEST(virtio_gpu_av_control, a_host_blob_is_the_librarys_memory_where_the_guest_maps_it_until_a_reset)
{ MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x10000u);
  av::MockExecutorOps executor(AV_EXECUTOR_SUB_API_VULKAN);
  executor.set_memory_caching(AV_MEMORY_WRITE_COMBINED);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, &executor.table(), nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  device.status(DriverStatus::driver_ok);
  CHECK_STATUS(device.create_context(5u, "test"), Status::ok);
  constexpr std::uint32_t host_blob = 0x01000000u;
  const std::uint64_t     upload = 1u;
  GpuRequestBuilder create(0x010Cu);
  create.context(5u).u32(host_blob).u32(2u).u32(1u).u32(0u).u64(upload).u64(0x2000u);
  MockRequest made(create.bytes(), create.size());
  CHECK(device.control(&made, 0x010Cu));
  CHECK(av::settle_device(host, device));
  CHECK_EQ(made.response_type(), 0x1100u);
  CHECK_EQ(executor.held_memory(), 1u);
  GpuRequestBuilder map(0x0208u);
  map.u32(host_blob).u32(0u).u64(0x4000u);
  MockRequest mapped(map.bytes(), map.size());
  CHECK(device.control(&mapped, 0x0208u));
  CHECK_EQ(mapped.response_type(), 0x1106u);
  CHECK_EQ(mapped.response_u32(24u), 3u);
  auto *const window = static_cast<std::uint8_t *>(host.placed_at(0x4000u));
  std::uint8_t *const library = executor.memory_bytes(executor.last_opened_domain(), host_blob);
  CHECK(window != nullptr && library != nullptr);
  if (window != nullptr && library != nullptr) {
      window[0x1FFFu] = 0xA5u;
      CHECK_EQ(library[0x1FFFu], 0xA5u);
  }
  CHECK(device.invariants_hold());
  device.reset();
  CHECK(av::settle_device(host, device));
  CHECK_EQ(host.live_placements(), 0u);
  CHECK_EQ(executor.held_memory(), 0u);
  CHECK_EQ(executor.memory_frees(), 1u);
  CHECK(device.invariants_hold()); }

TEST(virtio_gpu_av_report, an_unrealized_device_says_so_and_has_no_contexts)
{ MockHost host;
  VirtioGpuAv device(host);
  char dump[256];
  av::StateWriter writer(dump, sizeof dump);
  writer.open("device", 0u);
  device.report(writer);
  CHECK(std::strcmp(writer.dump(), "device/0 realized=false\ndevice/0/host_blobs/0 live=0\n"
                                  "device/0/window_stats/0 attached=false stable=false\n"
                                  "device/0/contexts/0 live=0 reaping=0 refused_attaches=0\n"
                                  "device/0/service/0 running=false outstanding=0 held=0") == 0); }

TEST(virtio_gpu_av_control, an_unrealized_device_answers_nothing_and_offers_no_capset)
{ MockHost host;
  VirtioGpuAv device(host);
  CHECK_EQ(device.capsets(), 0u);
  GpuRequestBuilder info(0x0108u);
  info.u32(0u).u32(0u);
  MockRequest request(info.bytes(), info.size());
  CHECK(!device.control(&request, 0x0108u));
  CHECK(!request.answered()); }

TEST(virtio_gpu_av_realize, without_an_executor_there_is_no_capset_and_no_context)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  device.status(DriverStatus::driver_ok);
  CHECK(device.realized());
  CHECK_EQ(device.capsets(), 0u);
  GpuRequestBuilder info(0x0108u);
  info.u32(0u).u32(0u);
  MockRequest info_request(info.bytes(), info.size());
  CHECK(device.control(&info_request, 0x0108u));
  CHECK_EQ(info_request.response_type(), 0x1205u);
  GpuRequestBuilder create(0x0200u);
  create.context(7u).u32(0u).u32(0x72u).zeros(64u);
  MockRequest create_request(create.bytes(), create.size());
  CHECK(device.control(&create_request, 0x0200u));
  CHECK_EQ(create_request.response_type(), 0x1205u);
  CHECK_EQ(device.contexts(), 0u); }

TEST(virtio_gpu_av_realize, an_executor_table_this_abi_does_not_accept_is_refused)
{ MockHost host;
  host.add_gpu(first);
  av::MockExecutorOps executor(AV_EXECUTOR_SUB_API_VULKAN);
  executor.editable().abi_version = AV_EXECUTOR_ABI_VERSION + 1u;
  VirtioGpuAv device(host);
  char bytes[128];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, &executor.table(), nullptr, nullptr, nullptr, 0u, 0u, message), Status::invalid_parameter);
  CHECK(std::strstr(message.text(), "not this ABI version") != nullptr);
  CHECK(!device.realized());
  CHECK_EQ(host.logged(), 1u); }

TEST(virtio_gpu_av_control, a_reset_releases_every_shared_object_on_the_bound_gpu)
{ MockHost host;
  host.add_gpu(first);
  host.add_gpu(second);
  av::MockExecutorOps executor(AV_EXECUTOR_SUB_API_VULKAN);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("02000000-0000-0000-0000-000000000000", false, &executor.table(), nullptr, nullptr,
                              nullptr, 0u, 0u, message),
               Status::ok);
  CHECK_EQ(executor.shared_releases(), 0u);
  device.reset();
  CHECK(av::settle_device(host, device));
  CHECK_EQ(executor.shared_releases(), 1u);
  CHECK(executor.last_shared_release() == 0u);
  CHECK_EQ(executor.domains_opened(), 1u);
  CHECK_EQ(executor.last_domain_gpu(), second[0]);
  CHECK(executor.last_domain() != 0u); }

namespace {
void make_the_ring(MockHost &host, VirtioGpuAv &device)
{
    constexpr std::uint64_t ring_ram = 0x200000u;
    host.add_guest_ram(ring_ram, 0x4000u);
    for (std::uint32_t id = 1u; id <= 2u; id++) {
        GpuRequestBuilder blob(0x010Cu);
        blob.u32(id).u32(1u).u32(0u).u32(1u).u64(0u).u64(0x2000u);
        blob.u64(ring_ram + (id - 1u) * 0x2000u).u32(0x2000u).u32(0u);
        MockRequest blob_request(blob.bytes(), blob.size());
        CHECK(device.control(&blob_request, 0x010Cu));
        CHECK_EQ(blob_request.response_type(), 0x1100u);
    }
    av::VirtioGpuAvProbe::write_ring_header(device, 1u);
}

}

TEST(virtio_gpu_av_realize, the_vram_reserve_is_carried_in_the_capset_the_guest_reads)
{ MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x10000u);
  av::MockExecutorOps executor(AV_EXECUTOR_SUB_API_VULKAN);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, &executor.table(), nullptr, nullptr, nullptr, 3072u, 0u, message), Status::ok);
  device.status(DriverStatus::driver_ok);
  GpuRequestBuilder capset(0x0109u);
  capset.u32(av::CapsetInfo::capset_id).u32(av::DeviceCapset::capset_version);
  MockRequest read(capset.bytes(), capset.size());
  CHECK(device.control(&read, 0x0109u));
  CHECK_EQ(read.response_u32(24u + 18u), 3072u); }

TEST(virtio_gpu_av_realize, the_host_ram_reserve_sizes_the_budget_the_capset_declares_and_the_executor_receives)
{ MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x10000u);
  const char meminfo[] = "MemTotal:       31457280 kB\n";
  host.add_file("/proc/meminfo", meminfo, sizeof meminfo - 1u);
  host.set_guest_memory_bytes(9ull << 30);
  av::MockExecutorOps executor(AV_EXECUTOR_SUB_API_VULKAN);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, &executor.table(), nullptr, nullptr, nullptr, 0u, 4096u, message), Status::ok);
  device.status(DriverStatus::driver_ok);
  GpuRequestBuilder capset(0x0109u);
  capset.u32(av::CapsetInfo::capset_id).u32(av::DeviceCapset::capset_version);
  MockRequest read(capset.bytes(), capset.size());
  CHECK(device.control(&read, 0x0109u));
  const std::uint64_t budget = (17ull << 30);
  CHECK_EQ(read.response_u32(24u + 72u), static_cast<std::uint32_t>(budget));
  CHECK_EQ(read.response_u32(24u + 76u), static_cast<std::uint32_t>(budget >> 32u));
  CHECK_EQ(executor.last_host_ram_bytes(), budget); }

TEST(virtio_gpu_av_control, answers_context_requests_and_reset_destroys_contexts_before_their_blobs)
{ MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x10000u);
  av::MockExecutorOps executor(AV_EXECUTOR_SUB_API_VULKAN);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, &executor.table(), nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  device.status(DriverStatus::driver_ok);
  CHECK_EQ(device.capsets(), 1u);
  GpuRequestBuilder info(0x0108u);
  info.u32(0u).u32(0u);
  MockRequest info_request(info.bytes(), info.size());
  CHECK(device.control(&info_request, 0x0108u));
  CHECK_EQ(info_request.response_type(), 0x1102u);
  make_the_ring(host, device);
  GpuRequestBuilder create(0x0200u);
  create.context(7u).u32(0u).u32(0x72u).zeros(64u);
  MockRequest create_request(create.bytes(), create.size());
  CHECK(device.control(&create_request, 0x0200u));
  CHECK_EQ(create_request.response_type(), 0x1100u);
  std::uint8_t setup_bytes[av::ContextSetup::encoded_size] = {};
  CHECK_STATUS(av::ContextSetup(av::ProtocolVersion(av::ProtocolVersion::current_major, 0u), av::SubApi::vulkan, 1u, 12u, 2u, 0u, 0u)
                   .encode(setup_bytes, sizeof setup_bytes),
               Status::ok);
  GpuRequestBuilder submit(0x0207u);
  submit.context(7u).u32(static_cast<std::uint32_t>(av::ContextSetup::encoded_size)).u32(0u).append(setup_bytes, sizeof setup_bytes);
  MockRequest submit_request(submit.bytes(), submit.size());
  CHECK(device.control(&submit_request, 0x0207u));
  CHECK_EQ(submit_request.response_type(), 0x1100u);
  CHECK(device.invariants_hold());
  char dump[1024];
  av::StateWriter writer(dump, sizeof dump);
  writer.open("device", 3u);
  device.report(writer);
  CHECK(std::strncmp(writer.dump(), "device/3 realized=true gpu=0 capsets=1 blobs=2 scanouts=0 host_window_bytes=65536 contexts=1 driver_ok=true\n"
                                    "device/3/display_clock/0 posts=0 posts_dropped=0 blanks_held=0 blanks=0 blanks_late=0 blanks_passed_unseen=0 latest_microseconds=0\n"
                                    "device/3/host_blobs/0 live=0\n"
                                    "device/3/window_stats/0 attached=false stable=false\n"
                                    "device/3/contexts/0 live=1 reaping=0 refused_attaches=0\n"
                                    "device/3/contexts/0/context/7 name= bound=true sub_api=1 version=5.0 ring=1 "
                                    "ring_order=12 fence=2 doorbell=0 reply=0 lane_of=0 attached=",
                     std::strlen("device/3 realized=true gpu=0 capsets=1 blobs=2 scanouts=0 host_window_bytes=65536 contexts=1 driver_ok=true\n"
                                 "device/3/display_clock/0 posts=0 posts_dropped=0 blanks_held=0 blanks=0 blanks_late=0 blanks_passed_unseen=0 latest_microseconds=0\n"
                                 "device/3/host_blobs/0 live=0\n"
                                 "device/3/window_stats/0 attached=false stable=false\n"
                                 "device/3/contexts/0 live=1 reaping=0 refused_attaches=0\n"
                                 "device/3/contexts/0/context/7 name= bound=true sub_api=1 version=5.0 ring=1 "
                                 "ring_order=12 fence=2 doorbell=0 reply=0 lane_of=0 attached=")) == 0);
  CHECK(std::strstr(writer.dump(), "\ndevice/3/contexts/0/context/7/worker/0 running=true ") != nullptr);
  device.reset();
  CHECK_EQ(device.contexts(), 0u);
  CHECK_EQ(device.blobs(), 0u);
  CHECK(device.invariants_hold()); }

TEST(virtio_gpu_av_status, the_fence_interrupts_follow_the_drivers_status_byte)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  device.status(DriverStatus::driver_ok);
  CHECK(!host.fence_interrupts_connected());
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  device.status(0x0Bu);
  CHECK(!host.fence_interrupts_connected());
  device.status(0x0Fu);
  CHECK(host.fence_interrupts_connected());
  CHECK(device.invariants_hold());
  device.status(0x0Fu);
  device.status(0x0Bu);
  CHECK(!host.fence_interrupts_connected());
  CHECK(device.invariants_hold());
  device.status(0x0Fu);
  device.status(0u);
  CHECK(!host.fence_interrupts_connected());
  device.reset();
  CHECK(!host.fence_interrupts_connected());
  host.fail_fence_connect_at(1u);
  const std::uint32_t before = host.logged();
  device.status(DriverStatus::driver_ok);
  CHECK(!host.fence_interrupts_connected());
  CHECK_EQ(host.logged(), before + 1u);
  CHECK_STATUS(device.create_context(1u, "test"), Status::invalid_state);
  device.status(DriverStatus::driver_ok);
  CHECK(host.fence_interrupts_connected());
  CHECK(device.invariants_hold());
  device.reset(); }

TEST(virtio_gpu_av_realize, a_host_without_a_mutex_for_fence_interrupts_is_refused)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  host.fail_mutex_at(1u);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::no_memory);
  CHECK(std::strstr(message.text(), "no mutex for fence interrupts") != nullptr);
  CHECK(!device.realized());
  TextBuffer again(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, again), Status::ok);
  CHECK_EQ(host.logged(), 1u); }

TEST(virtio_gpu_av_realize, a_host_without_a_mutex_for_the_blob_table_is_refused)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  host.fail_mutex_at(2u);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::no_memory);
  CHECK(std::strstr(message.text(), "no mutex for the blob table") != nullptr);
  CHECK(!device.realized());
  TextBuffer again(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, again), Status::ok);
  CHECK(device.invariants_hold());
  device.reset(); }

TEST(virtio_gpu_av_realize, a_host_without_a_mutex_for_the_host_blob_table_is_refused)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  host.fail_mutex_at(3u);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::no_memory);
  CHECK(std::strstr(message.text(), "no mutex for the host blob table") != nullptr);
  CHECK(!device.realized());
  TextBuffer again(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, again), Status::ok);
  CHECK(device.invariants_hold());
  device.reset(); }

TEST(virtio_gpu_av_realize, a_host_with_no_mutex_for_shared_executors_refuses_the_realize)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  char bytes[128];
  TextBuffer message(bytes, sizeof bytes);
  host.fail_mutex_at(5u);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::no_memory);
  CHECK(std::strstr(message.text(), "no mutex for the contexts' ordering, pulse and executors") != nullptr);
  CHECK(!device.realized());
  TextBuffer again(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, again), Status::ok);
  CHECK(device.realized());
  device.reset(); }

TEST(virtio_gpu_av_realize, a_host_with_no_mutex_for_the_display_clock_refuses_the_realize)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  char bytes[160];
  TextBuffer message(bytes, sizeof bytes);
  host.fail_mutex_at(7u);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::no_memory);
  CHECK(std::strstr(message.text(), "no mutex or event for the display clock") != nullptr);
  device.reset();
  CHECK(device.invariants_hold());
  VirtioGpuAv next(host);
  TextBuffer again(bytes, sizeof bytes);
  CHECK_STATUS(next.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, again), Status::ok);
  CHECK(next.realized());
  CHECK(next.invariants_hold());
  next.reset(); }

TEST(virtio_gpu_av, lifecycle_is_main_loop_only)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  void *thread = nullptr;
  CHECK_STATUS(host.start_thread(
                   [](void *context) {
                       auto *const d = static_cast<VirtioGpuAv *>(context);
                       char bytes[8];
                       TextBuffer message(bytes, sizeof bytes);
                       static_cast<void>(d->realize("x", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message));
                       d->reset();
                       static_cast<void>(d->create_context(1u, "test"));
                       static_cast<void>(d->destroy_context(1u));
                       static_cast<void>(d->control(nullptr, 0x0100u));
                   },
                   &device, thread),
               Status::ok);
  host.join_thread(thread);
  for (int violation = 0; violation < 26; violation++) CHECK(host.claim(HostViolation::main_loop_required));
  CHECK_EQ(host.unclaimed_violations(), 0u);
  CHECK_EQ(host.logged(), 1u); }

TEST(virtio_gpu_av_invariants, a_context_on_an_unrealized_device_is_detected)
{ MockHost host;
  VirtioGpuAv unrealized(host);
  av::VirtioGpuAvProbe::orphan_context(unrealized, 1u);
  CHECK(!unrealized.invariants_hold());
  unrealized.reset(); }

TEST(virtio_gpu_av_invariants, a_broken_context_table_is_detected)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv broken(host);
  char bytes[64];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(broken.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  av::VirtioGpuAvProbe::duplicate_context(broken, 4u);
  CHECK(!broken.invariants_hold());
  broken.reset(); }

TEST(virtio_gpu_av_invariants, a_broken_blob_table_is_detected)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv broken_blobs(host);
  av::VirtioGpuAvProbe::orphan_blob(broken_blobs, 9u);
  CHECK(!broken_blobs.invariants_hold());
  broken_blobs.reset(); }

TEST(virtio_gpu_av_invariants, interrupts_connected_without_a_lock_are_detected)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv broken_interrupts(host);
  av::VirtioGpuAvProbe::break_interrupts(broken_interrupts);
  CHECK(!broken_interrupts.invariants_hold());
  av::VirtioGpuAvProbe::repair_interrupts(broken_interrupts); }

TEST(virtio_gpu_av_invariants, fence_interrupts_connected_without_driver_ok_are_detected)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  char bytes[64];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  device.status(DriverStatus::driver_ok);
  CHECK(device.invariants_hold());
  device.status(0x0Bu);
  CHECK(device.invariants_hold());
  CHECK_STATUS(av::VirtioGpuAvProbe::connect_behind_the_status(device), Status::ok);
  CHECK(!device.invariants_hold());
  av::VirtioGpuAvProbe::disconnect_behind_the_status(device);
  CHECK(device.invariants_hold()); }

namespace {
std::uint32_t features_of(VirtioGpuAv &device)
{ GpuRequestBuilder request(0x0109u);
  request.u32(0x72u).u32(av::DeviceCapset::capset_version);
  MockRequest answer(request.bytes(), request.size());
  if (!device.control(&answer, 0x0109u)) return 0xFFFFFFFFu;
  return answer.response_u32(24u + 24u); }

}

TEST(virtio_gpu_av_realize, offers_host_visible_memory_with_a_window_and_no_retired_memory_bit)
{ constexpr std::uint32_t retired = 2u | 4u;
  MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x100000u);
  av::MockExecutorOps library(AV_EXECUTOR_SUB_API_VULKAN);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, &library.table(), nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  CHECK_EQ(host.logged(), 0u);
  CHECK_EQ(library.sharing_questions(), 1u);
  device.status(DriverStatus::driver_ok);
  const std::uint32_t features = features_of(device);
  CHECK((features & static_cast<std::uint32_t>(av::CapsetInfo::feature_host_visible_memory)) != 0u);
  CHECK_EQ(features & retired, 0u);

  MockHost windowless;
  windowless.add_gpu(first);
  VirtioGpuAv without(windowless);
  TextBuffer other(bytes, sizeof bytes);
  CHECK_STATUS(without.realize("auto", false, &library.table(), nullptr, nullptr, nullptr, 0u, 0u, other), Status::ok);
  without.status(DriverStatus::driver_ok);
  CHECK_EQ(features_of(without) & static_cast<std::uint32_t>(av::CapsetInfo::feature_host_visible_memory), 0u); }

TEST(virtio_gpu_av_realize, a_window_on_a_domain_that_shares_no_memory_is_not_offered_and_the_host_says_why_once)
{ MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x100000u);
  av::MockExecutorOps library(AV_EXECUTOR_SUB_API_VULKAN);
  library.share_no_memory();
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, &library.table(), nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  CHECK_EQ(library.domains_opened(), 1u);
  CHECK_EQ(library.last_sharing_domain(), library.last_opened_domain());
  CHECK_EQ(host.logged(), 1u);
  CHECK(std::strcmp(host.last_log(),
                    "virtio-gpu-av: mock gpu gives the guest no host-visible memory: the guest can map none of its "
                    "memory types while the host's KVM ignores the guest's page attributes; a host kernel whose KVM "
                    "honours guest PAT lets it map the write-combined ones") == 0);
  device.status(DriverStatus::driver_ok);
  const std::uint32_t features = features_of(device);
  CHECK_EQ(features & static_cast<std::uint32_t>(av::CapsetInfo::feature_host_visible_memory), 0u);
  CHECK((features & static_cast<std::uint32_t>(av::CapsetInfo::feature_present_engine)) != 0u);
  CHECK(device.invariants_hold());
  device.reset(); }

TEST(virtio_gpu_av_realize, without_a_window_a_domain_sharing_no_memory_is_not_worth_a_line)
{ MockHost host;
  host.add_gpu(first);
  av::MockExecutorOps library(AV_EXECUTOR_SUB_API_VULKAN);
  library.share_no_memory();
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, &library.table(), nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  CHECK_EQ(host.logged(), 0u);
  device.status(DriverStatus::driver_ok);
  CHECK_EQ(features_of(device) & static_cast<std::uint32_t>(av::CapsetInfo::feature_host_visible_memory), 0u); }

TEST(virtio_gpu_av_realize, a_device_with_no_record_property_records_nothing)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  char bytes[128];
  TextBuffer message(bytes, sizeof bytes);
  const AvRecordingOptions off = {nullptr, 0u, nullptr, 0};
  CHECK_STATUS(device.realize("auto", false, nullptr, &off, nullptr, nullptr, 0u, 0u, message), Status::ok);
  CHECK(device.realized());
  CHECK_EQ(host.recording_length("run.av"), 0u);
  CHECK_EQ(host.live_recordings(), 0u); }

TEST(virtio_gpu_av_realize, record_kinds_that_name_nothing_fail_the_realize_with_the_reason)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  char bytes[160];
  TextBuffer message(bytes, sizeof bytes);
  const AvRecordingOptions nonsense = {"run.av", 0u, "batch,nonsense", 0};
  CHECK_STATUS(device.realize("auto", false, nullptr, &nonsense, nullptr, nullptr, 0u, 0u, message), Status::invalid_parameter);
  CHECK(std::strstr(message.text(), "record-kinds") != nullptr);
  CHECK_EQ(host.live_recordings(), 0u);
  CHECK(device.invariants_hold()); }

TEST(virtio_gpu_av_realize, a_realize_that_fails_after_its_contexts_and_service_thread_started_undoes_them_and_realizes_on_a_retry)
{ MockHost host;
  host.add_gpu(first);
  av::MockExecutorOps executor(AV_EXECUTOR_SUB_API_VULKAN);
  VirtioGpuAv device(host);
  char bytes[160];
  TextBuffer message(bytes, sizeof bytes);
  const AvRecordingOptions nonsense = {"run.av", 0u, "batch,nonsense", 0};
  CHECK_STATUS(device.realize("auto", false, &executor.table(), &nonsense, nullptr, nullptr, 0u, 0u, message),
               Status::invalid_parameter);
  CHECK(!device.realized());
  CHECK_EQ(host.live_threads(), 0u);
  CHECK_EQ(executor.domains_opened(), 1u);
  CHECK_EQ(executor.domains_closed(), 1u);
  CHECK_EQ(device.capsets(), 0u);
  CHECK(device.invariants_hold());
  TextBuffer again(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, &executor.table(), nullptr, nullptr, nullptr, 0u, 0u, again), Status::ok);
  CHECK(device.realized());
  CHECK_EQ(host.live_threads(), 1u);
  CHECK_EQ(executor.domains_opened(), 2u);
  device.status(DriverStatus::driver_ok);
  CHECK_STATUS(device.create_context(1u, "test"), Status::ok);
  CHECK(device.invariants_hold());
  device.reset(); }

TEST(virtio_gpu_av_realize, opens_the_recording_its_properties_asked_for)
{ MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x20000u);
  av::MockExecutorOps executor(AV_EXECUTOR_SUB_API_VULKAN);
  VirtioGpuAv device(host);
  char bytes[160];
  TextBuffer message(bytes, sizeof bytes);
  const AvRecordingOptions on = {"run.av", 1u << 20, "all", 1};
  CHECK_STATUS(device.realize("auto", false, &executor.table(), &on, nullptr, nullptr, 0u, 0u, message), Status::ok);
  device.status(DriverStatus::driver_ok);

  av::RecordedFile header_only(host, "run.av");
  CHECK_EQ(header_only.header().vendor_id(), 0x10DEu);
  CHECK_EQ(header_only.header().uuid()[0], first[0]);
  CHECK_EQ(header_only.header().kinds(), av::RecordKinds::every_kind);
  CHECK(header_only.header().limit() == (1u << 20));
  CHECK_EQ(header_only.header().wire_version().major_version(), av::ProtocolVersion::current_major);
  CHECK_EQ(header_only.remaining(), 0u);
  device.reset();
  CHECK(device.invariants_hold()); }

namespace {
void bind_and_destroy(MockHost &host, VirtioGpuAv &device, std::uint32_t context)
{
    GpuRequestBuilder create(0x0200u);
    create.context(context).u32(0u).u32(0x72u).zeros(64u);
    MockRequest create_request(create.bytes(), create.size());
    CHECK(device.control(&create_request, 0x0200u));
    CHECK_EQ(create_request.response_type(), 0x1100u);
    std::uint8_t setup_bytes[av::ContextSetup::encoded_size] = {};
    CHECK_STATUS(av::ContextSetup(av::ProtocolVersion(av::ProtocolVersion::current_major, 0u), av::SubApi::vulkan, 1u, 12u, 2u, 0u, 0u)
                     .encode(setup_bytes, sizeof setup_bytes),
                 Status::ok);
    GpuRequestBuilder submit(0x0207u);
    submit.context(context).u32(av::ContextSetup::encoded_size).u32(0u).append(setup_bytes, sizeof setup_bytes);
    MockRequest submit_request(submit.bytes(), submit.size());
    CHECK(device.control(&submit_request, 0x0207u));
    CHECK_EQ(submit_request.response_type(), 0x1100u);
    GpuRequestBuilder destroy(0x0201u);
    destroy.context(context).zeros(8u);
    MockRequest destroy_request(destroy.bytes(), destroy.size());
    CHECK(device.control(&destroy_request, 0x0201u));
    CHECK_EQ(destroy_request.response_type(), 0x1100u);
    CHECK(host.wait_for_main_loop_work(1u, 5000u));
    static_cast<void>(host.run_main_loop());
}

}

TEST(virtio_gpu_av_realize, record_wrap_decides_what_the_ceiling_does)
{ struct Case { int wrap; std::uint32_t wraps; std::uint32_t kept; };
  const Case cases[] = {{1, 1u, 8u}, {0, 0u, 7u}};
  for (const Case &c : cases) {
      MockHost host;
      host.add_gpu(first);
      host.set_hostmem_size(0x20000u);
      av::MockExecutorOps executor(AV_EXECUTOR_SUB_API_VULKAN);
      VirtioGpuAv        device(host);
      char                bytes[160];
      TextBuffer          message(bytes, sizeof bytes);
      const std::uint64_t ceiling =
          av::RecordingHeader::encoded_size + av::RecordHeader::encoded_size + av::ContextSetup::encoded_size;
      const AvRecordingOptions options = {"run.av", ceiling, "setup", c.wrap};
      CHECK_STATUS(device.realize("auto", false, &executor.table(), &options, nullptr, nullptr, 0u, 0u, message), Status::ok);
      device.status(DriverStatus::driver_ok);
      make_the_ring(host, device);
      bind_and_destroy(host, device, 7u);
      bind_and_destroy(host, device, 8u);
      av::RecordedFile file(host, "run.av");
      CHECK_EQ(file.header().wraps(), c.wraps);
      CHECK(host.recording_length("run.av") <= ceiling);
      av::RecordHeader    record;
      const std::uint8_t *payload = file.expect(av::RecordKind::context_setup, record);
      CHECK(payload != nullptr);
      CHECK_EQ(record.context(), c.kept);
      CHECK_EQ(file.remaining(), 0u);
      device.reset();
      CHECK(device.invariants_hold());
  } }

TEST(virtio_gpu_av_scanout, a_desktop_is_bound_flushed_rebound_and_let_go_without_one_transfer)
{ constexpr std::uint64_t ram = 0x40000000u;
  constexpr std::uint32_t width = 64u, height = 16u;
  constexpr std::uint64_t frame_bytes = 4096u;
  MockHost host;
  host.add_gpu(first);
  host.add_guest_ram(ram, 0x40000u);
  host.add_display_heads(1u);
  av::MockExecutorOps executor(AV_EXECUTOR_SUB_API_VULKAN);
  VirtioGpuAv        device(host);
  char                bytes[96];
  TextBuffer          message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, &executor.table(), nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);

  const auto send = [&device, &host](const GpuRequestBuilder &builder) {
      std::uint32_t type = 0u;
      std::memcpy(&type, builder.bytes(), sizeof type);
      MockRequest request(builder.bytes(), builder.size());
      static_cast<void>(host);
      return device.control(&request, type) ? request.response_type() : 0u;
  };
  const auto create_blob = [&send](std::uint32_t id, std::uint64_t address) {
      GpuRequestBuilder create(0x010Cu);
      create.u32(id).u32(1u).u32(0u).u32(1u).u64(0u).u64(frame_bytes);
      create.u64(address).u32(static_cast<std::uint32_t>(frame_bytes)).u32(0u);
      CHECK_EQ(send(create), 0x1100u);
  };
  const auto show = [&send](std::uint32_t head, std::uint32_t blob) {
      GpuRequestBuilder scanout(0x010Du);
      scanout.u32(0u).u32(0u).u32(width).u32(height);
      scanout.u32(head).u32(blob).u32(width).u32(height).u32(1u).u32(0u);
      scanout.u32(width * 4u).u32(0u).u32(0u).u32(0u);
      scanout.u32(0u).u32(0u).u32(0u).u32(0u);
      return send(scanout);
  };
  const auto flush = [&send](std::uint32_t blob) {
      GpuRequestBuilder request(0x0104u);
      request.u32(0u).u32(0u).u32(width).u32(height).u32(blob).u32(0u);
      return send(request);
  };

  GpuRequestBuilder capset(0x0109u);
  capset.u32(av::CapsetInfo::capset_id).u32(1u);
  MockRequest read(capset.bytes(), capset.size());
  CHECK(device.control(&read, 0x0109u));
  CHECK_EQ(read.response_u32(48u) & av::CapsetInfo::feature_dmabuf_scanout, 0u);

  create_blob(1u, ram);
  create_blob(2u, ram + 0x10000u);
  CHECK_EQ(show(0u, 1u), 0x1100u);
  CHECK_EQ(device.scanouts(), 1u);
  for (std::uint32_t frame = 0u; frame < 20u; frame++) CHECK_EQ(flush(1u), 0x1100u);
  CHECK_EQ(host.head(0u).updates, 20u);
  CHECK_EQ(host.head(0u).shows, 1u);
  CHECK_EQ(host.head(0u).hides, 0u);

  CHECK_EQ(show(0u, 2u), 0x1100u);
  CHECK_EQ(host.head(0u).shows, 2u);
  CHECK_EQ(host.head(0u).hides, 0u);
  CHECK(host.head(0u).blob != nullptr);
  GpuRequestBuilder unref_first(0x0102u);
  unref_first.u32(1u).u32(0u);
  CHECK_EQ(send(unref_first), 0x1100u);
  GpuRequestBuilder unref_shown(0x0102u);
  unref_shown.u32(2u).u32(0u);
  CHECK_EQ(send(unref_shown), 0x1205u);
  CHECK(device.invariants_hold());

  { av::DisplayHeadsProbe heads(av::VirtioGpuAvProbe::heads(device));
    heads.renumber_head(0u, 1u);
    CHECK(!device.invariants_hold());
    heads.renumber_head(0u, 0u);
    CHECK(device.invariants_hold()); }

  device.reset();
  CHECK_EQ(device.scanouts(), 0u);
  CHECK_EQ(device.blobs(), 0u);
  CHECK_EQ(host.live_ranges(), 0u);
  CHECK(device.invariants_hold()); }

TEST(virtio_gpu_av_scanout, a_host_whose_display_has_no_head_refuses_every_scanout_and_keeps_its_blobs)
{ MockHost host;
  host.add_gpu(first);
  host.add_guest_ram(0x40000000u, 0x10000u);
  VirtioGpuAv device(host);
  char         bytes[96];
  TextBuffer   message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  GpuRequestBuilder create(0x010Cu);
  create.u32(1u).u32(1u).u32(0u).u32(1u).u64(0u).u64(4096u);
  create.u64(0x40000000u).u32(4096u).u32(0u);
  MockRequest made(create.bytes(), create.size());
  CHECK(device.control(&made, 0x010Cu));
  CHECK_EQ(made.response_type(), 0x1100u);

  GpuRequestBuilder scanout(0x010Du);
  scanout.u32(0u).u32(0u).u32(64u).u32(16u);
  scanout.u32(0u).u32(1u).u32(64u).u32(16u).u32(1u).u32(0u);
  scanout.u32(256u).u32(0u).u32(0u).u32(0u);
  scanout.u32(0u).u32(0u).u32(0u).u32(0u);
  MockRequest shown(scanout.bytes(), scanout.size());
  CHECK(device.control(&shown, 0x010Du));
  CHECK_EQ(shown.response_type(), 0x1200u);
  CHECK_EQ(device.scanouts(), 0u);

  GpuRequestBuilder unref(0x0102u);
  unref.u32(1u).u32(0u);
  MockRequest released(unref.bytes(), unref.size());
  CHECK(device.control(&released, 0x0102u));
  CHECK_EQ(released.response_type(), 0x1100u);
  CHECK_EQ(device.blobs(), 0u);
  CHECK(device.invariants_hold()); }

TEST(virtio_gpu_av_renderer_lost, with_the_contexts_in_process_nothing_happens)
{ MockHost host;
  host.add_gpu(first);
  av::MockExecutorOps executor(AV_EXECUTOR_SUB_API_VULKAN);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, &executor.table(), nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  device.status(DriverStatus::driver_ok);
  CHECK_STATUS(device.create_context(1u, "test"), Status::ok);
  device.renderer_lost();
  CHECK_EQ(device.contexts(), 1u);
  CHECK_EQ(host.raised(0u), 0u);
  CHECK_EQ(host.renderer_starts(), 0u);
  CHECK_STATUS(device.create_context(2u, "test"), Status::ok);
  CHECK(device.invariants_hold());
  device.reset(); }

namespace {
class RendererDevice {
public:
    RendererDevice()
        : executor_(AV_EXECUTOR_SUB_API_VULKAN), peer_(host_, executor_.table()), device_(host_), message_(bytes_, sizeof bytes_)
    {
        host_.add_gpu(first);
        host_.set_hostmem_size(0x100000u);
        host_.add_guest_ram(0x100000u, 0x100000u);
        host_.add_guest_region(0u, host_.guest_ram(0x100000u), 0x100000u);
        host_.connect_renderer(peer_);
    }
    ~RendererDevice() { device_.reset(); }

    MockHost                 &host() { return host_; }
    av::LoopbackRendererPeer &peer() { return peer_; }
    av::MockExecutorOps      &executor() { return executor_; }
    VirtioGpuAv             &device() { return device_; }
    TextBuffer               &message() { return message_; }
    Status realize(const char *renderer, const char *executor_path, const AvExecutorOps *executor = nullptr)
    {
        return device_.realize("auto", false, executor, nullptr, renderer, executor_path, 0u, 0u, message_);
    }
    std::uint32_t create(std::uint32_t id)
    {
        GpuRequestBuilder create(0x0200u);
        create.context(id).u32(4u).u32(av::CapsetInfo::capset_id).zeros(64u);
        MockRequest request(create.bytes(), create.size());
        CHECK(device_.control(&request, 0x0200u));
        CHECK(!request.answered());
        device_.renderer_due();
        return request.answered() ? request.response_type() : 0u;
    }

private:
    MockHost                 host_;
    av::MockExecutorOps      executor_;
    av::LoopbackRendererPeer peer_;
    VirtioGpuAv             device_;
    char                     bytes_[192] = {};
    TextBuffer               message_;
};

}

TEST(virtio_gpu_av_realize, with_a_renderer_the_capset_is_what_the_renderer_offers)
{ RendererDevice importing;
  CHECK_STATUS(importing.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so"), Status::ok);
  CHECK_EQ(importing.host().renderer_starts(), 1u);
  CHECK(importing.peer().service().ready());
  CHECK_EQ(importing.host().logged(), 0u);
  importing.device().status(DriverStatus::driver_ok);
  CHECK_EQ(importing.device().capsets(), 1u);
  CHECK((features_of(importing.device()) & av::CapsetInfo::feature_host_visible_memory) != 0u);
  CHECK_EQ(features_of(importing.device()) & (2u | 4u), 0u);
  CHECK_EQ(features_of(importing.device()) & av::CapsetInfo::feature_present_from_image, 0u);
  CHECK((features_of(importing.device()) & av::CapsetInfo::feature_present_between_surfaces) != 0u);
  CHECK_EQ(features_of(importing.device()) & av::CapsetInfo::feature_present_from_surface, 0u);
  CHECK((features_of(importing.device()) & av::CapsetInfo::feature_present_engine) != 0u);
  CHECK_EQ(importing.peer().resources().interrupt_lines(), 64u);
  const std::uint32_t waits = importing.host().renderer_waits();
  CHECK_EQ(importing.create(1u), 0x1100u);
  CHECK_EQ(importing.host().renderer_waits(), waits);
  CHECK_EQ(importing.device().contexts(), 1u);
  CHECK(importing.device().invariants_hold()); }

TEST(virtio_gpu_av_realize, with_a_renderer_a_domain_that_shares_no_memory_offers_none_and_the_host_says_why_once)
{ RendererDevice unshared;
  unshared.executor().share_no_memory();
  CHECK_STATUS(unshared.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so"), Status::ok);
  CHECK(unshared.peer().service().ready());
  CHECK_EQ(unshared.executor().sharing_questions(), 1u);
  CHECK_EQ(unshared.host().logged(), 1u);
  CHECK(std::strstr(unshared.host().last_log(), "mock gpu gives the guest no host-visible memory") != nullptr);
  unshared.device().status(DriverStatus::driver_ok);
  CHECK_EQ(unshared.device().capsets(), 1u);
  CHECK_EQ(features_of(unshared.device()) & av::CapsetInfo::feature_host_visible_memory, 0u);
  CHECK((features_of(unshared.device()) & av::CapsetInfo::feature_present_engine) != 0u);
  CHECK(unshared.device().invariants_hold()); }

TEST(virtio_gpu_av_renderer_lost, with_a_renderer_it_is_started_again)
{ RendererDevice rig;
  CHECK_STATUS(rig.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so"), Status::ok);
  rig.device().status(DriverStatus::driver_ok);
  CHECK_EQ(rig.create(1u), 0x1100u);
  rig.host().renderer_gone();
  const std::uint32_t waits = rig.host().renderer_waits();
  rig.device().renderer_lost();
  CHECK_EQ(rig.host().renderer_starts(), 2u);
  CHECK_EQ(rig.peer().generation(), 2u);
  CHECK_EQ(rig.peer().resources().interrupt_lines(), 0u);
  rig.device().renderer_due();
  CHECK_EQ(rig.host().renderer_waits(), waits);
  CHECK_EQ(rig.peer().resources().interrupt_lines(), 64u);
  CHECK_EQ(rig.device().contexts(), 1u);
  rig.device().reset();
  CHECK_EQ(rig.device().contexts(), 0u);
  CHECK_EQ(rig.peer().resources().interrupt_lines(), 0u);
  CHECK(rig.device().invariants_hold()); }

TEST(virtio_gpu_av_realize, a_renderer_without_its_library_is_refused)
{ RendererDevice rig;
  CHECK_STATUS(rig.realize("/usr/libexec/av-renderer", nullptr), Status::invalid_parameter);
  CHECK(std::strstr(rig.message().text(), "renderer= needs executor=") != nullptr);
  CHECK_EQ(rig.host().renderer_starts(), 0u); }

TEST(virtio_gpu_av_realize, a_renderer_beside_a_library_qemu_loaded_is_refused)
{ RendererDevice rig;
  av::MockExecutorOps loaded(AV_EXECUTOR_SUB_API_VULKAN);
  CHECK_STATUS(rig.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so", &loaded.table()),
               Status::invalid_parameter);
  CHECK_EQ(rig.host().renderer_starts(), 0u); }

TEST(virtio_gpu_av_realize, a_renderer_that_does_not_start_fails_the_realize_with_its_status)
{ RendererDevice rig;
  rig.host().fail_renderer_start_at(1u);
  CHECK_STATUS(rig.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so"), Status::not_found);
  CHECK(std::strstr(rig.message().text(), "the renderer did not start") != nullptr);
  CHECK(std::strstr(rig.message().text(), "status 3") != nullptr); }

TEST(virtio_gpu_av_realize, a_renderer_started_for_a_realize_that_fails_later_is_ended_and_a_retry_starts_it_again)
{ RendererDevice rig;
  rig.host().fail_thread_start_at(1u);
  CHECK_STATUS(rig.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so"), Status::no_memory);
  CHECK(std::strstr(rig.message().text(), "service thread") != nullptr);
  CHECK(!rig.device().realized());
  CHECK(!rig.host().renderer_running());
  CHECK_EQ(rig.host().renderer_kills(), 1u);
  CHECK_STATUS(rig.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so"), Status::ok);
  CHECK(rig.device().realized());
  CHECK_EQ(rig.host().renderer_starts(), 2u);
  CHECK(rig.host().renderer_running());
  rig.device().status(DriverStatus::driver_ok);
  CHECK_EQ(rig.create(1u), 0x1100u);
  CHECK(rig.device().invariants_hold()); }

TEST(virtio_gpu_av_realize, a_realize_whose_renderer_does_not_start_is_unrealized_and_realizes_on_a_retry)
{ RendererDevice rig;
  rig.host().fail_renderer_start_at(1u);
  CHECK_STATUS(rig.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so"), Status::not_found);
  CHECK(!rig.device().realized());
  CHECK_STATUS(rig.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so"), Status::ok);
  CHECK(rig.device().realized());
  CHECK_EQ(rig.host().renderer_starts(), 1u); }

TEST(virtio_gpu_av_realize, an_empty_renderer_keeps_the_contexts_in_qemu)
{ RendererDevice rig;
  CHECK_STATUS(rig.realize("", nullptr), Status::ok);
  CHECK_EQ(rig.host().renderer_starts(), 0u); }

TEST(virtio_gpu_av_modes, told_modes_are_answered_and_a_bad_text_changes_nothing)
{ MockHost host;
  host.add_gpu(first);
  const char status[] = "connected\n";
  const char listed[] = "2560x1440\n1920x1080\n";
  host.add_file("/sys/class/drm/card1-DP-2/status", status, sizeof status - 1u);
  host.add_file("/sys/class/drm/card1-DP-2/modes", listed, sizeof listed - 1u);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  std::uint32_t width = 0u;
  std::uint32_t height = 0u;
  CHECK_EQ(device.offer_modes("", &width, &height), 1);
  CHECK_EQ(width, 2560u);
  CHECK_EQ(height, 1440u);
  CHECK_EQ(device.offer_modes("80x80,1920x1080", &width, &height), 1);
  CHECK_EQ(width, 80u);
  CHECK_EQ(height, 80u);
  CHECK_EQ(device.offer_modes("80x", &width, &height), -1);
  GpuRequestBuilder asked(av::DisplayModeSet::request_type);
  MockRequest       request(asked.bytes(), asked.size());
  CHECK(device.control(&request, av::DisplayModeSet::request_type));
  av::DisplayModeSet read;
  CHECK_STATUS(read.decode(request.response_bytes(), request.response_size()), Status::ok);
  CHECK_EQ(read.count(), 2u);
  CHECK_EQ(read.width(read.preferred()), 80u);
  MockHost bare;
  bare.add_gpu(first);
  VirtioGpuAv headless(bare);
  CHECK_STATUS(headless.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  CHECK_EQ(headless.offer_modes(nullptr, nullptr, nullptr), 0);
  std::uint32_t none = 7u;
  CHECK_STATUS(headless.set_modes("", none, none), Status::not_found);
  CHECK_EQ(none, 0u);
  CHECK(device.invariants_hold()); }

TEST(virtio_gpu_av_modes, the_refresh_is_in_the_mode_list_and_survives_a_change_of_modes)
{ MockHost host;
  host.add_gpu(first);
  VirtioGpuAv device(host);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  CHECK_EQ(device.offer_modes("1920x1080", nullptr, nullptr), 1);
  const auto listed = [&]() {
      GpuRequestBuilder asked(av::DisplayModeSet::request_type);
      MockRequest       request(asked.bytes(), asked.size());
      CHECK(device.control(&request, av::DisplayModeSet::request_type));
      av::DisplayModeSet read;
      CHECK_STATUS(read.decode(request.response_bytes(), request.response_size()), Status::ok);
      return read.refresh_millihz();
  };
  CHECK_EQ(listed(), 60000u);
  CHECK(device.offer_refresh(359980u));
  CHECK_EQ(listed(), 359980u);
  CHECK_EQ(device.offer_modes("1280x800,1920x1080", nullptr, nullptr), 1);
  CHECK_EQ(listed(), 359980u);
  CHECK(!device.offer_refresh(999u));
  CHECK(!device.offer_refresh(1000001u));
  CHECK_EQ(listed(), 359980u);
  CHECK(device.invariants_hold()); }

namespace {

int clocked_image = -1;

std::uint64_t file_of(int fd)
{
    struct stat identity = {};
    return ::fstat(fd, &identity) == 0 ? identity.st_ino : 0u;
}

std::uint32_t export_key_51(void *, std::uint32_t, std::uint64_t key, AvExportedImage *image)
{
    if (key != 0x51u) return AV_UNKNOWN;
    image->fd = clocked_image;
    image->slot = 1u;
    image->width = 640u;
    image->height = 480u;
    image->stride = 2560u;
    return AV_EXECUTED;
}

struct ClockedDevice {
    MockHost             host;
    av::MockExecutorOps  executor;
    VirtioGpuAv         device;

    ClockedDevice() : host(), executor(AV_EXECUTOR_SUB_API_D3D), device(host)
    {
        host.add_gpu(first);
        host.add_guest_ram(0x400000u, 0x10000u);
        host.add_display_heads(2u);
        host.set_clock(1000u);
        clocked_image = host.open_descriptor();
        executor.editable().export_image = export_key_51;
        char       bytes[96];
        TextBuffer message(bytes, sizeof bytes);
        static_cast<void>(device.realize("auto", false, &executor.table(), nullptr, nullptr, nullptr, 0u, 0u, message));
    }
    ~ClockedDevice()
    {
        device.reset();
        if (host.descriptor_open(clocked_image)) host.close_descriptor(clocked_image);
        clocked_image = -1;
    }

    std::uint32_t register_page(std::uint64_t address)
    {
        GpuRequestBuilder request(0x02F4u);
        request.u64(address);
        MockRequest mock(request.bytes(), request.size());
        return device.control(&mock, 0x02F4u) ? mock.response_type() : 0u;
    }
};

}

TEST(virtio_gpu_av_display_clock, a_frame_is_shown_at_once_until_a_page_is_registered)
{ ClockedDevice rig;
  CHECK(!rig.device.post_frame(0u, 5u, 0x51u));
  CHECK_EQ(rig.register_page(0x401000u), 0x1100u);
  CHECK(!rig.device.post_frame(0u, 0u, 0x51u));
  CHECK(!rig.device.post_frame(av::DisplayClock::heads, 5u, 0x51u));
  CHECK(!rig.device.post_frame(2u, 5u, 0x51u));
  CHECK(rig.device.post_frame(0u, 5u, 0x51u));
  CHECK_EQ(rig.host.images_shown(0u), 0u);
  CHECK(rig.device.invariants_hold()); }

TEST(virtio_gpu_av_display_clock, the_frame_latched_at_a_blank_is_exported_and_shown_on_its_head)
{ ClockedDevice rig;
  CHECK_EQ(rig.register_page(0x401000u), 0x1100u);
  CHECK(rig.device.post_frame(0u, 5u, 0x51u));
  CHECK(rig.device.post_frame(1u, 6u, 0x52u));
  rig.host.set_clock(1000u + 16666667u);
  CHECK(rig.host.wait_for_main_loop_work(1u, 2000u));
  CHECK_EQ(rig.host.run_main_loop(), 1u);
  CHECK_EQ(rig.host.images_shown(0u), 0u);
  CHECK(rig.host.wait_for_main_loop_work(1u, 2000u));
  CHECK_EQ(rig.host.run_main_loop(), 1u);
  CHECK_EQ(rig.host.images_shown(0u), 1u);
  CHECK_EQ(rig.host.last_image_file(0u), file_of(clocked_image));
  CHECK_EQ(rig.host.last_image(0u).width, 640u);
  CHECK_EQ(rig.host.images_shown(1u), 0u);
  rig.device.show_latched_frames();
  rig.device.show_exported_images();
  CHECK_EQ(rig.host.images_shown(0u), 1u);
  rig.device.reset();
  CHECK(!rig.device.post_frame(0u, 7u, 0x51u));
  CHECK(rig.device.invariants_hold()); }

TEST(virtio_gpu_av_display_clock, an_exported_frame_is_shown_from_its_own_file_after_the_executor_closes_its_descriptor)
{ ClockedDevice rig;
  CHECK_EQ(rig.register_page(0x401000u), 0x1100u);
  CHECK(rig.device.post_frame(0u, 5u, 0x51u));
  rig.host.set_clock(1000u + 16666667u);
  CHECK(rig.host.wait_for_main_loop_work(1u, 2000u));
  CHECK_EQ(rig.host.run_main_loop(), 1u);
  CHECK(rig.host.wait_for_main_loop_work(1u, 2000u));
  const std::uint64_t exported = file_of(clocked_image);
  rig.host.close_descriptor(clocked_image);
  CHECK_EQ(rig.host.open_descriptor(), clocked_image);
  const std::uint32_t closed = rig.host.exports_closed();
  CHECK_EQ(rig.host.run_main_loop(), 1u);
  CHECK_EQ(rig.host.images_shown(0u), 1u);
  CHECK_EQ(rig.host.last_image_file(0u), exported);
  CHECK(rig.host.last_image(0u).fd != clocked_image);
  CHECK_EQ(rig.host.exports_closed(), closed + 1u);
  CHECK(rig.device.invariants_hold()); }

TEST(virtio_gpu_av_quiesce, a_frame_the_executor_cannot_export_shows_nothing_and_a_display_thread_that_leaves_answers_true)
{ ClockedDevice rig;
  CHECK(rig.device.show_frame(0u, 0x99u));
  CHECK(!rig.host.wait_for_main_loop_work(1u, 200u));
  CHECK(rig.device.quiesce());
  CHECK(!rig.host.wait_for_main_loop_work(1u, 0u));
  CHECK_EQ(rig.host.images_shown(0u), 0u);
  CHECK_EQ(rig.host.exports_closed(), 0u);
  CHECK(rig.device.quiesce());
  CHECK(rig.device.invariants_hold()); }

TEST(virtio_gpu_av_display_clock, a_latched_frame_is_never_exported_on_the_main_loop_even_when_no_thread_can_export_it)
{ ClockedDevice rig;
  CHECK_EQ(rig.register_page(0x401000u), 0x1100u);
  CHECK(rig.device.post_frame(0u, 5u, 0x51u));
  rig.host.fail_thread_start_at(1u);
  rig.host.set_clock(1000u + 16666667u);
  CHECK(rig.host.wait_for_main_loop_work(1u, 2000u));
  CHECK_EQ(rig.host.run_main_loop(), 1u);
  CHECK_EQ(rig.host.images_shown(0u), 0u);
  rig.device.show_exported_images();
  CHECK_EQ(rig.host.images_shown(0u), 0u);
  CHECK(rig.device.invariants_hold()); }

TEST(virtio_gpu_av_display_clock, a_host_with_no_lock_for_the_clock_is_not_realized)
{ MockHost host;
  host.add_gpu(first);
  std::uint32_t mutexes = 0u;
  {
      VirtioGpuAv counted(host);
      char       bytes[96];
      TextBuffer message(bytes, sizeof bytes);
      CHECK_STATUS(counted.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
      mutexes = host.live_mutexes();
  }
  VirtioGpuAv device(host);
  host.fail_mutex_at(mutexes - 2u);
  char       bytes[128];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::no_memory);
  CHECK(std::strstr(message.text(), "display clock") != nullptr);
  VirtioGpuAv engineless(host);
  host.fail_mutex_at(mutexes - 1u);
  TextBuffer other(bytes, sizeof bytes);
  CHECK_STATUS(engineless.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, other), Status::no_memory);
  CHECK(std::strstr(other.text(), "present engine") != nullptr); }

TEST(virtio_gpu_av_present_engine, the_engine_is_offered_takes_presents_and_stops_at_a_reset)
{ ClockedDevice rig;
  CHECK((features_of(rig.device) & av::CapsetInfo::feature_present_engine) != 0u);
  CHECK((features_of(rig.device) & av::CapsetInfo::feature_present_from_image) != 0u);
  CHECK((features_of(rig.device) & av::CapsetInfo::feature_present_between_surfaces) != 0u);
  CHECK((features_of(rig.device) & av::CapsetInfo::feature_present_from_surface) != 0u);
  GpuRequestBuilder page(0x02F6u);
  page.u64(0x402000u);
  MockRequest registered(page.bytes(), page.size());
  CHECK(rig.device.control(&registered, 0x02F6u));
  CHECK(av::pump_main_loop(rig.host, [&registered] { return registered.answered(); }));
  CHECK_EQ(registered.response_type(), 0x1100u);
  std::uint32_t magic = 0u;
  std::memcpy(&magic, rig.host.guest_ram(0x402000u), sizeof magic);
  CHECK_EQ(magic, 0x00505641u);
  const std::uint32_t threads = rig.host.live_threads();
  CHECK(threads >= 1u);
  GpuRequestBuilder present(0x02F7u);
  present.u64(2u);
  MockRequest queued(present.bytes(), present.size());
  CHECK(rig.device.control(&queued, 0x02F7u));
  CHECK_EQ(queued.response_type(), 0x1205u);
  std::uint64_t completed = 0u;
  std::memcpy(&completed, rig.host.guest_ram(0x402000u + 8u), sizeof completed);
  CHECK_EQ(completed, 1u);
  CHECK(rig.device.invariants_hold());
  rig.device.reset();
  CHECK_EQ(rig.host.live_threads(), threads);
  MockRequest after(present.bytes(), present.size());
  CHECK(rig.device.control(&after, 0x02F7u));
  CHECK_EQ(after.response_type(), 0x1205u);
  std::memcpy(&completed, rig.host.guest_ram(0x402000u + 8u), sizeof completed);
  CHECK_EQ(completed, 1u); }

TEST(virtio_gpu_av_export, serves_the_bound_gpu_s_surfaces_and_revokes_them_at_a_release_and_a_reset)
{ MockHost host;
  host.add_gpu(first);
  host.place_gpu_on_pci(0u, MockHost::PciBus{0u, 3u, 0u, 0u});
  av::MockExecutorOps executor(AV_EXECUTOR_SUB_API_D3D);
  VirtioGpuAv device(host);
  av::FakeExportConsumer early;
  CHECK(!device.export_accepted(early.device_end(), true));
  early.refused();
  executor.serve_surface(0x51u, AvExportedImage{host.open_descriptor(), 0u, 16u, 16u, 64u, 0u, 0x34325241u, 0u, 0u},
                         4u, -1);
  char bytes[96];
  TextBuffer message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, &executor.table(), nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  av::FakeExportConsumer stranger;
  CHECK(!device.export_accepted(stranger.device_end(), false));
  stranger.refused();
  av::FakeExportConsumer consumer;
  CHECK(device.export_accepted(consumer.device_end(), true));
  av::ExportAnswer answer;
  CHECK(consumer.send(av::ExportRequest(av::ExportOperation::hello, 0u, 1u)));
  CHECK_STATUS(consumer.receive(answer), Status::ok);
  CHECK_STATUS(answer.status(), Status::ok);
  CHECK_EQ(answer.greeting().uuid()[0], first[0]);
  CHECK(answer.greeting().on_pci());
  CHECK_EQ(answer.greeting().bus(), 3u);
  CHECK(consumer.send(av::ExportRequest(av::ExportOperation::export_surface, 0x51u, 2u)));
  CHECK_STATUS(consumer.receive(answer), Status::ok);
  CHECK_STATUS(answer.status(), Status::ok);
  CHECK_EQ(executor.last_domain_gpu(), first[0]);
  CHECK(executor.last_domain() != 0u);
  CHECK(consumer.descriptor() >= 0);
  GpuRequestBuilder release(0x02F1u);
  release.u64(0x51u);
  MockRequest release_request(release.bytes(), release.size());
  CHECK(device.control(&release_request, 0x02F1u));
  CHECK(av::settle_device(host, device));
  CHECK_EQ(release_request.response_type(), 0x1100u);
  CHECK_STATUS(consumer.receive(answer), Status::ok);
  CHECK(answer.operation() == av::ExportOperation::revoked);
  CHECK_EQ(answer.surface(), 0x51u);
  device.reset();
  CHECK_STATUS(consumer.receive(answer), Status::ok);
  CHECK(answer.operation() == av::ExportOperation::revoked);
  CHECK_EQ(answer.surface(), 0u);
  CHECK_EQ(answer.reason(), 2u);
  CHECK(device.invariants_hold()); }


namespace {

std::uint32_t compose_two(void *, std::uint32_t, const AvScanoutPlane *planes, std::uint32_t count,
                          std::uint32_t width, std::uint32_t height, AvExportedImage *image)
{
    if (count != 2u || planes[1].key != 0x77u || width != 1280u || height != 800u) return AV_UNKNOWN;
    *image = AvExportedImage{13, 0u, width, height, width * 4u, 0u, 0x34325241u, 0u, 0u};
    return AV_EXECUTED;
}

}

TEST(virtio_gpu_av_export_head, composes_a_head_only_when_it_shows_more_than_its_base)
{ ClockedDevice rig;
  rig.executor.editable().compose_planes = compose_two;
  AvExportedImage image = {};
  CHECK(!rig.device.export_head(0u, 0u, image));
  CHECK(rig.device.export_head(0u, 0x51u, image));
  CHECK_EQ(image.fd, clocked_image);
  const auto send = [&](std::uint32_t layer, std::uint64_t key, std::uint32_t right) {
      GpuRequestBuilder request(av::ScanoutPlaneRequest::type);
      request.u32(0u).u32(layer).u32(av::ScanoutPlaneRequest::flag_shown).u32(0u).u64(key);
      request.u32(0u).u32(0u).u32(right).u32(800u);
      request.u32(0u).u32(0u).u32(right).u32(800u);
      request.u32(1280u).u32(800u);
      MockRequest mock(request.bytes(), request.size());
      return rig.device.control(&mock, av::ScanoutPlaneRequest::type) ? mock.response_type() : 0u;
  };
  CHECK_EQ(send(0u, 0x51u, 1280u), 0x1100u);
  CHECK(rig.device.export_head(0u, 0x51u, image));
  CHECK_EQ(image.fd, clocked_image);
  CHECK_EQ(send(1u, 0x77u, 640u), 0x1100u);
  CHECK(rig.device.export_head(0u, 0x51u, image));
  CHECK_EQ(image.fd, 13);
  rig.device.reset();
  CHECK(rig.device.export_head(0u, 0x51u, image)); }

TEST(virtio_gpu_av_realize, a_host_that_runs_out_of_mutexes_or_events_at_any_point_leaves_the_device_unrealized)
{ std::uint32_t clock_failures = 0u;
  for (std::uint32_t nth = 1u; nth <= 24u; nth++) {
      for (std::uint32_t kind = 0u; kind < 2u; kind++) {
          const bool event = kind != 0u;
          MockHost host;
          host.add_gpu(first);
          if (event) host.fail_event_at(nth);
          else host.fail_mutex_at(nth);
          VirtioGpuAv device(host);
          char        bytes[160];
          TextBuffer  message(bytes, sizeof bytes);
          const Status realized = device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message);
          if (realized == Status::ok) {
              CHECK(device.realized());
              device.reset();
              continue;
          }
          CHECK(message.length() != 0u);
          CHECK(!device.realized());
          CHECK_EQ(host.live_threads(), 0u);
          device.reset();
          CHECK(device.invariants_hold());
          if (std::strstr(message.text(), "display clock") != nullptr) clock_failures++;
          TextBuffer again(bytes, sizeof bytes);
          CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, again), Status::ok);
          CHECK(device.realized());
          CHECK_EQ(host.live_threads(), 1u);
          device.reset();
      }
  }
  CHECK(clock_failures >= 3u); }

TEST(virtio_gpu_av_export, an_unrealized_device_exports_composes_and_reads_nothing)
{ MockHost host;
  VirtioGpuAv device(host);
  AvExportedImage image = {};
  std::uint8_t    pixels[16] = {};
  CHECK(!device.export_image(0x51u, image));
  CHECK(!device.export_head(0u, 0x51u, image));
  CHECK(!device.read_image(0x51u, pixels, 4u, 1u, 1u));
  CHECK(device.invariants_hold()); }

TEST(virtio_gpu_av_control, a_present_copy_request_is_answered_by_the_device)
{ MockHost host;
  host.add_gpu(first);
  host.add_guest_ram(0x400000u, 0x10000u);
  VirtioGpuAv device(host);
  char        bytes[64];
  TextBuffer  message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  GpuRequestBuilder copy(0x02F2u);
  MockRequest       mock(copy.bytes(), copy.size());
  CHECK(device.control(&mock, 0x02F2u));
  CHECK(mock.answered());
  device.reset(); }

TEST(virtio_gpu_av_control, a_window_stats_page_request_is_answered_by_the_device_even_when_the_page_is_refused)
{ MockHost host;
  host.add_gpu(first);
  host.add_guest_ram(0x400000u, 0x10000u);
  VirtioGpuAv device(host);
  char        bytes[64];
  TextBuffer  message(bytes, sizeof bytes);
  CHECK_STATUS(device.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  GpuRequestBuilder page(0x02F9u);
  page.u64(0x401000u);
  MockRequest mock(page.bytes(), page.size());
  CHECK(device.control(&mock, 0x02F9u));
  CHECK(mock.answered());
  CHECK_EQ(mock.response_type(), 0x1205u);
  device.reset(); }

TEST(virtio_gpu_av_invariants, a_host_blob_a_present_engine_or_an_export_connection_that_breaks_theirs_is_detected)
{ MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x10000u);
  VirtioGpuAv blobs(host);
  char        bytes[64];
  TextBuffer  message(bytes, sizeof bytes);
  CHECK_STATUS(blobs.realize("auto", false, nullptr, nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
  av::VirtioGpuAvProbe::place_host_blob(blobs, av::HostBlobId::first);
  CHECK(!blobs.invariants_hold());
  blobs.reset();
  CHECK(av::settle_device(host, blobs));
  VirtioGpuAv presents(host);
  av::VirtioGpuAvProbe::break_presents(presents, av::PresentEngine::depth);
  CHECK(!presents.invariants_hold());
  av::VirtioGpuAvProbe::break_presents(presents, 0u);
  CHECK(presents.invariants_hold());
  VirtioGpuAv exports(host);
  av::VirtioGpuAvProbe::describe_export(exports, 3);
  CHECK(!exports.invariants_hold());
  av::VirtioGpuAvProbe::describe_export(exports, -1);
  CHECK(exports.invariants_hold()); }

TEST(virtio_gpu_av_invariants, an_export_connection_on_a_device_that_was_never_realized_is_detected)
{ MockHost host;
  VirtioGpuAv device(host);
  av::FakeExportConsumer consumer;
  CHECK_STATUS(av::VirtioGpuAvProbe::accept_export(device, consumer.device_end()), Status::ok);
  CHECK(!device.invariants_hold());
  device.reset(); }

namespace {

int renderer_image = -1;

std::uint32_t export_renderer_image(void *, std::uint32_t, std::uint64_t key, AvExportedImage *image)
{
    if (key != 0x61u || renderer_image < 0) return AV_UNKNOWN;
    *image = AvExportedImage{renderer_image, 1u, 640u, 480u, 2560u, 0u, 0x34325258u, 0u, 0u};
    return AV_EXECUTED;
}

}

TEST(virtio_gpu_av_show_frame, with_a_renderer_a_frame_is_asked_without_waiting_and_shown_when_it_answers)
{ RendererDevice rig;
  int ends[2] = {-1, -1};
  CHECK_EQ(::pipe2(ends, O_CLOEXEC), 0);
  ::close(ends[1]);
  renderer_image = ends[0];
  rig.executor().editable().export_image = export_renderer_image;
  rig.host().add_display_heads(2u);
  rig.host().set_clock(1000u);
  CHECK_STATUS(rig.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so"), Status::ok);
  rig.device().status(DriverStatus::driver_ok);
  CHECK(rig.device().show_frame(0u, 0x61u));
  CHECK_EQ(rig.host().images_shown(0u), 0u);
  rig.device().renderer_due();
  CHECK_EQ(rig.host().images_shown(0u), 1u);
  CHECK_EQ(rig.host().last_image(0u).width, 640u);
  CHECK(!rig.device().show_frame(1u, 0u));
  GpuRequestBuilder page(0x02F4u);
  page.u64(0x101000u);
  MockRequest page_request(page.bytes(), page.size());
  CHECK(rig.device().control(&page_request, 0x02F4u));
  CHECK_EQ(page_request.response_type(), 0x1100u);
  CHECK(rig.device().post_frame(0u, 5u, 0x61u));
  rig.host().set_clock(1000u + 16666667u);
  CHECK(rig.host().wait_for_main_loop_work(1u, 2000u));
  CHECK(rig.host().run_main_loop() >= 1u);
  CHECK_EQ(rig.host().images_shown(0u), 1u);
  rig.device().renderer_due();
  CHECK_EQ(rig.host().images_shown(0u), 2u);
  const auto plane = [&](std::uint32_t layer, std::uint64_t key, std::uint32_t right) {
      GpuRequestBuilder request(av::ScanoutPlaneRequest::type);
      request.u32(0u).u32(layer).u32(av::ScanoutPlaneRequest::flag_shown).u32(0u).u64(key);
      request.u32(0u).u32(0u).u32(right).u32(800u);
      request.u32(0u).u32(0u).u32(right).u32(800u);
      request.u32(1280u).u32(800u);
      MockRequest mock(request.bytes(), request.size());
      return rig.device().control(&mock, av::ScanoutPlaneRequest::type) ? mock.response_type() : 0u;
  };
  CHECK_EQ(plane(0u, 0x61u, 1280u), 0x1100u);
  CHECK_EQ(plane(1u, 0x77u, 640u), 0x1100u);
  CHECK(!rig.device().show_frame(0u, 0x61u));
  CHECK(rig.device().post_frame(0u, 6u, 0x61u));
  rig.host().set_clock(1000u + 2u * 16666667u);
  CHECK(rig.host().wait_for_main_loop_work(1u, 2000u));
  CHECK(rig.host().run_main_loop() >= 1u);
  rig.device().renderer_due();
  CHECK_EQ(rig.host().images_shown(0u), 2u);
  const std::uint32_t kills = rig.host().renderer_kills();
  rig.host().fail_renderer_send_at(1u);
  CHECK(!rig.device().show_frame(1u, 0x61u));
  CHECK_EQ(rig.host().renderer_kills(), kills + 1u);
  rig.device().reset();
  ::close(ends[0]);
  renderer_image = -1;
  CHECK(rig.device().invariants_hold()); }

namespace {

bool latched_on_page(av::MockHost &host, std::uint32_t head, std::uint64_t sequence, std::uint32_t &latched)
{
    constexpr std::uint64_t page = 0x101000u;
    const timespec pause = {0, 100000};
    for (std::uint32_t waited = 0u; waited < 20000u; waited++) {
        const std::uint8_t *const base = host.guest_ram(page + 32u + 64u * head);
        std::uint32_t before = 0u;
        std::uint32_t after = 0u;
        std::uint8_t  fields[av::VblankRecord::encoded_size] = {};
        std::memcpy(&before, base, sizeof before);
        std::memcpy(fields, base + av::VblankRecord::fields_at, sizeof fields);
        std::memcpy(&after, base, sizeof after);
        av::VblankRecord record;
        if (before == after && before % 2u == 0u && record.decode(fields, sizeof fields) == Status::ok &&
            record.sequence() >= sequence) {
            latched = record.latched();
            return true;
        }
        nanosleep(&pause, nullptr);
    }
    return false;
}

}

TEST(virtio_gpu_av_show_frame, with_a_renderer_a_head_latches_nothing_new_while_its_export_is_out_and_shows_no_frame_early)
{ RendererDevice rig;
  int ends[2] = {-1, -1};
  CHECK_EQ(::pipe2(ends, O_CLOEXEC), 0);
  ::close(ends[1]);
  renderer_image = ends[0];
  rig.executor().editable().export_image = export_renderer_image;
  rig.host().add_display_heads(1u);
  rig.host().set_clock(1000u);
  CHECK_STATUS(rig.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so"), Status::ok);
  rig.device().status(DriverStatus::driver_ok);
  GpuRequestBuilder page(0x02F4u);
  page.u64(0x101000u);
  MockRequest page_request(page.bytes(), page.size());
  CHECK(rig.device().control(&page_request, 0x02F4u));
  CHECK_EQ(page_request.response_type(), 0x1100u);
  CHECK(rig.device().post_frame(0u, 5u, 0x61u));
  CHECK(rig.device().show_frame(0u, 0x61u));
  rig.device().renderer_due();
  CHECK_EQ(rig.host().images_shown(0u), 0u);
  rig.host().set_clock(1000u + 16666667u);
  CHECK(rig.host().wait_for_main_loop_work(1u, 2000u));
  CHECK(rig.host().run_main_loop() >= 1u);
  std::uint32_t latched = 0u;
  CHECK(latched_on_page(rig.host(), 0u, 1u, latched));
  CHECK_EQ(latched, 5u);
  CHECK(rig.device().post_frame(0u, 6u, 0x61u));
  CHECK(rig.device().show_frame(0u, 0x61u));
  rig.host().set_clock(1000u + 2u * 16666667u);
  CHECK(latched_on_page(rig.host(), 0u, 2u, latched));
  CHECK_EQ(latched, 5u);
  rig.device().renderer_due();
  CHECK_EQ(rig.host().images_shown(0u), 1u);
  rig.device().renderer_due();
  CHECK_EQ(rig.host().images_shown(0u), 1u);
  rig.host().set_clock(1000u + 3u * 16666667u);
  CHECK(latched_on_page(rig.host(), 0u, 3u, latched));
  CHECK_EQ(latched, 6u);
  CHECK(rig.host().wait_for_main_loop_work(1u, 2000u));
  CHECK(rig.host().run_main_loop() >= 1u);
  rig.device().renderer_due();
  CHECK_EQ(rig.host().images_shown(0u), 2u);
  rig.device().reset();
  ::close(ends[0]);
  renderer_image = -1;
  CHECK(rig.device().invariants_hold()); }

namespace {

bool export_out_for_frame_five(RendererDevice &rig)
{
    rig.executor().editable().export_image = export_renderer_image;
    rig.host().add_display_heads(1u);
    rig.host().set_clock(1000u);
    if (rig.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so") != Status::ok) return false;
    rig.device().status(DriverStatus::driver_ok);
    GpuRequestBuilder page(0x02F4u);
    page.u64(0x101000u);
    MockRequest page_request(page.bytes(), page.size());
    if (!rig.device().control(&page_request, 0x02F4u) || page_request.response_type() != 0x1100u) return false;
    if (!rig.device().post_frame(0u, 5u, 0x61u) || !rig.device().show_frame(0u, 0x61u)) return false;
    rig.host().set_clock(1000u + 16666667u);
    if (!rig.host().wait_for_main_loop_work(1u, 2000u) || rig.host().run_main_loop() < 1u) return false;
    std::uint32_t latched = 0u;
    return latched_on_page(rig.host(), 0u, 1u, latched) && latched == 5u && rig.host().images_shown(0u) == 0u;
}

bool reports(VirtioGpuAv &device, const char *expected)
{
    char dump[4096];
    av::StateWriter writer(dump, sizeof dump);
    writer.open("device", 0u);
    device.report(writer);
    return std::strstr(writer.dump(), expected) != nullptr;
}

}

TEST(virtio_gpu_av_report, a_frame_held_at_a_blank_behind_an_export_and_replaced_before_the_next_is_dropped)
{ RendererDevice rig;
  int ends[2] = {-1, -1};
  CHECK_EQ(::pipe2(ends, O_CLOEXEC), 0);
  ::close(ends[1]);
  renderer_image = ends[0];
  CHECK(export_out_for_frame_five(rig));
  CHECK(reports(rig.device(), "\ndevice/0/display_clock/0 posts=1 posts_dropped=0 blanks_held=0 blanks="));
  CHECK(rig.device().post_frame(0u, 6u, 0x61u));
  CHECK(rig.device().show_frame(0u, 0x61u));
  rig.host().set_clock(1000u + 2u * 16666667u);
  std::uint32_t latched = 0u;
  CHECK(latched_on_page(rig.host(), 0u, 2u, latched));
  CHECK_EQ(latched, 5u);
  CHECK(rig.device().post_frame(0u, 7u, 0x61u));
  CHECK(rig.device().show_frame(0u, 0x61u));
  CHECK(reports(rig.device(), "\ndevice/0/display_clock/0 posts=3 posts_dropped=1 blanks_held=1 blanks="));
  rig.device().renderer_due();
  CHECK_EQ(rig.host().images_shown(0u), 1u);
  rig.host().set_clock(1000u + 3u * 16666667u);
  CHECK(latched_on_page(rig.host(), 0u, 3u, latched));
  CHECK_EQ(latched, 7u);
  CHECK(reports(rig.device(), "\ndevice/0/display_clock/0 posts=3 posts_dropped=1 blanks_held=1 blanks="));
  CHECK(rig.host().wait_for_main_loop_work(1u, 2000u));
  CHECK(rig.host().run_main_loop() >= 1u);
  rig.device().renderer_due();
  CHECK_EQ(rig.host().images_shown(0u), 2u);
  rig.device().reset();
  CHECK(reports(rig.device(), "\ndevice/0/display_clock/0 posts=3 posts_dropped=1 blanks_held=1 blanks="));
  ::close(ends[0]);
  renderer_image = -1;
  CHECK(rig.device().invariants_hold()); }

TEST(virtio_gpu_av_report, a_frame_held_at_a_blank_and_latched_once_the_export_is_answered_is_not_dropped)
{ RendererDevice rig;
  int ends[2] = {-1, -1};
  CHECK_EQ(::pipe2(ends, O_CLOEXEC), 0);
  ::close(ends[1]);
  renderer_image = ends[0];
  CHECK(export_out_for_frame_five(rig));
  CHECK(rig.device().post_frame(0u, 6u, 0x61u));
  CHECK(rig.device().show_frame(0u, 0x61u));
  rig.host().set_clock(1000u + 2u * 16666667u);
  std::uint32_t latched = 0u;
  CHECK(latched_on_page(rig.host(), 0u, 2u, latched));
  CHECK_EQ(latched, 5u);
  rig.device().renderer_due();
  CHECK_EQ(rig.host().images_shown(0u), 1u);
  rig.host().set_clock(1000u + 3u * 16666667u);
  CHECK(latched_on_page(rig.host(), 0u, 3u, latched));
  CHECK_EQ(latched, 6u);
  CHECK(rig.device().post_frame(0u, 7u, 0x61u));
  CHECK(rig.device().post_frame(0u, 8u, 0x61u));
  CHECK(reports(rig.device(), "\ndevice/0/display_clock/0 posts=4 posts_dropped=0 blanks_held=1 blanks="));
  CHECK(rig.host().wait_for_main_loop_work(1u, 2000u));
  CHECK(rig.host().run_main_loop() >= 1u);
  rig.device().renderer_due();
  CHECK_EQ(rig.host().images_shown(0u), 2u);
  rig.device().reset();
  ::close(ends[0]);
  renderer_image = -1;
  CHECK(rig.device().invariants_hold()); }

TEST(virtio_gpu_av_renderer_due, with_the_contexts_in_process_there_is_nothing_to_take)
{ ClockedDevice rig;
  rig.device.renderer_due();
  CHECK_EQ(rig.host.images_shown(0u), 0u);
  CHECK(rig.device.invariants_hold()); }

TEST(virtio_gpu_av_show_frame, in_process_a_frame_is_handed_to_the_display_thread_that_exports_it)
{ { MockHost    host;
    VirtioGpuAv unrealized(host);
    CHECK(!unrealized.show_frame(0u, 0x51u)); }
  ClockedDevice rig;
  CHECK(!rig.device.show_frame(av::DisplayClock::heads, 0x51u));
  CHECK(!rig.device.show_frame(2u, 0x51u));
  rig.host.fail_thread_start_at(1u);
  CHECK(!rig.device.show_frame(0u, 0x51u));
  CHECK(rig.device.show_frame(0u, 0x51u));
  CHECK(rig.host.wait_for_main_loop_work(1u, 2000u));
  CHECK(rig.host.run_main_loop() >= 1u);
  CHECK_EQ(rig.host.images_shown(0u), 1u);
  CHECK_EQ(rig.host.last_image(0u).width, 640u);
  CHECK(rig.device.invariants_hold()); }

namespace {

std::uint32_t hybrid_features(std::uint32_t before, std::uint32_t after)
{
    MockHost host;
    host.add_gpu(first);
    av::MockExecutorOps library(AV_EXECUTOR_SUB_API_VULKAN);
    VirtioGpuAv device(host);
    device.offer_hybrid(before);
    char bytes[96];
    TextBuffer message(bytes, sizeof bytes);
    CHECK_STATUS(device.realize("auto", false, &library.table(), nullptr, nullptr, nullptr, 0u, 0u, message), Status::ok);
    device.offer_hybrid(after);
    device.status(DriverStatus::driver_ok);
    CHECK_EQ(host.unclaimed_violations(), 0u);
    return features_of(device) &
           static_cast<std::uint32_t>(av::CapsetInfo::feature_hybrid_integrated | av::CapsetInfo::feature_hybrid_discrete);
}

}

TEST(virtio_gpu_av_offer_hybrid, the_role_offered_once_the_device_is_realized_is_the_feature_the_guest_reads)
{ CHECK_EQ(hybrid_features(av::DeviceCapset::hybrid_off, av::DeviceCapset::hybrid_discrete),
           static_cast<std::uint32_t>(av::CapsetInfo::feature_hybrid_discrete));
  CHECK_EQ(hybrid_features(av::DeviceCapset::hybrid_off, av::DeviceCapset::hybrid_integrated),
           static_cast<std::uint32_t>(av::CapsetInfo::feature_hybrid_integrated));
  CHECK_EQ(hybrid_features(av::DeviceCapset::hybrid_off, av::DeviceCapset::hybrid_off), 0u);
  CHECK_EQ(hybrid_features(av::DeviceCapset::hybrid_discrete, av::DeviceCapset::hybrid_off), 0u); }

TEST(virtio_gpu_av_display_clock, a_display_thread_exports_each_frame_asked_once_and_nothing_with_none_asked)
{ ClockedDevice rig;
  CHECK(rig.device.show_frame(0u, 0x51u));
  CHECK(rig.host.wait_for_main_loop_work(1u, 2000u));
  CHECK_EQ(rig.host.run_main_loop(), 1u);
  CHECK_EQ(rig.host.images_shown(0u), 1u);
  void *thread = nullptr;
  CHECK_STATUS(rig.host.start_thread([](void *device) { static_cast<VirtioGpuAv *>(device)->export_latched_frames(); },
                                     &rig.device, thread),
               Status::ok);
  rig.host.join_thread(thread);
  CHECK(!rig.host.wait_for_main_loop_work(1u, 0u));
  rig.device.show_exported_images();
  CHECK_EQ(rig.host.images_shown(0u), 1u);
  CHECK_EQ(rig.host.images_shown(1u), 0u);
  CHECK(rig.device.invariants_hold()); }

namespace {

constexpr std::uint64_t engine_page = 0x180000u;

void attach_engine(VirtioGpuAv &device, MockHost &host, std::uint64_t address)
{
    GpuRequestBuilder page(0x02F6u);
    page.u64(address);
    MockRequest registered(page.bytes(), page.size());
    CHECK(device.control(&registered, 0x02F6u));
    CHECK(av::pump_main_loop(host, [&registered] { return registered.answered(); }));
    CHECK_EQ(registered.response_type(), 0x1100u);
}

void queue_surfaces(VirtioGpuAv &device, std::uint64_t ticket, std::uint64_t source, std::uint64_t destination)
{
    using Request = av::QueuedPresentRequest;
    const av::PresentCopyRequest copy(av::PresentOperation::blt, 0u, 0u, 1u, 0u, 0u, 0u, 0u);
    std::uint8_t                 bytes[Request::encoded_size + av::PresentRegion::encoded_size] = {};
    av::WireWriter               writer(bytes, sizeof bytes);
    Request(ticket, av::SurfacePair(source, destination), copy).write(writer);
    av::PresentRegion(0u, 0u, 0u, 0u, 16u, 2u).write(writer);
    MockRequest queued(bytes, sizeof bytes);
    CHECK(device.control(&queued, Request::type));
    CHECK_EQ(queued.response_type(), 0x1100u);
}

std::uint64_t progress_at(RendererDevice &rig, std::uint32_t offset)
{
    std::uint64_t value = 0u;
    __atomic_load(reinterpret_cast<std::uint64_t *>(rig.host().guest_ram(engine_page + offset)), &value,
                  __ATOMIC_ACQUIRE);
    return value;
}

}

TEST(virtio_gpu_av_present_engine, with_a_renderer_a_present_between_surfaces_is_copied_there)
{ RendererDevice rig;
  rig.executor().serve_copy(9u, 10u, true);
  CHECK_STATUS(rig.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so"), Status::ok);
  attach_engine(rig.device(), rig.host(), engine_page);
  const auto completes = [&rig](std::uint64_t ticket) {
      return av::pump_main_loop(rig.host(), [&rig, ticket] {
          rig.peer().settle();
          rig.device().renderer_due();
          return progress_at(rig, 8u) == ticket;
      });
  };
  queue_surfaces(rig.device(), 1u, 9u, 10u);
  CHECK(completes(1u));
  CHECK_EQ(rig.executor().copies_taken(), 1u);
  CHECK_EQ(progress_at(rig, 16u), 0u);
  queue_surfaces(rig.device(), 2u, 9u, 11u);
  CHECK(completes(2u));
  CHECK_EQ(progress_at(rig, 16u), 1u);
  CHECK_EQ(rig.host().renderer_kills(), 0u);
  CHECK(rig.device().invariants_hold()); }

TEST(virtio_gpu_av_quiesce, a_copy_the_renderer_has_not_answered_does_not_keep_the_present_engines_thread)
{ RendererDevice rig;
  CHECK_STATUS(rig.realize("/usr/libexec/av-renderer", "/opt/av/libav_executor.so"), Status::ok);
  attach_engine(rig.device(), rig.host(), engine_page);
  queue_surfaces(rig.device(), 1u, 9u, 10u);
  CHECK(rig.host().wait_for_main_loop_work(1u, 5000u));
  const std::uint32_t threads = rig.host().live_threads();
  CHECK(rig.device().quiesce());
  CHECK_EQ(rig.host().live_threads(), threads - 1u);
  CHECK_EQ(rig.executor().copies_taken(), 0u); }

namespace {

std::atomic<bool> copy_entered{false};
std::atomic<bool> copy_released{false};

std::uint32_t copy_in_the_host_driver(void *, std::uint32_t, std::uint64_t, std::uint64_t, const AvCopyRegion *,
                                      std::uint32_t, std::uint32_t)
{
    const timespec pause = {0, 100000};
    copy_entered = true;
    while (!copy_released) nanosleep(&pause, nullptr);
    return AV_UNKNOWN;
}

}

TEST(virtio_gpu_av_quiesce, a_present_thread_left_in_the_host_driver_answers_false_and_keeps_its_locks)
{ ClockedDevice rig;
  copy_entered = false;
  copy_released = false;
  rig.executor.editable().copy_surface = copy_in_the_host_driver;
  attach_engine(rig.device, rig.host, 0x402000u);
  queue_surfaces(rig.device, 1u, 9u, 10u);
  CHECK(av::DriverPatience().waited([] { return copy_entered.load(); }));
  PresentEngine &engine = av::VirtioGpuAvProbe::presents(rig.device);
  void *const    thread = av::PresentEngineProbe::thread(engine);
  std::thread    pusher([&rig, exited = av::PresentEngineProbe::exited(engine)] {
      std::uint64_t deadline = 0u;
      CHECK(av::DriverPatience().waited([&] { return rig.host.deadline_of(exited, deadline); }));
      rig.host.set_clock(deadline);
  });
  CHECK(!rig.device.quiesce());
  CHECK(av::VirtioGpuAvProbe::copies_abandoned(rig.device));
  pusher.join();
  copy_released = true;
  rig.host.join_thread(thread);
  av::PresentEngineProbe::release_handles(engine, rig.host);
  CHECK_EQ(rig.host.unclaimed_violations(), 0u); }
