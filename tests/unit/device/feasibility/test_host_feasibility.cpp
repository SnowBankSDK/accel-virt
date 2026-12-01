#include "device/feasibility/host_feasibility.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/mock_host.hpp"
#include "proto/context/capset_info.hpp"

#include <cstdint>

using av::CapsetInfo;
using av::HostFeasibility;
using av::MockHost;

TEST(host_feasibility_features, a_device_with_a_hostmem_window_offers_host_visible_memory_alone)
{ MockHost host;
  host.set_hostmem_size(0x100000u);
  HostFeasibility feasibility(host);
  CHECK_EQ(feasibility.features(), CapsetInfo::feature_host_visible_memory);
  host.set_hostmem_size(0u);
  CHECK_EQ(feasibility.features(), 0u); }

TEST(host_feasibility_features, a_device_with_no_hostmem_window_offers_nothing)
{ MockHost        host;
  HostFeasibility feasibility(host);
  CHECK_EQ(feasibility.features(), 0u);
  host.set_hostmem_size(4096u);
  CHECK_EQ(feasibility.features(), CapsetInfo::feature_host_visible_memory); }
