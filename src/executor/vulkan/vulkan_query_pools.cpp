#include "executor/vulkan/vulkan_query_pools.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint64_t narrow_value = 4u;
constexpr uint64_t wide_value = 8u;
constexpr uint32_t stream_values = 2u;

uint32_t values_per_query(const VkQueryPoolCreateInfo &create)
{
    AV_SCOPE("values_per_query");
    switch (create.queryType) {
    case VK_QUERY_TYPE_PIPELINE_STATISTICS: return static_cast<uint32_t>(__builtin_popcount(create.pipelineStatistics));
    case VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT: return stream_values;
    case VK_QUERY_TYPE_OCCLUSION:
    case VK_QUERY_TYPE_TIMESTAMP:
    case VK_QUERY_TYPE_PRIMITIVES_GENERATED_EXT:
    case VK_QUERY_TYPE_MESH_PRIMITIVES_GENERATED_EXT:
    case VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR:
    case VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR:
    case VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE_KHR:
    case VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_BOTTOM_LEVEL_POINTERS_KHR: return 1u;
    default: return 0u;
    }
}

}

VulkanQueryPools::VulkanQueryPools(BlockSource &blocks) : pools_(blocks, Pool::paged)
{
    AV_SCOPE("VulkanQueryPools::VulkanQueryPools");
}

Status VulkanQueryPools::take(uint64_t pool, uint64_t device, const VkQueryPoolCreateInfo &create)
{
    AV_SCOPE("VulkanQueryPools::take");
    if (pool == 0u) return Status::invalid_parameter;
    const Queries kept{device, create.queryCount, values_per_query(create), create.queryType};
    Queries *const known = pools_.find(pool);
    if (known != nullptr) {
        *known = kept;
        return Status::ok;
    }
    uint32_t slot = 0u;
    return pools_.insert(pool, kept, slot);
}

void VulkanQueryPools::forget(uint64_t pool)
{
    AV_SCOPE("VulkanQueryPools::forget");
    static_cast<void>(pools_.erase(pool));
}

void VulkanQueryPools::forget_device(uint64_t device)
{
    AV_SCOPE("VulkanQueryPools::forget_device");
    pools_.erase_if([device](uint64_t, Queries &queries) { return queries.device_ == device; });
}

const VulkanQueryPools::Queries *VulkanQueryPools::covering(uint64_t pool, uint32_t first, uint32_t count) const
{
    AV_SCOPE("VulkanQueryPools::covering");
    const Queries *const known = pools_.find(pool);
    if (known == nullptr || first >= known->queries_ || uint64_t{first} + count > known->queries_) return nullptr;
    return known;
}

bool VulkanQueryPools::covers(uint64_t pool, uint32_t first, uint32_t count) const
{
    AV_SCOPE("VulkanQueryPools::covers");
    return covering(pool, first, count) != nullptr;
}

// Inside a multiview render pass a query takes one slot per view, so the slots from query on must hold every view.
// Drivers pick how to begin a query by its pool's type and have no way to begin a timestamp or a size query.
bool VulkanQueryPools::begins(uint64_t pool, uint32_t query, uint32_t views) const
{
    AV_SCOPE("VulkanQueryPools::begins");
    const Queries *const known = covering(pool, query, views);
    if (known == nullptr) return false;
    switch (known->type_) {
    case VK_QUERY_TYPE_OCCLUSION:
    case VK_QUERY_TYPE_PIPELINE_STATISTICS:
    case VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT:
    case VK_QUERY_TYPE_PRIMITIVES_GENERATED_EXT:
    case VK_QUERY_TYPE_MESH_PRIMITIVES_GENERATED_EXT: return true;
    default: return false;
    }
}

bool VulkanQueryPools::stamps(uint64_t pool, uint32_t query, uint32_t views) const
{
    AV_SCOPE("VulkanQueryPools::stamps");
    const Queries *const known = covering(pool, query, views);
    return known != nullptr && known->type_ == VK_QUERY_TYPE_TIMESTAMP;
}

bool VulkanQueryPools::describes(uint64_t pool, uint32_t first, uint32_t count, VkQueryType type) const
{
    AV_SCOPE("VulkanQueryPools::describes");
    const Queries *const known = covering(pool, first, count);
    if (known == nullptr || known->type_ != type) return false;
    switch (type) {
    case VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR:
    case VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR:
    case VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE_KHR:
    case VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_BOTTOM_LEVEL_POINTERS_KHR: return true;
    default: return false;
    }
}

bool VulkanQueryPools::results_fit(uint64_t pool, uint32_t first, uint32_t count, uint64_t bytes, uint64_t stride,
                                   VkQueryResultFlags flags) const
{
    AV_SCOPE("VulkanQueryPools::results_fit");
    const Queries *const known = pools_.find(pool);
    if (known == nullptr || known->values_ == 0u || bytes == 0u || !covers(pool, first, count) ||
        (flags & VK_QUERY_RESULT_WITH_STATUS_BIT_KHR) != 0u)
        return false;
    const bool     available = (flags & VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) != 0u;
    const uint64_t value = (flags & VK_QUERY_RESULT_64_BIT) != 0u ? wide_value : narrow_value;
    const uint64_t one = (uint64_t{known->values_} + (available ? 1u : 0u)) * value;
    if (count == 0u) return true;
    if (count > 1u && (stride == 0u || stride % value != 0u || (available && stride < one))) return false;
    uint64_t last = 0u;
    if (__builtin_mul_overflow(uint64_t{count} - 1u, stride, &last) || __builtin_add_overflow(last, one, &last)) return false;
    return last <= bytes;
}

uint32_t VulkanQueryPools::count() const
{
    AV_SCOPE("VulkanQueryPools::count");
    return pools_.count();
}

bool VulkanQueryPools::invariants_hold() const
{
    AV_SCOPE("VulkanQueryPools::invariants_hold");
    return pools_.invariants_hold();
}

}
