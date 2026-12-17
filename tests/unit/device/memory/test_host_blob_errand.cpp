#include "core/support/status.hpp"
#include "device/abi/av_executor.h"
#include "device/execution/context_executor.hpp"
#include "device/execution/executor_library.hpp"
#include "device/control/control_request.hpp"
#include "device/execution/executor_shares.hpp"
#include "device/memory/guest_ram_lendings.hpp"
#include "device/memory/host_blob_errand.hpp"
#include "device/memory/host_blob_table.hpp"
#include "harness/context/recording_context_plane.hpp"
#include "harness/executor/mock_executor_ops.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/mock_host.hpp"
#include "harness/host/mock_request.hpp"
#include "harness/memory/host_blob_maker.hpp"
#include "proto/context/gl_context_options.hpp"
#include "proto/context/sub_api.hpp"
#include "proto/resources/host_blob_id.hpp"
#include "proto/resources/host_memory_request.hpp"

#include <cstdint>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

using av::HostBlobErrand;
using av::HostMemoryRequest;
using av::MockHost;
using av::RecordingContextPlane;
using av::Status;

namespace {

constexpr std::uint64_t page = 0x1000u;
constexpr std::uint32_t blob = av::HostBlobId::first + 2u;
constexpr std::uint8_t  uuid[16] = {0x3C};

class Fixture {
public:
    Fixture() : table_(host_), maker_(host_, table_)
    {
        host_.set_hostmem_size(16u * page);
        CHECK_STATUS(maker_.initialize(plane_), Status::ok);
    }

    MockHost              &host() { return host_; }
    RecordingContextPlane &plane() { return plane_; }
    av::HostBlobTable     &table() { return table_; }

    void perform_on_worker(HostBlobErrand &errand)
    {
        void *thread = nullptr;
        CHECK_STATUS(host_.start_thread([](void *context) { static_cast<HostBlobErrand *>(context)->perform(); }, &errand,
                                        thread),
                     Status::ok);
        host_.join_thread(thread);
    }

private:
    MockHost              host_;
    RecordingContextPlane plane_;
    av::HostBlobTable     table_;
    av::HostBlobMaker     maker_;
};

void close_memory(const AvHostMemory &memory)
{
    if (memory.fd >= 0) close(memory.fd);
}

}

TEST(host_blob_errand_alias_from, holds_as_many_lenders_as_it_can_try_and_refuses_the_next)
{ Fixture             fixture;
  RecordingContextPlane lenders[HostBlobErrand::most_holders + 1u];
  HostBlobErrand      errand(fixture.table(), fixture.plane(), HostBlobErrand::Kind::alias, blob, 1u);
  for (std::uint32_t lender = 0u; lender < HostBlobErrand::most_holders; lender++)
      CHECK(errand.alias_from(lenders[lender], 40u + lender));
  CHECK(!errand.alias_from(lenders[HostBlobErrand::most_holders], 99u));
  errand.perform();
  CHECK_STATUS(errand.status(), Status::no_memory);
  CHECK_EQ(fixture.plane().aliases(), HostBlobErrand::most_holders);
  CHECK(fixture.plane().last_alias().lender == &lenders[HostBlobErrand::most_holders - 1u]);
  CHECK_EQ(fixture.plane().last_alias().lender_key, 40u + HostBlobErrand::most_holders - 1u);
  CHECK_EQ(fixture.plane().last_alias().key, blob); }

TEST(host_blob_errand_alias_from, the_first_lender_that_aliases_ends_the_search)
{ Fixture             fixture;
  RecordingContextPlane first;
  RecordingContextPlane second;
  HostBlobErrand      errand(fixture.table(), fixture.plane(), HostBlobErrand::Kind::alias, blob, 1u);
  fixture.plane().alias_as(AvHostMemory{-1, AV_MEMORY_WRITE_BACK, page});
  CHECK(errand.alias_from(first, 7u));
  CHECK(errand.alias_from(second, 8u));
  errand.perform();
  CHECK_STATUS(errand.status(), Status::ok);
  CHECK_EQ(fixture.plane().aliases(), 1u);
  CHECK(fixture.plane().last_alias().lender == &first);
  CHECK_EQ(errand.memory().size, page); }

