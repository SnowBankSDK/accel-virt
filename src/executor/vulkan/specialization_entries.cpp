#include "executor/vulkan/specialization_entries.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint32_t few_entries = 16u;

}

SpecializationEntries::SpecializationEntries(BlockSource &blocks) : seen_(blocks, Pool::paged)
{
    AV_SCOPE("SpecializationEntries::SpecializationEntries");
}

bool SpecializationEntries::admits(const VkSpecializationInfo *info)
{
    AV_SCOPE("SpecializationEntries::admits");
    if (info == nullptr) return true;
    if ((info->mapEntryCount != 0u && info->pMapEntries == nullptr) || (info->dataSize != 0u && info->pData == nullptr))
        return false;
    for (uint32_t at = 0u; at < info->mapEntryCount; at++) {
        const VkSpecializationMapEntry &entry = info->pMapEntries[at];
        if (entry.offset >= info->dataSize || entry.size > info->dataSize - entry.offset) return false;
    }
    return unique(info->pMapEntries, info->mapEntryCount);
}

bool SpecializationEntries::unique(const VkSpecializationMapEntry *entries, uint32_t count)
{
    AV_SCOPE("SpecializationEntries::unique");
    if (count <= few_entries) {
        for (uint32_t at = 1u; at < count; at++) {
            for (uint32_t before = 0u; before < at; before++) {
                if (entries[before].constantID == entries[at].constantID) return false;
            }
        }
        return true;
    }
    bool distinct = true;
    for (uint32_t at = 0u; at < count && distinct; at++) {
        uint32_t slot = 0u;
        distinct = seen_.insert(entries[at].constantID, uint8_t{0u}, slot) == Status::ok;
    }
    seen_.clear();
    return distinct;
}

bool SpecializationEntries::invariants_hold() const
{
    AV_SCOPE("SpecializationEntries::invariants_hold");
    return seen_.count() == 0u && seen_.invariants_hold();
}

}
