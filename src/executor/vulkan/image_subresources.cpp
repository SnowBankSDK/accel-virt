#include "executor/vulkan/image_subresources.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

uint32_t planes_of(VkFormat format)
{
    AV_SCOPE("planes_of");
    switch (format) {
    case VK_FORMAT_G8_B8R8_2PLANE_420_UNORM:
    case VK_FORMAT_G8_B8R8_2PLANE_422_UNORM:
    case VK_FORMAT_G8_B8R8_2PLANE_444_UNORM:
    case VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16:
    case VK_FORMAT_G10X6_B10X6R10X6_2PLANE_422_UNORM_3PACK16:
    case VK_FORMAT_G10X6_B10X6R10X6_2PLANE_444_UNORM_3PACK16:
    case VK_FORMAT_G12X4_B12X4R12X4_2PLANE_420_UNORM_3PACK16:
    case VK_FORMAT_G12X4_B12X4R12X4_2PLANE_422_UNORM_3PACK16:
    case VK_FORMAT_G12X4_B12X4R12X4_2PLANE_444_UNORM_3PACK16:
    case VK_FORMAT_G16_B16R16_2PLANE_420_UNORM:
    case VK_FORMAT_G16_B16R16_2PLANE_422_UNORM:
    case VK_FORMAT_G16_B16R16_2PLANE_444_UNORM: return 2u;
    case VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM:
    case VK_FORMAT_G8_B8_R8_3PLANE_422_UNORM:
    case VK_FORMAT_G8_B8_R8_3PLANE_444_UNORM:
    case VK_FORMAT_G10X6_B10X6_R10X6_3PLANE_420_UNORM_3PACK16:
    case VK_FORMAT_G10X6_B10X6_R10X6_3PLANE_422_UNORM_3PACK16:
    case VK_FORMAT_G10X6_B10X6_R10X6_3PLANE_444_UNORM_3PACK16:
    case VK_FORMAT_G12X4_B12X4_R12X4_3PLANE_420_UNORM_3PACK16:
    case VK_FORMAT_G12X4_B12X4_R12X4_3PLANE_422_UNORM_3PACK16:
    case VK_FORMAT_G12X4_B12X4_R12X4_3PLANE_444_UNORM_3PACK16:
    case VK_FORMAT_G16_B16_R16_3PLANE_420_UNORM:
    case VK_FORMAT_G16_B16_R16_3PLANE_422_UNORM:
    case VK_FORMAT_G16_B16_R16_3PLANE_444_UNORM: return 3u;
    default: return 1u;
    }
}

uint32_t plane_of(VkImageAspectFlags aspect)
{
    AV_SCOPE("plane_of");
    switch (aspect) {
    case VK_IMAGE_ASPECT_PLANE_1_BIT: return 1u;
    case VK_IMAGE_ASPECT_PLANE_2_BIT: return 2u;
    default: return 0u;
    }
}

}

ImageSubresources::ImageSubresources(BlockSource &blocks) : images_(blocks, Pool::paged)
{
    AV_SCOPE("ImageSubresources::ImageSubresources");
}

Status ImageSubresources::take(uint64_t image, uint64_t device, const VkImageCreateInfo &create)
{
    AV_SCOPE("ImageSubresources::take");
    if (image == 0u) return Status::invalid_parameter;
    const Shape kept{device, create.mipLevels, create.arrayLayers, planes_of(create.format)};
    Shape *const known = images_.find(image);
    if (known != nullptr) {
        *known = kept;
        return Status::ok;
    }
    uint32_t slot = 0u;
    return images_.insert(image, kept, slot);
}

void ImageSubresources::forget(uint64_t image)
{
    AV_SCOPE("ImageSubresources::forget");
    static_cast<void>(images_.erase(image));
}

void ImageSubresources::forget_device(uint64_t device)
{
    AV_SCOPE("ImageSubresources::forget_device");
    images_.erase_if([device](uint64_t, Shape &shape) { return shape.device_ == device; });
}

bool ImageSubresources::admits(uint64_t image, const VkImageSubresource &subresource) const
{
    AV_SCOPE("ImageSubresources::admits");
    const Shape *const shape = images_.find(image);
    return shape != nullptr && shape->holds(subresource);
}

bool ImageSubresources::admits(const VkImageCreateInfo &create, const VkImageSubresource &subresource) const
{
    AV_SCOPE("ImageSubresources::admits");
    const Shape shape{0u, create.mipLevels, create.arrayLayers, planes_of(create.format)};
    return shape.holds(subresource);
}

bool ImageSubresources::Shape::holds(const VkImageSubresource &subresource) const
{
    AV_SCOPE("ImageSubresources::Shape::holds");
    if (subresource.mipLevel >= mips_ || subresource.arrayLayer >= layers_) return false;
    switch (subresource.aspectMask) {
    case VK_IMAGE_ASPECT_COLOR_BIT:
    case VK_IMAGE_ASPECT_DEPTH_BIT:
    case VK_IMAGE_ASPECT_STENCIL_BIT: return true;
    case VK_IMAGE_ASPECT_PLANE_0_BIT:
    case VK_IMAGE_ASPECT_PLANE_1_BIT:
    case VK_IMAGE_ASPECT_PLANE_2_BIT: return plane_of(subresource.aspectMask) < planes_;
    default: return false;
    }
}

uint32_t ImageSubresources::count() const
{
    AV_SCOPE("ImageSubresources::count");
    return images_.count();
}

bool ImageSubresources::invariants_hold() const
{
    AV_SCOPE("ImageSubresources::invariants_hold");
    return images_.invariants_hold();
}

}
