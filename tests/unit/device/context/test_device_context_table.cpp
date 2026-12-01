#include "core/support/status.hpp"
#include "device/context/device_context.hpp"
#include "device/context/device_context_table.hpp"
#include "device/recording/wire_recorder.hpp"
#include "device/execution/executor_library.hpp"
#include "device/fence/fence_interrupts.hpp"
#include "device/memory/blob_table.hpp"
#include "device/memory/host_blob_table.hpp"
#include "harness/context/guest_blob_maker.hpp"
#include "harness/context/ring_blob_writer.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/context/gpu_identity.hpp"
#include "proto/context/protocol_version.hpp"
#include "proto/context/sub_api.hpp"
#include "core/trace/state_writer.hpp"
#include "device/threading/work_item.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/host_violation.hpp"
#include "harness/host/mock_host.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <sched.h>
#include <thread>

using av::BlobTable;
using av::DeviceContext;
using av::DeviceContextTable;
using av::ExecutorLibrary;
using av::FenceInterrupts;
using av::HostViolation;
using av::MockHost;
using av::Status;
using av::WorkItem;

namespace av {

struct DeviceContextTableProbe {
    static void place(DeviceContextTable &table, std::uint32_t id, bool started)
    {
        for (ObjectStorage<DeviceContext> &slot : table.slots_)
            if (!slot.constructed()) {
                static_cast<void>(slot.construct(table.host_, table.blobs_, table.owners_, table.interrupts_, table.library_, table.shares_,
                                                table.recorder_, table.ordering_, table.pulse_, id, "test"));
                if (started) static_cast<void>(slot.object().start());
                return;
            }
    }
};

}

namespace {

void tear_down(MockHost &host, DeviceContextTable &table)
{
    table.destroy_all();
    static_cast<void>(host.run_main_loop());
}

}

TEST(device_context_table_create, each_context_gets_its_own_running_worker)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  CHECK_STATUS(table.create(1u, "test"), Status::ok);
  CHECK_STATUS(table.create(7u, "test"), Status::ok);
  CHECK(table.invariants_hold());
  CHECK_EQ(table.live(), 2u);
  CHECK_EQ(host.live_threads(), 2u);
  DeviceContext *const context = table.find(7u);
  CHECK(context != nullptr);
  CHECK_EQ(context->id(), 7u);
  CHECK(context->running());
  std::atomic<std::uint32_t> ran{0u};
  CHECK_STATUS(context->post(WorkItem([](void *count) { (*static_cast<std::atomic<std::uint32_t> *>(count))++; },
                                      [](void *) {}, &ran)),
               Status::ok);
  CHECK(host.wait_for_main_loop_work(1u, 5000u));
  CHECK_EQ(host.run_main_loop(), 1u);
  CHECK_EQ(ran.load(), 1u);
  CHECK(table.find(2u) == nullptr);
  tear_down(host, table); }

TEST(device_context_table_report, writes_each_context_and_its_worker)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  char bytes[512];
  av::StateWriter empty(bytes, sizeof bytes);
  empty.open("device", 0u);
  table.report(empty);
  CHECK(std::strcmp(empty.dump(), "device/0\ndevice/0/contexts/0 live=0 reaping=0 refused_attaches=0") == 0);
  CHECK_STATUS(table.create(1u, "test"), Status::ok);
  CHECK_STATUS(table.create(7u, "test"), Status::ok);
  av::StateWriter two(bytes, sizeof bytes);
  table.report(two);
  const char *const expected =
      "contexts/0 live=2 reaping=0 refused_attaches=0\n"
      "contexts/0/context/1 name=test bound=false attached=false faulted=false head=0 last_fence=0 batches=0 executor=false\n"
      "contexts/0/context/1/worker/0 running=true pending=0 stopping=false\n"
      "contexts/0/context/7 name=test bound=false attached=false faulted=false head=0 last_fence=0 batches=0 executor=false\n"
      "contexts/0/context/7/worker/0 running=true pending=0 stopping=false";
  CHECK(std::strcmp(two.dump(), expected) == 0);
  CHECK(two.invariants_hold());
  tear_down(host, table); }

