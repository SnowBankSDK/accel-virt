#include "executor/d3d/cpu_features.hpp"
#include "executor/d3d/row_copies.hpp"
#include "executor/shim/host_memory_types.hpp"
#include "harness/framework/test_registry.hpp"

#include <vulkan/vulkan.h>

using av::CpuFeatures;
using av::HostMemoryTypes;
using av::RowCopies;

namespace {

constexpr VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
constexpr VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
constexpr VkMemoryPropertyFlags coherent = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
constexpr VkMemoryPropertyFlags cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

class MemoryTypes {
public:
    MemoryTypes(VkMemoryPropertyFlags first, VkMemoryPropertyFlags second, VkMemoryPropertyFlags third);

    HostMemoryTypes host() const;

private:
    VkPhysicalDeviceMemoryProperties properties_;
};

MemoryTypes::MemoryTypes(VkMemoryPropertyFlags first, VkMemoryPropertyFlags second, VkMemoryPropertyFlags third)
    : properties_()
{
    properties_.memoryTypeCount = 3u;
    properties_.memoryTypes[0].propertyFlags = first;
    properties_.memoryTypes[1].propertyFlags = second;
    properties_.memoryTypes[2].propertyFlags = third;
}

HostMemoryTypes MemoryTypes::host() const { return HostMemoryTypes(properties_); }

}

TEST(row_copies, staging_memory_without_a_coherent_cached_type_is_read_with_streaming_loads_when_the_cpu_has_them)
{ RowCopies copies;
  const MemoryTypes uhd600(local | visible | coherent, local | visible | cached, local | visible | coherent);
  CHECK(!uhd600.host().snoops());
  CHECK(CpuFeatures(true).streaming_loads());
  CHECK(!CpuFeatures(false).streaming_loads());
#if defined(__x86_64__)
  CHECK(&copies.for_staging(uhd600.host(), CpuFeatures(true)) != &copies.plain());
#else
  CHECK(&copies.for_staging(uhd600.host(), CpuFeatures(true)) == &copies.plain());
#endif
  CHECK(&copies.for_staging(uhd600.host(), CpuFeatures(false)) == &copies.plain()); }

TEST(row_copies, staging_memory_with_a_coherent_cached_type_keeps_the_plain_copy_whatever_the_cpu)
{ RowCopies copies;
  const MemoryTypes radeon(local, visible | coherent, visible | coherent | cached);
  CHECK(radeon.host().snoops());
  CHECK(&copies.for_staging(radeon.host(), CpuFeatures(true)) == &copies.plain());
  CHECK(&copies.for_staging(radeon.host(), CpuFeatures(false)) == &copies.plain()); }

TEST(row_copies, staging_memory_whose_types_are_unknown_is_read_with_streaming_loads_when_the_cpu_has_them)
{ RowCopies copies;
  const VkPhysicalDeviceMemoryProperties none{};
  CHECK(!HostMemoryTypes(none).snoops());
#if defined(__x86_64__)
  CHECK(&copies.for_staging(HostMemoryTypes(none), CpuFeatures(true)) != &copies.plain());
#else
  CHECK(&copies.for_staging(HostMemoryTypes(none), CpuFeatures(true)) == &copies.plain());
#endif
  CHECK(&copies.for_staging(HostMemoryTypes(none), CpuFeatures(false)) == &copies.plain()); }
