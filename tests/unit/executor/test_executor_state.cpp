#include "harness/executor/generous_budget.hpp"
#include "core/trace/state_reporter.hpp"
#include "core/trace/state_writer.hpp"
#include "device/abi/av_executor.h"
#include "executor/context_session.hpp"
#include "executor/executor_root.hpp"
#include "harness/executor/executor_root_probe.hpp"
#include "harness/executor/root_under_test.hpp"
#include "harness/executor/mock_host_apis.hpp"
#include "harness/executor/mock_session_backend.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

using av::ContextSession;
using av::ExecutorRoot;
using av::RootUnderTest;
using av::MockHostApis;
using av::StateWriter;
using av::Status;

namespace {

constexpr std::uint8_t intel[16] = {0x86, 0x80, 0xa6, 0x46, 0x0c, 0, 0, 0, 0, 0x02, 0, 0, 0, 0, 0, 0};
constexpr std::uint8_t nvidia[16] = {0x7b, 0x7a, 0xd2, 0xc5, 0x42, 0x19, 0x8c, 0x80,
                                     0xc4, 0xfd, 0xa6, 0x4b, 0x87, 0x75, 0xae, 0xdb};

}

TEST(executor_root_report, names_each_gpu_and_each_live_session)
{ MockHostApis apis;
  apis.add_gpu(intel, AV_EXECUTOR_SUB_API_VULKAN | AV_EXECUTOR_SUB_API_OPENCL);
  apis.add_gpu(nvidia, AV_EXECUTOR_SUB_API_VULKAN);
  RootUnderTest held;
  ExecutorRoot &root = *held;
  CHECK_STATUS(root.initialize(apis), Status::ok);
  ContextSession *const on_intel = held.open(AV_EXECUTOR_SUB_API_VULKAN, intel);
  ContextSession *const on_nvidia = held.open(AV_EXECUTOR_SUB_API_VULKAN, nvidia);
  CHECK(on_intel != nullptr);
  CHECK(on_nvidia != nullptr);
  root.close(on_intel);
  av::ExecutorRootProbe(root).settle();
  char bytes[2048];
  StateWriter writer(bytes, sizeof bytes);
  av::StateReporter &reporter = root;
  reporter.report(writer);
  const char *const expected =
      "executor/0 sessions=512 live=1 gpus=2 overflowed=false host_ram_cap_bytes=18446744073709551615 "
      "host_ram_used_bytes=0 host_ram_refusals=0 host_ram_floor_bytes=0 host_ram_tight_refusals=0 "
      "host_ram_credit_bytes=0 host_ram_reserved_bytes=0 host_ram_admissible_bytes=18446744073709551615 "
      "host_ram_unseen_bytes=0 host_ram_counted_available_bytes=18446744073709551615 host_ram_video_bytes=0 "
      "host_ram_passing_bytes=0\n"
      "executor/0/gpu/0 uuid=8680A6460C0000000002000000000000 sub_apis=0x0000000000000005\n"
      "executor/0/gpu/1 uuid=7B7AD2C542198C80C4FDA64B8775AEDB sub_apis=0x0000000000000001\n"
      "executor/0/domain/1 gpu=0\n"
      "executor/0/domain/2 gpu=1\n"
      "executor/0/session/1 api=vulkan gpu=1 domain=2 wedged=false closing=false\n"
      "executor/0/gpu_shares/0 vram_cap_bytes=18446744073709551615 vram_used_bytes=2097152 "
      "vram_reserved_bytes=2097152 vram_admissible_bytes=18446744073707454463 vram_refusals=0 "
      "vram_driver_budget_bytes=0 vram_driver_usage_bytes=0 vram_paged_bytes=0 vram_spilled_bytes=0\n"
      "executor/0/gpu_shares/0/shares/0 busy=false live=0";
  CHECK(std::strncmp(writer.dump(), expected, std::strlen(expected)) == 0);
  CHECK(std::strstr(writer.dump(), "executor/0/gpu_shares/1/shares/0 busy=false live=0") != nullptr);
  CHECK(root.invariants_hold());
  root.close(on_nvidia);
  av::ExecutorRootProbe(root).settle();
  StateWriter after(bytes, sizeof bytes);
  root.report(after);
  CHECK(std::strstr(after.dump(), "session/") == nullptr);
  CHECK(std::strstr(after.dump(), "live=0") != nullptr); }