TEST(device_context_table_create, refuses_id_zero_a_live_id_and_a_full_table)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  CHECK_STATUS(table.create(0u, "test"), Status::invalid_parameter);
  CHECK_STATUS(table.create(3u, "test"), Status::ok);
  CHECK_STATUS(table.create(3u, "test"), Status::conflict);
  for (std::uint32_t id = 100u; table.live() < DeviceContextTable::max_contexts; id++)
      CHECK_STATUS(table.create(id, "test"), Status::ok);
  CHECK_STATUS(table.create(9999u, "test"), Status::no_space);
  CHECK(table.invariants_hold());
  tear_down(host, table);
  CHECK_EQ(table.live(), 0u);
  CHECK_EQ(host.live_threads(), 0u); }

TEST(device_context_table_create, a_worker_that_cannot_start_leaves_no_context)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  host.fail_thread_start_at(1u);
  CHECK_STATUS(table.create(5u, "test"), Status::no_memory);
  CHECK_EQ(table.live(), 0u);
  CHECK(table.invariants_hold());
  CHECK_STATUS(table.create(5u, "test"), Status::ok);
  tear_down(host, table); }

TEST(device_context_table_destroy, stops_the_worker_once)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  CHECK_STATUS(table.create(4u, "test"), Status::ok);
  CHECK_STATUS(table.destroy(4u), Status::ok);
  CHECK(table.invariants_hold());
  CHECK(table.find(4u) == nullptr);
  CHECK_STATUS(table.destroy(4u), Status::not_found);
  CHECK(host.wait_for_main_loop_work(1u, 5000u));
  CHECK_EQ(host.run_main_loop(), 1u);
  CHECK_EQ(table.reaping(), 0u);
  CHECK_EQ(host.live_threads(), 1u);
  table.destroy_all();
  CHECK_EQ(host.live_threads(), 0u); }

TEST(device_context_table_holds_doorbell, only_a_bound_context_holds_its_doorbell)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  host.set_hostmem_size(0x10000u);
  CHECK_STATUS(blobs.initialize(), Status::ok);
  CHECK_STATUS(table.initialize(), Status::ok);
  av::GuestBlobMaker maker(host, blobs);
  CHECK_STATUS(maker.create(1u, 0x2000u), Status::ok);
  CHECK_STATUS(maker.create(2u, 0x1000u), Status::ok);
  av::RingBlobWriter(blobs).write_header(1u, 12u);
  CHECK_STATUS(table.create(1u, "test"), Status::ok);
  CHECK_STATUS(table.create(2u, "test"), Status::ok);
  CHECK(!table.holds_doorbell(5u));
  const std::uint8_t uuid[av::GpuIdentity::uuid_bytes] = {};
  const av::CapsetInfo capset(av::ProtocolVersion(1u, 0u), 1u, 64u, 12u, 24u, 0u,
                              av::GpuIdentity(0u, 0u, 0u, uuid, 0u, 0u, ""));
  const av::ContextSetup setup(av::ProtocolVersion(1u, 0u), av::SubApi::vulkan, 1u, 12u, 2u, 5u, 0u);
  CHECK_STATUS(table.find(2u)->bind(setup, capset), Status::ok);
  CHECK(table.holds_doorbell(5u));
  CHECK(!table.holds_doorbell(0u));
  CHECK_STATUS(table.destroy(2u), Status::ok);
  CHECK(!table.holds_doorbell(5u));
  CHECK(host.wait_for_main_loop_work(1u, 5000u));
  CHECK_EQ(host.run_main_loop(), 1u);
  tear_down(host, table); }

namespace {

struct Gate {
    MockHost *host;
    void     *event;
};

}

