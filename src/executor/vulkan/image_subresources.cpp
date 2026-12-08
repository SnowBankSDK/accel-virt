#include "executor/vulkan/image_subresources.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/vulkan/copy_footprint.hpp"

namespace av {

namespace {

constexpr VkImageAspectFlags depth_stencil = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
constexpr VkImageCreateFlags flat_views =
    VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT | VK_IMAGE_CREATE_2D_VIEW_COMPATIBLE_BIT_EXT;
constexpr VkImageAspectFlagBits sized_aspects[] = {VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_DEPTH_BIT,
                                                   VK_IMAGE_ASPECT_STENCIL_BIT};

// A multi-planar format: how many planes, the bytes of one component, and how much the second and third planes are
// subsampled across and down.
struct Planar {
    uint32_t planes_;
    uint32_t sample_bytes_;
    uint32_t wide_;
    uint32_t tall_;
};

bool planar_of(VkFormat format, Planar &out)
{
    AV_SCOPE("planar_of");
    switch (format) {
    case VK_FORMAT_G8_B8R8_2PLANE_420_UNORM: out = {2u, 1u, 2u, 2u}; return true;
    case VK_FORMAT_G8_B8R8_2PLANE_422_UNORM: out = {2u, 1u, 2u, 1u}; return true;
    case VK_FORMAT_G8_B8R8_2PLANE_444_UNORM: out = {2u, 1u, 1u, 1u}; return true;
    case VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16:
    case VK_FORMAT_G12X4_B12X4R12X4_2PLANE_420_UNORM_3PACK16:
    case VK_FORMAT_G16_B16R16_2PLANE_420_UNORM: out = {2u, 2u, 2u, 2u}; return true;
    case VK_FORMAT_G10X6_B10X6R10X6_2PLANE_422_UNORM_3PACK16:
    case VK_FORMAT_G12X4_B12X4R12X4_2PLANE_422_UNORM_3PACK16:
    case VK_FORMAT_G16_B16R16_2PLANE_422_UNORM: out = {2u, 2u, 2u, 1u}; return true;
    case VK_FORMAT_G10X6_B10X6R10X6_2PLANE_444_UNORM_3PACK16:
    case VK_FORMAT_G12X4_B12X4R12X4_2PLANE_444_UNORM_3PACK16:
    case VK_FORMAT_G16_B16R16_2PLANE_444_UNORM: out = {2u, 2u, 1u, 1u}; return true;
    case VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM: out = {3u, 1u, 2u, 2u}; return true;
    case VK_FORMAT_G8_B8_R8_3PLANE_422_UNORM: out = {3u, 1u, 2u, 1u}; return true;
    case VK_FORMAT_G8_B8_R8_3PLANE_444_UNORM: out = {3u, 1u, 1u, 1u}; return true;
    case VK_FORMAT_G10X6_B10X6_R10X6_3PLANE_420_UNORM_3PACK16:
    case VK_FORMAT_G12X4_B12X4_R12X4_3PLANE_420_UNORM_3PACK16:
    case VK_FORMAT_G16_B16_R16_3PLANE_420_UNORM: out = {3u, 2u, 2u, 2u}; return true;
    case VK_FORMAT_G10X6_B10X6_R10X6_3PLANE_422_UNORM_3PACK16:
    case VK_FORMAT_G12X4_B12X4_R12X4_3PLANE_422_UNORM_3PACK16:
    case VK_FORMAT_G16_B16_R16_3PLANE_422_UNORM: out = {3u, 2u, 2u, 1u}; return true;
    case VK_FORMAT_G10X6_B10X6_R10X6_3PLANE_444_UNORM_3PACK16:
    case VK_FORMAT_G12X4_B12X4_R12X4_3PLANE_444_UNORM_3PACK16:
    case VK_FORMAT_G16_B16_R16_3PLANE_444_UNORM: out = {3u, 2u, 1u, 1u}; return true;
    default: return false;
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

uint32_t mip_size(uint32_t size, uint32_t mip)
{
    AV_SCOPE("mip_size");
    const uint32_t shrunk = mip < 32u ? size >> mip : 0u;
    return shrunk != 0u ? shrunk : 1u;
}

uint32_t blocks_of(uint32_t texels, uint32_t block)
{
    AV_SCOPE("blocks_of");
    return static_cast<uint32_t>((uint64_t{texels} + block - 1u) / block);
}

// Drivers address a region in whole texel blocks: the first is the block holding the offset, and the extent rounds up.
bool elements_fit(int32_t offset, uint64_t elements, uint32_t size, uint32_t block)
{
    AV_SCOPE("elements_fit");
    if (offset < 0 || elements == 0u) return false;
    const uint64_t first = static_cast<uint64_t>(offset) / block;
    const uint64_t limit = blocks_of(size, block);
    return first <= limit && elements <= limit - first;
}

bool corner_fits(int32_t corner, uint32_t size)
{
    AV_SCOPE("corner_fits");
    return corner >= 0 && static_cast<uint32_t>(corner) <= size;
}

bool single(VkImageAspectFlags aspects)
{
    AV_SCOPE("single");
    return aspects != 0u && (aspects & (aspects - 1u)) == 0u;
}

uint32_t counted(uint32_t count, uint32_t remaining)
{
    AV_SCOPE("counted");
    return count == VK_REMAINING_ARRAY_LAYERS ? remaining : count;
}

const VkImageViewSlicedCreateInfoEXT *slices_chained(const void *next)
{
    AV_SCOPE("slices_chained");
    for (const auto *link = static_cast<const VkBaseInStructure *>(next); link != nullptr; link = link->pNext)
        if (link->sType == VK_STRUCTURE_TYPE_IMAGE_VIEW_SLICED_CREATE_INFO_EXT)
            return reinterpret_cast<const VkImageViewSlicedCreateInfoEXT *>(link);
    return nullptr;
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
    Shape kept = {};
    kept.take(device, create);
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
    Shape shape = {};
    shape.take(0u, create);
    return shape.holds(subresource);
}

bool ImageSubresources::admits(uint64_t image, const VkImageSubresourceRange &range) const
{
    AV_SCOPE("ImageSubresources::admits");
    const Shape *const shape = images_.find(image);
    return shape != nullptr && shape->holds(range);
}

bool ImageSubresources::views(const VkImageViewCreateInfo &create) const
{
    AV_SCOPE("ImageSubresources::views");
    const Shape *const shape = images_.find(reinterpret_cast<uint64_t>(create.image));
    return shape != nullptr && shape->viewed(create);
}

bool ImageSubresources::region_fits(uint64_t image, const VkImageSubresourceLayers &layers, VkOffset3D offset,
                                    VkExtent3D extent) const
{
    AV_SCOPE("ImageSubresources::region_fits");
    const Shape *const shape = images_.find(image);
    uint32_t           count = 0u;
    if (shape == nullptr || shape->samples_ != VK_SAMPLE_COUNT_1_BIT || !single(layers.aspectMask) ||
        !shape->copied(layers, count))
        return false;
    const vkproto::FormatLayout block = shape->block(layers.aspectMask);
    const VkExtent3D            elements = {blocks_of(extent.width, block.block_width),
                                            blocks_of(extent.height, block.block_height), extent.depth};
    return shape->box_fits(layers, offset, elements);
}

bool ImageSubresources::buffer_bytes(uint64_t image, const VkImageSubresourceLayers &layers, VkExtent3D extent,
                                     uint32_t row_length, uint32_t image_height, uint64_t &bytes) const
{
    AV_SCOPE("ImageSubresources::buffer_bytes");
    bytes = 0u;
    const Shape *const shape = images_.find(image);
    uint32_t           count = 0u;
    if (shape == nullptr || !single(layers.aspectMask) || !shape->copied(layers, count)) return false;
    return CopyFootprint(shape->block(layers.aspectMask)).bytes(count, extent, row_length, image_height, bytes);
}

bool ImageSubresources::copy_fits(uint64_t source, uint64_t target, const VkImageCopy2 &region) const
{
    AV_SCOPE("ImageSubresources::copy_fits");
    const Shape *const from = images_.find(source);
    const Shape *const to = images_.find(target);
    return from != nullptr && to != nullptr && from->samples_ == to->samples_ &&
           from->copies_to(*to, region.srcSubresource, region.srcOffset, region.dstSubresource, region.dstOffset,
                           region.extent);
}

bool ImageSubresources::resolve_fits(uint64_t source, uint64_t target, const VkImageResolve2 &region) const
{
    AV_SCOPE("ImageSubresources::resolve_fits");
    const Shape *const from = images_.find(source);
    const Shape *const to = images_.find(target);
    return from != nullptr && to != nullptr && from->samples_ != VK_SAMPLE_COUNT_1_BIT &&
           to->samples_ == VK_SAMPLE_COUNT_1_BIT &&
           from->copies_to(*to, region.srcSubresource, region.srcOffset, region.dstSubresource, region.dstOffset,
                           region.extent);
}

bool ImageSubresources::blit_fits(uint64_t source, uint64_t target, const VkImageBlit2 &region) const
{
    AV_SCOPE("ImageSubresources::blit_fits");
    const Shape *const from = images_.find(source);
    const Shape *const to = images_.find(target);
    return from != nullptr && to != nullptr && from->samples_ == VK_SAMPLE_COUNT_1_BIT &&
           to->samples_ == VK_SAMPLE_COUNT_1_BIT && from->blits_to(*to, region);
}

uint32_t ImageSubresources::count() const
{
    AV_SCOPE("ImageSubresources::count");
    return images_.count();
}

bool ImageSubresources::invariants_hold() const
{
    AV_SCOPE("ImageSubresources::invariants_hold");
    bool sound = images_.invariants_hold();
    images_.for_each([&sound](uint64_t, const Shape &shape) { sound = sound && shape.sound(); });
    return sound;
}

// A 1D image is one row and a 2D image one slice whatever its create info says, and a 3D image has one layer, so a
// region's unused dimensions are held to the single row, slice or layer the driver lays out.
void ImageSubresources::Shape::take(uint64_t device, const VkImageCreateInfo &create)
{
    AV_SCOPE("ImageSubresources::Shape::take");
    device_ = device;
    format_ = create.format;
    type_ = create.imageType;
    extent_ = create.extent;
    if (type_ != VK_IMAGE_TYPE_3D) extent_.depth = 1u;
    if (type_ == VK_IMAGE_TYPE_1D) extent_.height = 1u;
    mips_ = create.mipLevels;
    layers_ = type_ == VK_IMAGE_TYPE_3D ? 1u : create.arrayLayers;
    samples_ = create.samples;
    flags_ = create.flags;
    Planar planar = {};
    if (planar_of(format_, planar)) {
        planes_ = planar.planes_;
        aspects_ = VK_IMAGE_ASPECT_COLOR_BIT | VK_IMAGE_ASPECT_PLANE_0_BIT | VK_IMAGE_ASPECT_PLANE_1_BIT |
                   (planes_ == 3u ? VK_IMAGE_ASPECT_PLANE_2_BIT : 0u);
        return;
    }
    planes_ = 1u;
    aspects_ = 0u;
    vkproto::FormatLayout layout = {};
    for (const VkImageAspectFlagBits aspect : sized_aspects)
        if (vkproto::format_layout(format_, aspect, layout)) aspects_ |= aspect;
    if (aspects_ == 0u) aspects_ = VK_IMAGE_ASPECT_COLOR_BIT | depth_stencil;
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

bool ImageSubresources::Shape::holds(const VkImageSubresourceRange &range) const
{
    AV_SCOPE("ImageSubresources::Shape::holds");
    if (!aspects_held(range.aspectMask, false) || range.baseMipLevel >= mips_ || range.baseArrayLayer >= layers_)
        return false;
    const uint32_t levels = range.levelCount == VK_REMAINING_MIP_LEVELS ? mips_ - range.baseMipLevel : range.levelCount;
    const uint32_t layers = counted(range.layerCount, layers_ - range.baseArrayLayer);
    return levels != 0u && levels <= mips_ - range.baseMipLevel && layers != 0u &&
           layers <= layers_ - range.baseArrayLayer;
}

bool ImageSubresources::Shape::viewed(const VkImageViewCreateInfo &create) const
{
    AV_SCOPE("ImageSubresources::Shape::viewed");
    const bool flat = type_ == VK_IMAGE_TYPE_3D &&
                      (create.viewType == VK_IMAGE_VIEW_TYPE_2D || create.viewType == VK_IMAGE_VIEW_TYPE_2D_ARRAY);
    if (flat) return flattened(create) && slices_chained(create.pNext) == nullptr;
    return holds(create.subresourceRange) && sliced(create);
}

// A 2D view of a 3D image names depth slices of one level as its layers.
bool ImageSubresources::Shape::flattened(const VkImageViewCreateInfo &create) const
{
    AV_SCOPE("ImageSubresources::Shape::flattened");
    const VkImageSubresourceRange &range = create.subresourceRange;
    if ((flags_ & flat_views) == 0u || !aspects_held(range.aspectMask, false) || range.baseMipLevel >= mips_)
        return false;
    const uint32_t levels = range.levelCount == VK_REMAINING_MIP_LEVELS ? mips_ - range.baseMipLevel : range.levelCount;
    const uint32_t slices = mip_size(extent_.depth, range.baseMipLevel);
    if (levels != 1u || range.baseArrayLayer >= slices) return false;
    const uint32_t count = counted(range.layerCount, slices - range.baseArrayLayer);
    return count != 0u && count <= slices - range.baseArrayLayer;
}

bool ImageSubresources::Shape::sliced(const VkImageViewCreateInfo &create) const
{
    AV_SCOPE("ImageSubresources::Shape::sliced");
    const VkImageViewSlicedCreateInfoEXT *const slices = slices_chained(create.pNext);
    if (slices == nullptr) return true;
    const VkImageSubresourceRange &range = create.subresourceRange;
    const uint32_t levels = range.levelCount == VK_REMAINING_MIP_LEVELS ? mips_ - range.baseMipLevel : range.levelCount;
    const uint32_t depth = mip_size(extent_.depth, range.baseMipLevel);
    if (type_ != VK_IMAGE_TYPE_3D || create.viewType != VK_IMAGE_VIEW_TYPE_3D || levels != 1u ||
        slices->sliceOffset >= depth)
        return false;
    const uint32_t count =
        slices->sliceCount == VK_REMAINING_3D_SLICES_EXT ? depth - slices->sliceOffset : slices->sliceCount;
    return count != 0u && count <= depth - slices->sliceOffset;
}

// Colour stands alone; a copy names one plane of a multi-planar image, or depth and stencil together or apart.
bool ImageSubresources::Shape::aspects_held(VkImageAspectFlags aspects, bool copied) const
{
    AV_SCOPE("ImageSubresources::Shape::aspects_held");
    if (aspects == 0u) return false;
    if ((aspects & VK_IMAGE_ASPECT_COLOR_BIT) != 0u)
        return aspects == VK_IMAGE_ASPECT_COLOR_BIT && (aspects_ & VK_IMAGE_ASPECT_COLOR_BIT) != 0u &&
               (!copied || planes_ == 1u);
    if ((aspects & ~aspects_) != 0u) return false;
    return !copied || single(aspects) || aspects == depth_stencil;
}

bool ImageSubresources::Shape::layers_held(const VkImageSubresourceLayers &layers, uint32_t &count) const
{
    AV_SCOPE("ImageSubresources::Shape::layers_held");
    count = 0u;
    if (layers.baseArrayLayer >= layers_) return false;
    count = counted(layers.layerCount, layers_ - layers.baseArrayLayer);
    return count != 0u && count <= layers_ - layers.baseArrayLayer;
}

bool ImageSubresources::Shape::copied(const VkImageSubresourceLayers &layers, uint32_t &count) const
{
    AV_SCOPE("ImageSubresources::Shape::copied");
    return layers.mipLevel < mips_ && aspects_held(layers.aspectMask, true) && layers_held(layers, count);
}

// The texel block of one aspect; depth and stencil together, and a format the executor cannot size, count texel by
// texel with no known byte size.
vkproto::FormatLayout ImageSubresources::Shape::block(VkImageAspectFlags aspect) const
{
    AV_SCOPE("ImageSubresources::Shape::block");
    Planar planar = {};
    if (planar_of(format_, planar)) {
        const uint32_t components = planar.planes_ == 2u && plane_of(aspect) == 1u ? 2u : 1u;
        return vkproto::FormatLayout{planar.sample_bytes_ * components, 1u, 1u};
    }
    vkproto::FormatLayout layout = {};
    if (single(aspect) && vkproto::format_layout(format_, static_cast<VkImageAspectFlagBits>(aspect), layout))
        return layout;
    return vkproto::FormatLayout{0u, 1u, 1u};
}

VkExtent3D ImageSubresources::Shape::extent_of(uint32_t mip, VkImageAspectFlags aspect) const
{
    AV_SCOPE("ImageSubresources::Shape::extent_of");
    VkExtent3D at = {mip_size(extent_.width, mip), mip_size(extent_.height, mip), mip_size(extent_.depth, mip)};
    Planar     planar = {};
    if (plane_of(aspect) == 0u || !planar_of(format_, planar)) return at;
    at.width = at.width / planar.wide_ != 0u ? at.width / planar.wide_ : 1u;
    at.height = at.height / planar.tall_ != 0u ? at.height / planar.tall_ : 1u;
    return at;
}

bool ImageSubresources::Shape::box_fits(const VkImageSubresourceLayers &layers, VkOffset3D offset,
                                        VkExtent3D elements) const
{
    AV_SCOPE("ImageSubresources::Shape::box_fits");
    const VkExtent3D            size = extent_of(layers.mipLevel, layers.aspectMask);
    const vkproto::FormatLayout texels = block(layers.aspectMask);
    return elements_fit(offset.x, elements.width, size.width, texels.block_width) &&
           elements_fit(offset.y, elements.height, size.height, texels.block_height) &&
           elements_fit(offset.z, elements.depth, size.depth, 1u);
}

bool ImageSubresources::Shape::corners_fit(const VkImageSubresourceLayers &layers, const VkOffset3D *corners) const
{
    AV_SCOPE("ImageSubresources::Shape::corners_fit");
    const VkExtent3D size = extent_of(layers.mipLevel, layers.aspectMask);
    for (uint32_t at = 0u; at < 2u; at++)
        if (!corner_fits(corners[at].x, size.width) || !corner_fits(corners[at].y, size.height) ||
            !corner_fits(corners[at].z, size.depth))
            return false;
    return true;
}

// A 3D image's depth slices stand for the layers of the image it is copied to or from, so each side's slices are its
// layers, or the extent's depth on a 3D image. The copy moves whole texel blocks one for one: the count of blocks of
// the source's extent is the count written into the target, whatever the target's block.
bool ImageSubresources::Shape::copies_to(const Shape &target, const VkImageSubresourceLayers &from, VkOffset3D from_offset,
                                         const VkImageSubresourceLayers &to, VkOffset3D to_offset, VkExtent3D extent) const
{
    AV_SCOPE("ImageSubresources::Shape::copies_to");
    uint32_t from_layers = 0u;
    uint32_t to_layers = 0u;
    if (!copied(from, from_layers) || !target.copied(to, to_layers)) return false;
    const bool     deep = type_ == VK_IMAGE_TYPE_3D;
    const bool     target_deep = target.type_ == VK_IMAGE_TYPE_3D;
    const uint32_t from_slices = deep ? extent.depth : from_layers;
    const uint32_t to_slices = target_deep ? extent.depth : to_layers;
    if (from_slices != to_slices || (!deep && !target_deep && extent.depth != 1u)) return false;
    const vkproto::FormatLayout texels = block(from.aspectMask);
    const uint32_t              across = blocks_of(extent.width, texels.block_width);
    const uint32_t              down = blocks_of(extent.height, texels.block_height);
    return box_fits(from, from_offset, VkExtent3D{across, down, deep ? extent.depth : 1u}) &&
           target.box_fits(to, to_offset, VkExtent3D{across, down, target_deep ? extent.depth : 1u});
}

bool ImageSubresources::Shape::blits_to(const Shape &target, const VkImageBlit2 &region) const
{
    AV_SCOPE("ImageSubresources::Shape::blits_to");
    uint32_t from_layers = 0u;
    uint32_t to_layers = 0u;
    return (type_ == VK_IMAGE_TYPE_3D) == (target.type_ == VK_IMAGE_TYPE_3D) && copied(region.srcSubresource, from_layers) &&
           target.copied(region.dstSubresource, to_layers) && from_layers == to_layers &&
           corners_fit(region.srcSubresource, region.srcOffsets) && target.corners_fit(region.dstSubresource, region.dstOffsets);
}

bool ImageSubresources::Shape::sound() const
{
    AV_SCOPE("ImageSubresources::Shape::sound");
    return planes_ >= 1u && planes_ <= 3u && aspects_ != 0u && (type_ != VK_IMAGE_TYPE_3D || layers_ == 1u) &&
           (type_ == VK_IMAGE_TYPE_3D || extent_.depth == 1u);
}

}
