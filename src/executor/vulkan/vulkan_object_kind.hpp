#ifndef AV_VULKAN_OBJECT_KIND_HPP
#define AV_VULKAN_OBJECT_KIND_HPP

#include <stdint.h>

namespace av {

// Each dispatchable kind has its own value, a secondary command buffer one apart from a primary, as do images kept
// for binding and update templates; every other handle kind k is held as plain + k, so a handle is only ever found as
// the kind it was made as.
enum class VulkanObjectKind : uint8_t {
    instance,
    physical_device,
    device,
    queue,
    command_buffer,
    secondary_command_buffer,
    external_image,
    descriptor_template,
    plain
};

}

#endif
