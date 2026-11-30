#ifndef AV_ICD_UNWRAPPED_COMMAND_BUFFERS_HPP
#define AV_ICD_UNWRAPPED_COMMAND_BUFFERS_HPP

#include "proto/generated/vulkan/vk_handle_translation.h"

#include <stdint.h>

#include <vulkan/vulkan_core.h>

namespace av::icd {

// Host command buffers this driver never wrapped cross the wire as the host's
// own handles. A 64-bit host handle does not fit a 32-bit guest pointer, so
// each one is named by its ordinal and translated here.
class UnwrappedCommandBuffers final : public vkproto::HandleTranslation {
public:
    UnwrappedCommandBuffers(vkproto::HandleTranslation &inner, const uint64_t *hosts, uint32_t count);
    UnwrappedCommandBuffers(const UnwrappedCommandBuffers &) = delete;
    UnwrappedCommandBuffers &operator=(const UnwrappedCommandBuffers &) = delete;

    VkCommandBuffer name(uint32_t index) const;

    [[nodiscard]] uint64_t wire_for(vkproto::HandleKind kind, uint64_t handle) override;
    [[nodiscard]] bool     handle_for(vkproto::HandleKind kind, uint64_t wire, uint64_t &handle) const override;
    [[nodiscard]] uint64_t template_bytes(VkDescriptorUpdateTemplate made) const override;

private:
    vkproto::HandleTranslation &inner_;
    const uint64_t             *hosts_;
    uint32_t                    count_;
};

}

#endif
