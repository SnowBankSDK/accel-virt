#include "device/abi/av_executor.h"
#include "executor/executor_log.hpp"
#include "executor/host_gpu_pin.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

TEST(loader_host_apis_device, a_pinned_executor_opens_devices_only_on_the_gpu_it_is_pinned_to)
{ const char *const pinned = std::getenv("AV_TEST_HOST_GPU");
  if (pinned == nullptr) {
      std::fprintf(stderr, "AV_TEST_HOST_GPU names no GPU: nothing judged\n");
      return;
  }
  const av::HostGpuPin pin(pinned);
  av::RecordingLog     sink;
  av::ExecutorLog      log(sink);
  av::LoaderHostApis   host(log);
  host.open();
  CHECK_EQ(host.gpu_count(), 1u);
  for (std::uint32_t index = 0u; index < host.gpu_count(); index++) {
      std::uint8_t uuid[16] = {};
      host.gpu_uuid(index, uuid);
      CHECK(pin.admits(uuid));
      CHECK((host.sub_apis(index) & AV_EXECUTOR_SUB_API_D3D) != 0u);
      CHECK(host.d3d11_device(index) != nullptr);
      CHECK(host.vulkan_driver(index) != nullptr);
  }
  CHECK(host.vulkan_driver(1u) == nullptr);
  CHECK(host.d3d11_device(1u) == nullptr);
  host.close(); }
