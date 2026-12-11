#include "device/threading/work_item.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::WorkItem;

TEST(work_item, runs_its_work_and_its_completion_each_when_told)
{ std::uint32_t calls = 0u;
  const WorkItem item([](void *count) { *static_cast<std::uint32_t *>(count) += 1u; },
                      [](void *count) { *static_cast<std::uint32_t *>(count) += 10u; }, &calls);
  item.run();
  CHECK_EQ(calls, 1u);
  CHECK(item.completes());
  CHECK_EQ(calls, 1u);
  item.complete();
  CHECK_EQ(calls, 11u); }

TEST(work_item, without_a_completion_it_completes_nothing)
{ std::uint32_t calls = 0u;
  const WorkItem item([](void *count) { *static_cast<std::uint32_t *>(count) += 1u; }, nullptr, &calls);
  item.run();
  CHECK(!item.completes());
  item.complete();
  CHECK_EQ(calls, 1u); }
