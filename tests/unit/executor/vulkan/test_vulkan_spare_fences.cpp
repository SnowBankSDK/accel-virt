#include "executor/vulkan/vulkan_spare_fences.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::VulkanSpareFences;

namespace {

constexpr std::uint64_t first_device = 0x10u;
constexpr std::uint64_t second_device = 0x20u;

}

TEST(vulkan_spare_fences, a_kept_fence_is_taken_once_and_only_by_the_device_that_gave_it)
{ VulkanSpareFences spares;
  CHECK(spares.keep(first_device, 0x100u));
  CHECK(spares.keep(second_device, 0x200u));
  CHECK(spares.keep(first_device, 0x101u));
  CHECK_EQ(spares.count(), 3u);
  CHECK(spares.invariants_hold());
  CHECK_EQ(spares.take(second_device), 0x200u);
  CHECK_EQ(spares.take(second_device), 0u);
  CHECK_EQ(spares.take(first_device), 0x101u);
  CHECK_EQ(spares.take(first_device), 0x100u);
  CHECK_EQ(spares.take(first_device), 0u);
  CHECK_EQ(spares.count(), 0u);
  CHECK(spares.invariants_hold()); }

TEST(vulkan_spare_fences, nothing_is_kept_for_no_device_or_of_no_fence)
{ VulkanSpareFences spares;
  CHECK(!spares.keep(0u, 0x100u));
  CHECK(!spares.keep(first_device, 0u));
  CHECK_EQ(spares.count(), 0u);
  CHECK_EQ(spares.take(first_device), 0u);
  CHECK(spares.invariants_hold()); }

TEST(vulkan_spare_fences, one_device_keeps_sixteen_and_all_devices_sixty_four)
{ VulkanSpareFences spares;
  for (std::uint64_t fence = 1u; fence <= VulkanSpareFences::most_of_a_device; fence++)
      CHECK(spares.keep(first_device, fence));
  CHECK(!spares.keep(first_device, 0x99u));
  CHECK(spares.invariants_hold());
  for (std::uint64_t device = 2u; device <= 4u; device++)
      for (std::uint64_t fence = 1u; fence <= VulkanSpareFences::most_of_a_device; fence++)
          CHECK(spares.keep(device << 8u, fence));
  CHECK_EQ(spares.count(), VulkanSpareFences::most);
  CHECK(!spares.keep(second_device, 0x1u));
  CHECK(spares.invariants_hold());
  CHECK_EQ(spares.take(first_device), static_cast<std::uint64_t>(VulkanSpareFences::most_of_a_device));
  CHECK(spares.keep(second_device, 0x1u));
  CHECK(spares.invariants_hold()); }
