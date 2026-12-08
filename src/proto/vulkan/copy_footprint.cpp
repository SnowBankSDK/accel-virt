#include "proto/vulkan/copy_footprint.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

uint64_t blocks_of(uint64_t texels, uint64_t block)
{
    AV_SCOPE("blocks_of");
    return (texels + block - 1u) / block;
}

}

CopyFootprint::CopyFootprint(const vkproto::FormatLayout &block) : block_(block)
{
    AV_SCOPE("CopyFootprint::CopyFootprint");
}

bool CopyFootprint::bytes(uint64_t layers, VkExtent3D extent, uint32_t row_length, uint32_t image_height,
                          uint64_t &out) const
{
    AV_SCOPE("CopyFootprint::bytes");
    out = 0u;
    if (block_.block_bytes == 0u || block_.block_width == 0u || block_.block_height == 0u || layers == 0u ||
        extent.width == 0u || extent.height == 0u || extent.depth == 0u)
        return false;
    const uint64_t row = row_length != 0u ? row_length : extent.width;
    const uint64_t height = image_height != 0u ? image_height : extent.height;
    if (row < extent.width || height < extent.height) return false;
    const uint64_t row_stride = blocks_of(row, block_.block_width) * block_.block_bytes;
    const uint64_t last_row = blocks_of(extent.width, block_.block_width) * block_.block_bytes;
    uint64_t       slice_stride = 0u;
    uint64_t       slices = 0u;
    uint64_t       total = 0u;
    uint64_t       rows = 0u;
    if (__builtin_mul_overflow(layers, uint64_t{extent.depth}, &slices) ||
        (slices > 1u && (__builtin_mul_overflow(row_stride, blocks_of(height, block_.block_height), &slice_stride) ||
                         __builtin_mul_overflow(slices - 1u, slice_stride, &total))) ||
        __builtin_mul_overflow(blocks_of(extent.height, block_.block_height) - 1u, row_stride, &rows) ||
        __builtin_add_overflow(total, rows, &total) || __builtin_add_overflow(total, last_row, &total))
        return false;
    out = total;
    return true;
}

}
