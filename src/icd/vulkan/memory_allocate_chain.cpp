#include "icd/vulkan/memory_allocate_chain.hpp"

#include "core/trace/function_scope.hpp"
#include "icd/vulkan/memory_win32_handle_record.hpp"
#include "icd/vulkan/win32_handle_kind.hpp"
#include "proto/wire/foreign_enum.hpp"

namespace av::icd {

MemoryAllocateChain::MemoryAllocateChain()
    : info_{}, export_{}, dedicated_{}, flags_{}, priority_{}, last_(nullptr), exports_(false)
{
    AV_SCOPE("MemoryAllocateChain::MemoryAllocateChain");
}

Status MemoryAllocateChain::take(const VkMemoryAllocateInfo &info, const Win32HandleKind &kind, VkFlags share_type)
{
    AV_SCOPE("MemoryAllocateChain::take");
    clear();
    info_ = info;
    info_.pNext = nullptr;
    uint32_t        read = 0u;
    VkStructureType seen[carried_kinds] = {};
    for (const auto *node = static_cast<const VkBaseInStructure *>(info.pNext); node != nullptr;
         node = node->pNext) {
        const VkStructureType type = static_cast<VkStructureType>(foreign_enum(node->sType));
        for (uint32_t earlier = 0u; earlier < read; earlier++)
            if (seen[earlier] == type) return refusal(Status::malformed);
        const Status carried = carry(node, type, kind, share_type);
        if (carried != Status::ok) return refusal(carried);
        seen[read++] = type;
    }
    return Status::ok;
}

// Every node the reported extensions and versions let an allocation carry is taken: the export is answered with the
// host's own handle type, the Win32 export names nothing the host needs, and an opaque capture address can only be 0,
// since the host hides capture replay; the rest go to the host as they are.
Status MemoryAllocateChain::carry(const VkBaseInStructure *node, VkStructureType type, const Win32HandleKind &kind,
                                  VkFlags share_type)
{
    AV_SCOPE("MemoryAllocateChain::carry");
    switch (type) {
    case VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO:
        if (!kind.answers(reinterpret_cast<const VkExportMemoryAllocateInfo *>(node)->handleTypes))
            return Status::not_supported;
        export_.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
        export_.handleTypes = share_type;
        link(&export_);
        exports_ = true;
        return Status::ok;
    case VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO:
        dedicated_ = *reinterpret_cast<const VkMemoryDedicatedAllocateInfo *>(node);
        link(&dedicated_);
        return Status::ok;
    case VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO:
        flags_ = *reinterpret_cast<const VkMemoryAllocateFlagsInfo *>(node);
        link(&flags_);
        return Status::ok;
    case VK_STRUCTURE_TYPE_MEMORY_PRIORITY_ALLOCATE_INFO_EXT:
        priority_ = *reinterpret_cast<const VkMemoryPriorityAllocateInfoEXT *>(node);
        if (!(priority_.priority >= 0.0f && priority_.priority <= 1.0f)) return Status::malformed;
        link(&priority_);
        return Status::ok;
    case VK_STRUCTURE_TYPE_MEMORY_OPAQUE_CAPTURE_ADDRESS_ALLOCATE_INFO:
        return reinterpret_cast<const VkMemoryOpaqueCaptureAddressAllocateInfo *>(node)->opaqueCaptureAddress == 0u
                   ? Status::ok
                   : Status::malformed;
    default: return type == export_memory_win32_handle_info ? Status::ok : Status::not_supported;
    }
}

void MemoryAllocateChain::clear()
{
    AV_SCOPE("MemoryAllocateChain::clear");
    info_ = VkMemoryAllocateInfo{};
    export_ = VkExportMemoryAllocateInfo{};
    dedicated_ = VkMemoryDedicatedAllocateInfo{};
    flags_ = VkMemoryAllocateFlagsInfo{};
    priority_ = VkMemoryPriorityAllocateInfoEXT{};
    last_ = nullptr;
    exports_ = false;
}

Status MemoryAllocateChain::refusal(Status why)
{
    AV_SCOPE("MemoryAllocateChain::refusal");
    clear();
    return why;
}

void MemoryAllocateChain::link(void *node)
{
    AV_SCOPE("MemoryAllocateChain::link");
    auto *const added = static_cast<VkBaseOutStructure *>(node);
    added->pNext = nullptr;
    if (last_ == nullptr)
        info_.pNext = added;
    else
        last_->pNext = added;
    last_ = added;
}

const VkMemoryAllocateInfo *MemoryAllocateChain::forwarded() const
{
    AV_SCOPE("MemoryAllocateChain::forwarded");
    return &info_;
}

bool MemoryAllocateChain::exports() const
{
    AV_SCOPE("MemoryAllocateChain::exports");
    return exports_;
}

bool MemoryAllocateChain::invariants_hold() const
{
    AV_SCOPE("MemoryAllocateChain::invariants_hold");
    uint32_t nodes = 0u;
    for (const auto *node = static_cast<const VkBaseInStructure *>(info_.pNext); node != nullptr;
         node = node->pNext) {
        if (nodes == carried_kinds) return false;
        nodes++;
        const bool own = node == reinterpret_cast<const VkBaseInStructure *>(&export_) ||
                         node == reinterpret_cast<const VkBaseInStructure *>(&dedicated_) ||
                         node == reinterpret_cast<const VkBaseInStructure *>(&flags_) ||
                         node == reinterpret_cast<const VkBaseInStructure *>(&priority_);
        if (!own) return false;
    }
    return true;
}

}
