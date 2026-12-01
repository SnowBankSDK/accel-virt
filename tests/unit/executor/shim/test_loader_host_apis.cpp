#include "executor/executor_log.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"

#include <cstdint>

TEST(loader_host_apis, a_pin_that_names_no_gpu_opens_no_device_on_any_gpu)
{ av::RecordingLog   sink;
  av::ExecutorLog    log(sink);
  av::LoaderHostApis host(log, "not-a-gpu");
  host.open();
  CHECK_EQ(host.gpu_count(), 0u);
  CHECK(host.d3d11_device(0u) == nullptr);
  CHECK(host.d3d12_device(0u) == nullptr);
  CHECK(host.d3d9_device(0u) == nullptr);
  CHECK(host.gl_display(0u) == nullptr);
  CHECK(host.opencl_device(0u) == nullptr);
  CHECK(host.memory_source(0u) == nullptr);
  host.close(); }
