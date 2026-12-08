#include "executor/opencl/cl_image_bytes.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint32_t default_texel_bytes = 4u;

uint32_t channel_count(cl_channel_order order)
{
    AV_SCOPE("channel_count");
    switch (order) {
    case CL_R:
    case CL_A:
    case CL_INTENSITY:
    case CL_LUMINANCE:
    case CL_DEPTH: return 1u;
    case CL_RG:
    case CL_RA:
    case CL_Rx: return 2u;
    case CL_RGB:
    case CL_RGx: return 3u;
    default: return 4u;
    }
}

uint32_t channel_bytes(cl_channel_type type)
{
    AV_SCOPE("channel_bytes");
    switch (type) {
    case CL_SNORM_INT8:
    case CL_UNORM_INT8:
    case CL_SIGNED_INT8:
    case CL_UNSIGNED_INT8: return 1u;
    case CL_SNORM_INT16:
    case CL_UNORM_INT16:
    case CL_SIGNED_INT16:
    case CL_UNSIGNED_INT16:
    case CL_HALF_FLOAT: return 2u;
    default: return 4u;
    }
}

bool packed(cl_channel_type type)
{
    AV_SCOPE("packed");
    return type == CL_UNORM_SHORT_565 || type == CL_UNORM_SHORT_555 || type == CL_UNORM_INT_101010;
}

}

ClImageBytes::ClImageBytes(const cl_image_format *format, const cl_image_desc *desc) : format_(format), desc_(desc)
{
    AV_SCOPE("ClImageBytes::ClImageBytes");
}

uint32_t ClImageBytes::texel_bytes() const
{
    AV_SCOPE("ClImageBytes::texel_bytes");
    if (format_ == nullptr) return default_texel_bytes;
    if (packed(format_->image_channel_data_type)) return format_->image_channel_data_type == CL_UNORM_INT_101010 ? 4u : 2u;
    return channel_count(format_->image_channel_order) * channel_bytes(format_->image_channel_data_type);
}

// A dimension of 0 the type uses counts as one, as the driver refuses it rather than making less.
bool ClImageBytes::extent(uint64_t &height, uint64_t &depth, uint64_t &layers) const
{
    AV_SCOPE("ClImageBytes::extent");
    const uint64_t rows = desc_->image_height != 0u ? desc_->image_height : 1u;
    const uint64_t slices = desc_->image_depth != 0u ? desc_->image_depth : 1u;
    const uint64_t array = desc_->image_array_size != 0u ? desc_->image_array_size : 1u;
    height = 1u;
    depth = 1u;
    layers = 1u;
    switch (desc_->image_type) {
    case CL_MEM_OBJECT_IMAGE1D:
    case CL_MEM_OBJECT_IMAGE1D_BUFFER: return true;
    case CL_MEM_OBJECT_IMAGE1D_ARRAY: layers = array; return true;
    case CL_MEM_OBJECT_IMAGE2D: height = rows; return true;
    case CL_MEM_OBJECT_IMAGE2D_ARRAY:
        height = rows;
        layers = array;
        return true;
    case CL_MEM_OBJECT_IMAGE3D:
        height = rows;
        depth = slices;
        return true;
    default: return false;
    }
}

uint64_t ClImageBytes::bytes() const
{
    AV_SCOPE("ClImageBytes::bytes");
    if (desc_ == nullptr || desc_->mem_object != nullptr) return 0u;
    uint64_t height = 0u, depth = 0u, layers = 0u, total = 0u;
    if (!extent(height, depth, layers) ||
        __builtin_mul_overflow(static_cast<uint64_t>(desc_->image_width), height, &total) ||
        __builtin_mul_overflow(total, depth, &total) || __builtin_mul_overflow(total, layers, &total) ||
        __builtin_mul_overflow(total, uint64_t{texel_bytes()}, &total))
        return unrepresentable;
    if (desc_->num_mip_levels > 1u && __builtin_add_overflow(total, total / 3u, &total)) return unrepresentable;
    return total;
}

}
