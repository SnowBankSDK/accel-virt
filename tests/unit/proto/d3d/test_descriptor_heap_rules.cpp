#include "harness/framework/test_registry.hpp"
#include "proto/d3d/descriptor_heap_rules.hpp"

using av::DescriptorHeapRules;

TEST(descriptor_heap_rules, only_the_four_heap_types_exist)
{ CHECK(DescriptorHeapRules(0u, 1u).admits());
  CHECK(DescriptorHeapRules(3u, 1u).admits());
  CHECK(!DescriptorHeapRules(4u, 1u).admits());
  CHECK(!DescriptorHeapRules(77u, 1u).admits()); }

TEST(descriptor_heap_rules, a_heap_holds_no_more_than_the_most_descriptors)
{ CHECK(DescriptorHeapRules(0u, 0u).admits());
  CHECK(DescriptorHeapRules(0u, DescriptorHeapRules::most_descriptors).admits());
  CHECK(!DescriptorHeapRules(0u, DescriptorHeapRules::most_descriptors + 1u).admits());
  CHECK(!DescriptorHeapRules(4u, DescriptorHeapRules::most_descriptors + 1u).admits()); }
