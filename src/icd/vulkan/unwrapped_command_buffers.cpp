#include "icd/vulkan/unwrapped_command_buffers.hpp"

#include "core/trace/function_scope.hpp"
#include "icd/vulkan/handle_bits.hpp"

namespace av::icd {

UnwrappedCommandBuffers::UnwrappedCommandBuffers(vkproto::HandleTranslation &inner, const uint64_t *hosts,
                                                 uint32_t count)
    : inner_(inner), hosts_(hosts), count_(count)
{
    AV_SCOPE("UnwrappedCommandBuffers::UnwrappedCommandBuffers");
}

VkCommandBuffer UnwrappedCommandBuffers::name(uint32_t index) const
{
    AV_SCOPE("UnwrappedCommandBuffers::name");
    return HandleBits(static_cast<uintptr_t>(index) + 1u).as<VkCommandBuffer>();
}

uint64_t UnwrappedCommandBuffers::wire_for(vkproto::HandleKind kind, uint64_t handle)
{
    AV_SCOPE("UnwrappedCommandBuffers::wire_for");
    if (kind != vkproto::HandleKind::command_buffer) return inner_.wire_for(kind, handle);
    return handle != 0u && handle <= count_ ? hosts_[handle - 1u] : 0u;
}

bool UnwrappedCommandBuffers::handle_for(vkproto::HandleKind kind, uint64_t wire, uint64_t &handle) const
{
    AV_SCOPE("UnwrappedCommandBuffers::handle_for");
    return inner_.handle_for(kind, wire, handle);
}

uint64_t UnwrappedCommandBuffers::template_bytes(VkDescriptorUpdateTemplate made) const
{
    AV_SCOPE("UnwrappedCommandBuffers::template_bytes");
    return inner_.template_bytes(made);
}

}