TEST(device_context_table_destroy, a_busy_context_is_destroyed_at_once_and_its_pins_and_slot_go_when_its_worker_ends)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  host.set_hostmem_size(0x10000u);
  CHECK_STATUS(blobs.initialize(), Status::ok);
  CHECK_STATUS(table.initialize(), Status::ok);
  av::GuestBlobMaker maker(host, blobs);
  CHECK_STATUS(maker.create(1u, 0x2000u), Status::ok);
  CHECK_STATUS(maker.create(2u, 0x1000u), Status::ok);
  av::RingBlobWriter(blobs).write_header(1u, 12u);
  CHECK_STATUS(table.create(2u, "test"), Status::ok);
  const std::uint8_t uuid[av::GpuIdentity::uuid_bytes] = {};
  const av::CapsetInfo capset(av::ProtocolVersion(1u, 0u), 1u, 64u, 12u, 24u, 0u,
                              av::GpuIdentity(0u, 0u, 0u, uuid, 0u, 0u, ""));
  const av::ContextSetup setup(av::ProtocolVersion(1u, 0u), av::SubApi::vulkan, 1u, 12u, 2u, 5u, 0u);
  CHECK_STATUS(table.find(2u)->bind(setup, capset), Status::ok);
  Gate gate{&host, nullptr};
  CHECK_STATUS(host.create_event(gate.event), Status::ok);
  CHECK_STATUS(table.find(2u)->post(WorkItem([](void *held) {
                                                 auto *const g = static_cast<Gate *>(held);
                                                 g->host->wait_event(g->event);
                                             },
                                             nullptr, &gate)),
               Status::ok);
  while (table.find(2u)->worker().pending() != 0u) sched_yield();
  CHECK_STATUS(table.destroy(2u), Status::ok);
  CHECK(table.find(2u) == nullptr);
  CHECK_EQ(table.live(), 0u);
  CHECK_EQ(table.reaping(), 1u);
  CHECK(table.retiring_pins(1u));
  CHECK(table.retiring_pins(2u));
  CHECK(!table.retiring_pins(3u));
  CHECK(table.awaits_retiring_writer(1u));
  CHECK(table.awaits_retiring_writer(2u));
  CHECK(!table.awaits_retiring_writer(3u));
  CHECK_STATUS(blobs.release(1u), Status::invalid_state);
  CHECK_STATUS(blobs.retire(1u), Status::ok);
  CHECK(blobs.contains(1u));
  CHECK_STATUS(table.create(2u, "test"), Status::ok);
  CHECK(table.invariants_hold());
  CHECK_EQ(host.run_main_loop(), 0u);
  host.signal_event(gate.event);
  for (int round = 0; round < 5000 && table.reaping() != 0u; round++)
      if (host.wait_for_main_loop_work(1u, 1u)) static_cast<void>(host.run_main_loop());
  CHECK_EQ(table.reaping(), 0u);
  CHECK(!table.retiring_pins(1u));
  CHECK(!table.awaits_retiring_writer(1u));
  CHECK(!blobs.contains(1u));
  CHECK_STATUS(blobs.release(2u), Status::ok);
  CHECK_EQ(table.live(), 1u);
  CHECK(table.invariants_hold());
  tear_down(host, table);
  host.destroy_event(gate.event); }

