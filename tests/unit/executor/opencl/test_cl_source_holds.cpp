#include "device/abi/av_executor.h"
#include "executor/host_memory_source.hpp"
#include "executor/memory_budget_rule.hpp"
#include "executor/opencl/cl_lent_record.hpp"
#include "executor/opencl/cl_source_holds.hpp"
#include "executor/source_memory.hpp"
#include "harness/executor/mock_memory_exporter.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "harness/platform/outliving_blocks.hpp"
#include "proto/resources/host_memory_request.hpp"

#include <CL/cl.h>

#include <cstdint>
#include <unistd.h>

using av::ClSourceHolds;
using av::MockMemoryExporter;
using av::SourceMemory;

namespace {

constexpr std::uint32_t domain = 1u;
constexpr std::uint64_t page = 4096u;

struct Destructor {
    cl_mem buffer = nullptr;
    void(CL_CALLBACK *notify)(cl_mem, void *) = nullptr;
    void  *user_data = nullptr;
    cl_int answer = CL_SUCCESS;
};

Destructor destructor;

cl_mem buffer_named(std::uintptr_t value) { return reinterpret_cast<cl_mem>(value * 0x10u); }

void the_driver_frees_the_buffer()
{
    if (destructor.notify == nullptr) return;
    destructor.notify(destructor.buffer, destructor.user_data);
    destructor.notify = nullptr;
}

// Guest memory the host keeps for one key, held by the test as a buffer's creator would hold it.
struct Rig {
    Rig() : platform(), exporter(), rule(), source(exporter, platform, rule), memory(nullptr)
    { destructor = Destructor{};
      exporter.teaches(&rule);
      exporter.add_type(MockMemoryExporter::host_visible | MockMemoryExporter::host_coherent, true);
      AvHostMemory exported = {-1, 0u, 0u};
      const av::HostMemoryRequest upload(av::HostMemoryRequest::Kind::upload, 0u);
      CHECK(source.allocate(domain, 1u, page, upload, exported) == av::Status::ok);
      if (exported.fd >= 0) ::close(exported.fd);
      memory = source.acquire(domain, 1u); }
    ~Rig() { the_driver_frees_the_buffer(); }
    Rig(const Rig &) = delete;
    Rig &operator=(const Rig &) = delete;

    void let_go()
    { source.release(*memory);
      source.free(domain, 1u); }

    av::MockPlatform       platform;
    MockMemoryExporter     exporter;
    av::MemoryBudgetRule   rule;
    av::HostMemorySource   source;
    SourceMemory          *memory;
};

}

extern "C" CL_API_ENTRY cl_int CL_API_CALL clSetMemObjectDestructorCallback(cl_mem memobj,
                                                                             void(CL_CALLBACK *pfn_notify)(cl_mem, void *),
                                                                             void *user_data)
{ if (destructor.answer != CL_SUCCESS) return destructor.answer;
  destructor.buffer = memobj;
  destructor.notify = pfn_notify;
  destructor.user_data = user_data;
  return CL_SUCCESS; }

TEST(cl_source_holds, a_buffer_holds_its_guest_memory_until_the_driver_frees_the_buffer)
{ Rig rig;
  ClSourceHolds holds(rig.platform);
  CHECK(rig.memory != nullptr);
  CHECK_EQ(holds.hold(buffer_named(1), *rig.memory), CL_SUCCESS);
  CHECK(destructor.buffer == buffer_named(1));
  CHECK_EQ(holds.held(), 1u);
  CHECK(holds.invariants_hold());
  rig.let_go();
  CHECK_EQ(rig.exporter.live(), 1u);
  CHECK_EQ(rig.memory->references(), 1u);
  the_driver_frees_the_buffer();
  CHECK_EQ(rig.exporter.live(), 0u);
  CHECK_EQ(rig.source.live(), 0u);
  CHECK_EQ(holds.held(), 0u);
  CHECK(holds.invariants_hold()); }

TEST(cl_source_holds, a_hold_the_driver_refuses_or_has_no_record_for_lets_the_memory_go_and_says_why)
{ Rig rig;
  ClSourceHolds holds(rig.platform);
  destructor.answer = CL_INVALID_MEM_OBJECT;
  CHECK_EQ(holds.hold(buffer_named(2), *rig.memory), CL_INVALID_MEM_OBJECT);
  CHECK_EQ(rig.memory->references(), 2u);
  CHECK_EQ(holds.held(), 0u);
  destructor.answer = CL_SUCCESS;
  rig.platform.fail_allocation_at(1u);
  ClSourceHolds starved(rig.platform);
  CHECK_EQ(starved.hold(buffer_named(3), *rig.memory), CL_OUT_OF_HOST_MEMORY);
  rig.platform.fail_allocation_at(0u);
  CHECK_EQ(rig.memory->references(), 2u);
  CHECK(destructor.notify == nullptr);
  rig.let_go();
  CHECK_EQ(rig.exporter.live(), 0u);
  CHECK(holds.invariants_hold()); }

TEST(cl_source_holds, a_buffer_the_driver_still_holds_when_its_holds_end_keeps_its_memory_and_its_late_callback_touches_nothing)
{ Rig rig;
  av::OutlivingBlocks blocks;
  {
      ClSourceHolds holds(blocks);
      CHECK_EQ(holds.hold(buffer_named(4), *rig.memory), CL_SUCCESS);
  }
  rig.let_go();
  the_driver_frees_the_buffer();
  CHECK_EQ(rig.exporter.live(), 1u);
  CHECK_EQ(rig.memory->references(), 1u);
  CHECK_EQ(static_cast<av::ClLentRecord *>(destructor.user_data)->late(), 1u); }
