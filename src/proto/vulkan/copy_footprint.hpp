#ifndef AV_COPY_FOOTPRINT_HPP
#define AV_COPY_FOOTPRINT_HPP

#include "proto/generated/vulkan/vk_format_layout.h"

#include <vulkan/vulkan_core.h>

#include <stdint.h>

namespace av {

// The bytes a copy between a buffer and one aspect of an image spans in the buffer: rows of whole texel blocks
// bufferRowLength texels apart, images bufferImageHeight rows apart, one image per layer and depth slice.
class CopyFootprint {
public:
    explicit CopyFootprint(const vkproto::FormatLayout &block);

    [[nodiscard]] bool bytes(uint64_t layers, VkExtent3D extent, uint32_t row_length, uint32_t image_height,
                             uint64_t &out) const;

private:
    vkproto::FormatLayout block_;
};

}

#endif