TEST(device_context_table_destroy_all, a_worker_stuck_past_the_budget_is_left_running_with_its_slot_and_pins_and_reaped_when_it_ends)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  host.set_hostmem_size(0x10000u);
  CHECK_STATUS(blobs.initialize(), Status::ok);
  CHECK_STATUS(table.initialize(), Status::ok);
  av::GuestBlobMaker maker(host, blobs);
  CHECK_STATUS(maker.create(1u, 0x2000u), Status::ok);
  CHECK_STATUS(maker.create(2u, 0x1000u), Status::ok);
  av::RingBlobWriter(blobs).write_header(1u, 12u);
  CHECK_STATUS(table.create(2u, "test"), Status::ok);
  CHECK_STATUS(table.create(3u, "test"), Status::ok);
  const std::uint8_t uuid[av::GpuIdentity::uuid_bytes] = {};
  const av::CapsetInfo capset(av::ProtocolVersion(1u, 0u), 1u, 64u, 12u, 24u, 0u,
                              av::GpuIdentity(0u, 0u, 0u, uuid, 0u, 0u, ""));
  const av::ContextSetup setup(av::ProtocolVersion(1u, 0u), av::SubApi::vulkan, 1u, 12u, 2u, 5u, 0u);
  CHECK_STATUS(table.find(2u)->bind(setup, capset), Status::ok);
  Gate gate{&host, nullptr};
  CHECK_STATUS(host.create_event(gate.event), Status::ok);
  CHECK_STATUS(table.find(2u)->post(WorkItem([](void *held) {
                                                 auto *const g = static_cast<Gate *>(held);
                                                 g->host->wait_event(g->event);
                                             },
                                             nullptr, &gate)),
               Status::ok);
  while (table.find(2u)->worker().pending() != 0u) sched_yield();
  const std::uint64_t budget_ends = host.peek_clock() + DeviceContextTable::teardown_budget_nanoseconds;
  std::atomic<bool>   torn{false};
  std::thread         clock([&] {
      std::uint64_t deadline = 0u;
      // The pulse's wait for the context's attach deadline also lies past the budget, so only the drain's own
      // deadline may move the clock.
      while (!torn.load() && !(host.next_deadline(deadline) && deadline == budget_ends && host.live_threads() == 2u))
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
      if (!torn.load()) host.set_clock(deadline);
  });
  const std::uint32_t logged = host.logged();
  table.destroy_all();
  torn = true;
  clock.join();
  CHECK(host.logged() > logged);
  CHECK(std::strstr(host.last_log(), "did not exit") != nullptr);
  CHECK_EQ(table.live(), 0u);
  CHECK_EQ(table.reaping(), 1u);
  CHECK(table.retiring_pins(1u));
  CHECK_STATUS(blobs.release(1u), Status::invalid_state);
  CHECK_STATUS(table.create(2u, "test"), Status::ok);
  CHECK(table.invariants_hold());
  host.signal_event(gate.event);
  CHECK(host.wait_for_main_loop_work(1u, 5000u));
  CHECK_EQ(host.run_main_loop(), 1u);
  CHECK_EQ(table.reaping(), 0u);
  CHECK(!table.retiring_pins(1u));
  CHECK(table.invariants_hold());
  tear_down(host, table);
  CHECK_EQ(table.live(), 0u);
  host.destroy_event(gate.event); }