TEST(host_blob_errand_place_through, a_created_blob_placed_through_an_executor_never_asks_the_plane)
{ Fixture             fixture;
  av::MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN);
  av::ExecutorLibrary library;
  av::ExecutorShares  shares(fixture.host(), library);
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  CHECK_STATUS(library.open_domain(uuid, 0u, 0u, 0u, 0u), Status::ok);
  av::ContextExecutor executor(fixture.host(), library, shares, 4u);
  executor.configure(av::SubApi::vulkan, uuid, av::GlContextOptions());
  const HostMemoryRequest placed(HostMemoryRequest::Kind::placed, 0u);
  HostBlobErrand      errand(fixture.table(), fixture.plane(), HostBlobErrand::Kind::create, blob, 1u);
  errand.ask(4u, placed, 2u * page, 0x7F3A00001000u, 0u);
  errand.place_through(executor);
  CHECK(errand.places());
  fixture.perform_on_worker(errand);
  CHECK_STATUS(errand.status(), Status::invalid_state);
  CHECK_EQ(ops.placements(), 0u);
  void *thread = nullptr;
  CHECK_STATUS(fixture.host().start_thread([](void *context) {
                   CHECK_STATUS(static_cast<av::ContextExecutor *>(context)->create(), Status::ok);
               },
                                           &executor, thread),
               Status::ok);
  fixture.host().join_thread(thread);
  fixture.perform_on_worker(errand);
  CHECK_STATUS(errand.status(), Status::ok);
  CHECK_EQ(ops.placements(), 1u);
  CHECK_EQ(ops.last_placement().size, 2u * page);
  CHECK_EQ(ops.last_placement().request, placed.encoded());
  CHECK_EQ(ops.last_placement().key, 0x7F3A00001000u);
  CHECK_EQ(fixture.plane().memory_allocations(), 0u);
  close_memory(errand.memory());
  CHECK_STATUS(fixture.host().start_thread([](void *context) { static_cast<av::ContextExecutor *>(context)->destroy(); },
                                           &executor, thread),
               Status::ok);
  fixture.host().join_thread(thread); }

TEST(host_blob_errand_place_through, without_an_executor_the_plane_allocates_for_the_context)
{ Fixture                 fixture;
  const HostMemoryRequest upload(HostMemoryRequest::Kind::upload, 0u);
  HostBlobErrand          errand(fixture.table(), fixture.plane(), HostBlobErrand::Kind::create, blob, 1u);
  errand.ask(4u, upload, page, 0u, 0u);
  CHECK(!errand.places());
  errand.perform();
  CHECK_STATUS(errand.status(), Status::ok);
  CHECK_EQ(fixture.plane().memory_allocations(), 1u);
  CHECK_EQ(fixture.plane().last_memory().context, 4u);
  CHECK_EQ(fixture.plane().last_memory().key, blob);
  close_memory(errand.memory()); }

TEST(host_blob_errand_work_on, the_pages_of_the_lending_named_are_mapped_and_given_back_by_the_thread_that_runs_it)
{ Fixture fixture;
  fixture.host().add_guest_ram(0x100000u, 0x10000u);
  av::GuestRamLendings lendings(fixture.host());
  const int            fd = memfd_create("lent", MFD_CLOEXEC);
  CHECK_EQ(ftruncate(fd, static_cast<off_t>(page)), 0);
  av::GuestRamLending *const lending = lendings.lend(fixture.host(), page, fd, fixture.plane(), blob);
  CHECK(lending != nullptr);
  std::uint8_t        entries[16u] = {};
  const std::uint64_t address = 0x102000u;
  const std::uint32_t length = 0x1000u;
  std::memcpy(entries, &address, sizeof address);
  std::memcpy(entries + 8u, &length, sizeof length);
  av::MockRequest    mock(entries, sizeof entries);
  av::ControlRequest request(fixture.host(), &mock);
  CHECK_STATUS(lending->plan(fixture.host(), request, 0u, 1u), Status::ok);
  HostBlobErrand lay(fixture.table(), fixture.plane(), HostBlobErrand::Kind::lay, blob, 1u);
  lay.work_on(fixture.host(), *lending);
  CHECK(lay.lending() == lending);
  fixture.perform_on_worker(lay);
  CHECK_STATUS(lay.status(), Status::ok);
  CHECK_EQ(fixture.host().overlaid_bytes(), page);
  HostBlobErrand uncover(fixture.table(), fixture.plane(), HostBlobErrand::Kind::uncover, blob, 2u);
  uncover.work_on(fixture.host(), *lending);
  fixture.perform_on_worker(uncover);
  CHECK_STATUS(uncover.status(), Status::ok);
  CHECK_EQ(fixture.host().overlaid_bytes(), 0u);
  lendings.leave(fixture.host(), *lending, fixture.plane(), blob);
  CHECK_EQ(lendings.live(), 0u); }
