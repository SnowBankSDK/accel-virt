#include "executor/memory_budget_rule.hpp"
#include "harness/executor/gpu_memory_tables.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::GpuMemoryTables;
using av::LeaseRecord;
using av::MemoryBudgetRule;

namespace {

constexpr MemoryBudgetRule::Pool system_pool = MemoryBudgetRule::Pool::system;
constexpr MemoryBudgetRule::Pool video_pool = MemoryBudgetRule::Pool::video;
constexpr LeaseRecord::Kind V = LeaseRecord::Kind::device;
constexpr LeaseRecord::Kind H = LeaseRecord::Kind::host;

struct Expected {
    LeaseRecord::Kind system;
    LeaseRecord::Kind video;
};

void check_table(const VkPhysicalDeviceMemoryProperties &table, const Expected *expected, std::uint32_t types)
{
    MemoryBudgetRule rule;
    rule.learn(table);
    CHECK_EQ(table.memoryTypeCount, types);
    for (std::uint32_t type = 0u; type < types; type++) {
        CHECK(rule.budget(type, system_pool) == expected[type].system);
        CHECK(rule.budget(type, video_pool) == expected[type].video);
        const std::uint32_t heap = table.memoryTypes[type].heapIndex;
        CHECK(rule.heap_budget(heap, system_pool) == expected[type].system);
        CHECK(rule.heap_budget(heap, video_pool) == expected[type].video);
    }
}

}

TEST(memory_budget_rule, on_lavapipe_memory_for_system_memory_is_host_memory_and_memory_for_video_memory_is_video_memory)
{
    const Expected expected[1] = {{H, V}};
    check_table(GpuMemoryTables::lavapipe(), expected, 1u);
}

TEST(memory_budget_rule, on_a_gpu_with_one_heap_every_type_follows_what_the_memory_is_for)
{
    const Expected expected[4] = {{H, V}, {H, V}, {H, V}, {H, V}};
    check_table(GpuMemoryTables::one_heap_four_types(), expected, 4u);
}

TEST(memory_budget_rule, on_an_integrated_gpu_with_a_system_heap_the_heap_of_the_type_decides)
{
    const Expected expected[6] = {{V, V}, {V, V}, {H, H}, {V, V}, {V, V}, {H, H}};
    check_table(GpuMemoryTables::integrated_with_system_heap(), expected, 6u);
}

TEST(memory_budget_rule, on_a_discrete_gpu_the_heap_of_the_type_decides_and_mapped_video_memory_is_video_memory)
{
    const Expected small_window[4] = {{V, V}, {H, H}, {H, H}, {V, V}};
    check_table(GpuMemoryTables::discrete(), small_window, 4u);
    const Expected resizable_bar[4] = {{V, V}, {H, H}, {H, H}, {V, V}};
    check_table(GpuMemoryTables::discrete_resizable_bar(), resizable_bar, 4u);
}

TEST(memory_budget_rule, a_type_or_a_heap_past_the_gpu_s_own_is_host_memory)
{
    MemoryBudgetRule rule;
    rule.learn(GpuMemoryTables::lavapipe());
    CHECK(rule.knows(0u));
    CHECK(!rule.knows(1u));
    CHECK(!rule.knows(UINT32_MAX));
    CHECK(rule.budget(1u, video_pool) == H);
    CHECK(rule.heap_budget(1u, video_pool) == H);
    MemoryBudgetRule unlearned;
    CHECK(!unlearned.knows(0u));
    CHECK(unlearned.budget(0u, video_pool) == H);
    CHECK(unlearned.heap_budget(0u, video_pool) == H);
}

TEST(memory_budget_rule, video_bytes_is_the_sum_of_the_device_local_heaps)
{
    MemoryBudgetRule rule;
    CHECK_EQ(rule.video_bytes(), 0u);
    rule.learn(GpuMemoryTables::discrete());
    CHECK_EQ(rule.video_bytes(), (std::uint64_t{8} << 30u) + (std::uint64_t{1} << 28u));
    rule.learn(GpuMemoryTables::integrated_with_system_heap());
    CHECK_EQ(rule.video_bytes(), std::uint64_t{44} << 30u);
}