TEST(device_context_table_destroy_all, a_reset_past_a_stuck_worker_keeps_what_it_pins_mapped_and_its_late_unpin_spares_a_reused_id)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  host.set_hostmem_size(0x10000u);
  CHECK_STATUS(blobs.initialize(), Status::ok);
  CHECK_STATUS(table.initialize(), Status::ok);
  av::GuestBlobMaker maker(host, blobs);
  CHECK_STATUS(maker.create(1u, 0x2000u), Status::ok);
  CHECK_STATUS(maker.create(2u, 0x1000u), Status::ok);
  av::RingBlobWriter(blobs).write_header(1u, 12u);
  CHECK_STATUS(table.create(2u, "test"), Status::ok);
  const std::uint8_t uuid[av::GpuIdentity::uuid_bytes] = {};
  const av::CapsetInfo capset(av::ProtocolVersion(1u, 0u), 1u, 64u, 12u, 24u, 0u,
                              av::GpuIdentity(0u, 0u, 0u, uuid, 0u, 0u, ""));
  const av::ContextSetup setup(av::ProtocolVersion(1u, 0u), av::SubApi::vulkan, 1u, 12u, 2u, 5u, 0u);
  CHECK_STATUS(table.find(2u)->bind(setup, capset), Status::ok);
  Gate gate{&host, nullptr};
  CHECK_STATUS(host.create_event(gate.event), Status::ok);
  CHECK_STATUS(table.find(2u)->post(WorkItem([](void *held) {
                                                 auto *const g = static_cast<Gate *>(held);
                                                 g->host->wait_event(g->event);
                                             },
                                             nullptr, &gate)),
               Status::ok);
  while (table.find(2u)->worker().pending() != 0u) sched_yield();
  const std::uint64_t budget_ends = host.peek_clock() + DeviceContextTable::teardown_budget_nanoseconds;
  std::atomic<bool>   torn{false};
  std::thread         clock([&] {
      std::uint64_t deadline = 0u;
      // The pulse's wait for the context's attach deadline also lies past the budget, so only the drain's own
      // deadline may move the clock.
      while (!torn.load() && !(host.next_deadline(deadline) && deadline == budget_ends && host.live_threads() == 2u))
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
      if (!torn.load()) host.set_clock(deadline);
  });
  const std::uint32_t mapped = host.live_guest_mappings();
  table.destroy_all();
  torn = true;
  clock.join();
  CHECK_EQ(table.reaping(), 1u);
  blobs.release_all();
  CHECK(!blobs.contains(1u));
  CHECK(!blobs.contains(2u));
  CHECK_EQ(host.live_guest_mappings(), mapped);
  CHECK(blobs.invariants_hold());
  CHECK_STATUS(maker.create(1u, 0x1000u), Status::ok);
  av::BlobResource *reused = nullptr;
  CHECK_STATUS(blobs.pin(1u, 0u, reused), Status::ok);
  CHECK(!table.retiring_pins(1u));
  CHECK(!table.awaits_retiring_writer(1u));
  host.signal_event(gate.event);
  CHECK(host.wait_for_main_loop_work(1u, 5000u));
  CHECK_EQ(host.run_main_loop(), 1u);
  CHECK_EQ(table.reaping(), 0u);
  CHECK(blobs.contains(1u));
  CHECK(blobs.names(1u, reused));
  CHECK_STATUS(blobs.release(1u), Status::invalid_state);
  CHECK_EQ(host.live_guest_mappings(), 1u);
  CHECK(blobs.invariants_hold());
  blobs.unpin(reused);
  CHECK_STATUS(blobs.release(1u), Status::ok);
  CHECK_EQ(host.live_guest_mappings(), 0u);
  tear_down(host, table);
  host.destroy_event(gate.event); }

TEST(device_context_table, is_main_loop_only)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  void *thread = nullptr;
  CHECK_STATUS(host.start_thread(
                   [](void *context) {
                       auto *const t = static_cast<DeviceContextTable *>(context);
                       static_cast<void>(t->create(0u, "test"));
                       static_cast<void>(t->destroy(1u));
                       static_cast<void>(t->find(1u));
                       static_cast<void>(t->holds_doorbell(1u));
                   },
                   &table, thread),
               Status::ok);
  host.join_thread(thread);
  for (int call = 0; call < 4; call++) CHECK(host.claim(HostViolation::main_loop_required)); }

TEST(device_context_table_invariants, a_duplicate_id_a_zero_id_or_a_stopped_worker_is_detected)
{ MockHost host;
  BlobTable blobs(host); av::HostBlobTable owners(host);

  FenceInterrupts interrupts(host);
  ExecutorLibrary library;
  av::WireRecorder recorder(host);
  DeviceContextTable duplicate(host, blobs, owners, interrupts, library, recorder);
  CHECK_STATUS(duplicate.create(6u, "test"), Status::ok);
  CHECK_STATUS(duplicate.create(8u, "test"), Status::ok);
  av::DeviceContextTableProbe::place(duplicate, 6u, true);
  CHECK(!duplicate.invariants_hold());
  DeviceContextTable zero(host, blobs, owners, interrupts, library, recorder);
  av::DeviceContextTableProbe::place(zero, 0u, true);
  CHECK(!zero.invariants_hold());
  DeviceContextTable stopped(host, blobs, owners, interrupts, library, recorder);
  av::DeviceContextTableProbe::place(stopped, 9u, false);
  CHECK(!stopped.invariants_hold());
  tear_down(host, duplicate);
  tear_down(host, zero);
  tear_down(host, stopped); }

