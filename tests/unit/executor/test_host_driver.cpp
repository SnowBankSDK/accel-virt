#include "executor/host_driver.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstring>

using av::HostDriver;

TEST(host_driver, one_library_is_the_same_id_name_and_build)
{ const HostDriver vendor(VK_DRIVER_ID_NVIDIA_PROPRIETARY, "vendor", "build 2");
  const HostDriver again(VK_DRIVER_ID_NVIDIA_PROPRIETARY, "vendor", "build 2");
  CHECK(vendor.same_library(again));
  CHECK(again.same_library(vendor));
  CHECK(vendor.same_library(vendor)); }

TEST(host_driver, a_different_id_name_or_build_is_another_library)
{ const HostDriver vendor(VK_DRIVER_ID_NVIDIA_PROPRIETARY, "vendor", "build 2");
  CHECK(!vendor.same_library(HostDriver(VK_DRIVER_ID_MESA_RADV, "vendor", "build 2")));
  CHECK(!vendor.same_library(HostDriver(VK_DRIVER_ID_NVIDIA_PROPRIETARY, "vendor2", "build 2")));
  CHECK(!vendor.same_library(HostDriver(VK_DRIVER_ID_NVIDIA_PROPRIETARY, "vendor", "build 1")));
  CHECK(!vendor.same_library(HostDriver())); }

TEST(host_driver, missing_names_read_as_empty_and_an_unknown_driver_is_id_zero)
{ const HostDriver unnamed(VK_DRIVER_ID_MESA_RADV, nullptr, nullptr);
  CHECK(unnamed.same_library(HostDriver(VK_DRIVER_ID_MESA_RADV, "", "")));
  CHECK_EQ(static_cast<int>(unnamed.id()), static_cast<int>(VK_DRIVER_ID_MESA_RADV));
  CHECK_EQ(static_cast<int>(HostDriver().id()), 0);
  CHECK(HostDriver().same_library(HostDriver(static_cast<VkDriverId>(0), nullptr, nullptr))); }

TEST(host_driver, names_longer_than_vulkan_allows_are_cut_at_the_limit_and_compare_by_what_was_kept)
{ char long_name[VK_MAX_DRIVER_NAME_SIZE + 8u];
  std::memset(long_name, 'n', sizeof long_name - 1u);
  long_name[sizeof long_name - 1u] = '\0';
  char cut_name[VK_MAX_DRIVER_NAME_SIZE];
  std::memset(cut_name, 'n', sizeof cut_name - 1u);
  cut_name[sizeof cut_name - 1u] = '\0';
  CHECK(HostDriver(VK_DRIVER_ID_MESA_RADV, long_name, "b").same_library(HostDriver(VK_DRIVER_ID_MESA_RADV, cut_name, "b"))); }