TEST(executor_root_report, says_the_vms_host_ram_budget_what_is_in_use_and_how_often_it_refused)
{ MockHostApis apis;
  apis.add_gpu(intel, AV_EXECUTOR_SUB_API_VULKAN);
  RootUnderTest held;
  ExecutorRoot &root = *held;
  CHECK_STATUS(root.initialize(apis), Status::ok);
  const std::uint32_t domain = root.open_domain(intel, 0u, 1000u, 0u, 0u);
  CHECK(apis.host_ram().take(600u));
  CHECK(!apis.host_ram().take(600u));
  char bytes[2048];
  StateWriter writer(bytes, sizeof bytes);
  root.report(writer);
  CHECK(std::strstr(writer.dump(), "host_ram_cap_bytes=1000 host_ram_used_bytes=600 host_ram_refusals=1 host_ram_floor_bytes=0 host_ram_tight_refusals=0") != nullptr);
  root.close_domain(domain); }

TEST(executor_root_report, names_the_api_of_every_kind_of_session)
{ MockHostApis apis;
  apis.add_gpu(intel, AV_EXECUTOR_SUB_API_VULKAN | AV_EXECUTOR_SUB_API_OPENCL | AV_EXECUTOR_SUB_API_OPENGL);
  RootUnderTest held;
  ExecutorRoot &root = *held;
  CHECK_STATUS(root.initialize(apis), Status::ok);
  av::ExecutorRootProbe probe(root);
  av::MockSessionBackend backends[3];
  std::uint8_t           blocks[3][256];
  const std::uint32_t    apis_in_slot[3] = {AV_EXECUTOR_SUB_API_OPENCL, AV_EXECUTOR_SUB_API_OPENGL, 16u};
  for (std::uint32_t slot = 0u; slot < 3u; slot++) {
    CHECK_STATUS(probe.session_at(slot).initialize(backends[slot], blocks[slot], sizeof blocks[slot]), Status::ok);
    probe.remember(slot, apis_in_slot[slot], 0u);
  }
  char bytes[2048];
  StateWriter writer(bytes, sizeof bytes);
  root.report(writer);
  CHECK(std::strstr(writer.dump(), "\nexecutor/0/session/0 api=opencl gpu=0 domain=0 wedged=false closing=false\n"
                                   "executor/0/session/1 api=opengl gpu=0 domain=0 wedged=false closing=false\n"
                                   "executor/0/session/2 api=unknown gpu=0 domain=0 wedged=false closing=false") != nullptr);
  for (std::uint32_t slot = 0u; slot < 3u; slot++) { static_cast<void>(probe.session_at(slot).release(av::GenerousBudget().budget())); probe.session_at(slot).vacate(); } }

TEST(executor_root_report, a_gpu_s_device_reports_its_exportable_images)
{ MockHostApis apis;
  apis.add_gpu(intel, AV_EXECUTOR_SUB_API_VULKAN);
  apis.give_d3d11(0u);
  RootUnderTest held;
  ExecutorRoot &root = *held;
  CHECK_STATUS(root.initialize(apis), Status::ok);
  char bytes[2048];
  StateWriter writer(bytes, sizeof bytes);
  root.report(writer);
  CHECK(std::strstr(writer.dump(), "executor/0/gpu_shares/0/shares/0 busy=false live=0") != nullptr);
  CHECK(std::strstr(writer.dump(), "executor/0/gpu_shares/0/exportable_images/0 live=0 retired=0") != nullptr); }

TEST(executor_root_report, a_root_that_never_asked_has_nothing_but_its_line)
{ RootUnderTest held;
  ExecutorRoot &root = *held;
  char bytes[256];
  StateWriter writer(bytes, sizeof bytes);
  root.report(writer);
  CHECK(std::strcmp(writer.dump(), "executor/0 sessions=512 live=0 gpus=0 overflowed=false") == 0); }