TEST(device_context_table_settle_d3d, a_table_with_no_direct3d_stream_does_not_wait)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  const std::uint64_t unprepared = host.mutex_locks();
  table.settle_d3d();
  CHECK_EQ(host.mutex_locks(), unprepared);
  CHECK_STATUS(table.initialize(), Status::ok);
  const std::uint64_t before = host.mutex_locks();
  table.settle_d3d();
  CHECK_EQ(host.mutex_locks(), before + 1u);
  CHECK_STATUS(table.create(3u, "test"), Status::ok);
  CHECK_EQ(table.live(), 1u);
  CHECK(table.invariants_hold());
  tear_down(host, table); }

TEST(device_context_table_finish_reaped, frees_a_destroyed_busy_context_s_slot_and_pins_only_once_its_worker_is_joined)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  host.set_hostmem_size(0x10000u);
  CHECK_STATUS(blobs.initialize(), Status::ok);
  CHECK_STATUS(table.initialize(), Status::ok);
  av::GuestBlobMaker maker(host, blobs);
  CHECK_STATUS(maker.create(1u, 0x2000u), Status::ok);
  CHECK_STATUS(maker.create(2u, 0x1000u), Status::ok);
  av::RingBlobWriter(blobs).write_header(1u, 12u);
  CHECK_STATUS(table.create(2u, "test"), Status::ok);
  const std::uint8_t uuid[av::GpuIdentity::uuid_bytes] = {};
  const av::CapsetInfo capset(av::ProtocolVersion(1u, 0u), 1u, 64u, 12u, 24u, 0u,
                              av::GpuIdentity(0u, 0u, 0u, uuid, 0u, 0u, ""));
  const av::ContextSetup setup(av::ProtocolVersion(1u, 0u), av::SubApi::vulkan, 1u, 12u, 2u, 5u, 0u);
  CHECK_STATUS(table.find(2u)->bind(setup, capset), Status::ok);
  Gate gate{&host, nullptr};
  CHECK_STATUS(host.create_event(gate.event), Status::ok);
  CHECK_STATUS(table.find(2u)->post(WorkItem([](void *held) {
                                                 auto *const g = static_cast<Gate *>(held);
                                                 g->host->wait_event(g->event);
                                             },
                                             nullptr, &gate)),
               Status::ok);
  while (table.find(2u)->worker().pending() != 0u) sched_yield();
  CHECK_STATUS(table.destroy(2u), Status::ok);
  CHECK_EQ(table.reaping(), 1u);
  table.finish_reaped();
  CHECK_EQ(table.reaping(), 1u);
  CHECK(table.retiring_pins(1u));
  host.signal_event(gate.event);
  for (int round = 0; round < 5000 && table.reaping() != 0u; round++) {
      table.finish_reaped();
      if (table.reaping() != 0u) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK_EQ(table.reaping(), 0u);
  CHECK(!table.retiring_pins(1u));
  CHECK(!table.retiring_pins(2u));
  CHECK(table.invariants_hold());
  static_cast<void>(host.run_main_loop());
  CHECK_EQ(table.reaping(), 0u);
  tear_down(host, table);
  host.destroy_event(gate.event); }

TEST(device_context_table_finish_reaped, is_main_loop_only)
{ MockHost host; BlobTable blobs(host); av::HostBlobTable owners(host); FenceInterrupts interrupts(host); ExecutorLibrary library; av::WireRecorder recorder(host);
  DeviceContextTable table(host, blobs, owners, interrupts, library, recorder);
  void *thread = nullptr;
  CHECK_STATUS(host.start_thread([](void *context) { static_cast<DeviceContextTable *>(context)->finish_reaped(); }, &table,
                                 thread),
               Status::ok);
  host.join_thread(thread);
  CHECK(host.claim(HostViolation::main_loop_required));
  CHECK(host.claim(HostViolation::main_loop_required)); }
