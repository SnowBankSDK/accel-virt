#include "executor/vulkan/image_subresources.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::ImageSubresources;

namespace {

constexpr std::uint64_t image = 0x80u;
constexpr std::uint64_t device = 0x1u;

VkImageCreateInfo image_of(VkFormat format, std::uint32_t mips, std::uint32_t layers)
{ VkImageCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  create.imageType = VK_IMAGE_TYPE_2D;
  create.format = format;
  create.extent = {64u, 64u, 1u};
  create.mipLevels = mips;
  create.arrayLayers = layers;
  create.samples = VK_SAMPLE_COUNT_1_BIT;
  return create; }

VkImageSubresource at(VkImageAspectFlags aspect, std::uint32_t mip, std::uint32_t layer)
{ return VkImageSubresource{aspect, mip, layer}; }

}

TEST(image_subresources, a_mip_level_and_layer_the_image_has_are_admitted_and_others_refused)
{ av::MockPlatform platform;
  ImageSubresources images(platform);
  CHECK_STATUS(images.take(image, device, image_of(VK_FORMAT_R8G8B8A8_UNORM, 3u, 2u)), av::Status::ok);
  CHECK(images.admits(image, at(VK_IMAGE_ASPECT_COLOR_BIT, 2u, 1u)));
  CHECK(!images.admits(image, at(VK_IMAGE_ASPECT_COLOR_BIT, 3u, 0u)));
  CHECK(!images.admits(image, at(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 2u)));
  CHECK(!images.admits(image, at(VK_IMAGE_ASPECT_COLOR_BIT, 0xFFFFFFFFu, 0u)));
  CHECK(!images.admits(image + 1u, at(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u)));
  CHECK(images.invariants_hold()); }

TEST(image_subresources, a_plane_aspect_must_name_a_plane_of_the_format_and_one_aspect_at_a_time)
{ av::MockPlatform platform;
  ImageSubresources images(platform);
  CHECK_STATUS(images.take(image, device, image_of(VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, 1u, 1u)), av::Status::ok);
  CHECK_STATUS(images.take(image + 1u, device, image_of(VK_FORMAT_G16_B16_R16_3PLANE_444_UNORM, 1u, 1u)), av::Status::ok);
  CHECK_STATUS(images.take(image + 2u, device, image_of(VK_FORMAT_D24_UNORM_S8_UINT, 1u, 1u)), av::Status::ok);
  CHECK(images.admits(image, at(VK_IMAGE_ASPECT_PLANE_1_BIT, 0u, 0u)));
  CHECK(!images.admits(image, at(VK_IMAGE_ASPECT_PLANE_2_BIT, 0u, 0u)));
  CHECK(images.admits(image + 1u, at(VK_IMAGE_ASPECT_PLANE_2_BIT, 0u, 0u)));
  CHECK(images.admits(image + 2u, at(VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 0u)));
  CHECK(images.admits(image + 2u, at(VK_IMAGE_ASPECT_PLANE_0_BIT, 0u, 0u)));
  CHECK(!images.admits(image + 2u, at(VK_IMAGE_ASPECT_PLANE_1_BIT, 0u, 0u)));
  CHECK(!images.admits(image + 2u, at(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 0u)));
  CHECK(!images.admits(image, at(VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT, 0u, 0u)));
  CHECK(!images.admits(image, at(0u, 0u, 0u))); }

TEST(image_subresources, taking_again_replaces_an_image_and_forgetting_drops_it)
{ av::MockPlatform platform;
  ImageSubresources images(platform);
  CHECK_STATUS(images.take(0u, device, image_of(VK_FORMAT_R8_UNORM, 1u, 1u)), av::Status::invalid_parameter);
  CHECK_STATUS(images.take(image, device, image_of(VK_FORMAT_R8_UNORM, 4u, 1u)), av::Status::ok);
  CHECK_STATUS(images.take(image, device, image_of(VK_FORMAT_R8_UNORM, 1u, 1u)), av::Status::ok);
  CHECK_EQ(images.count(), 1u);
  CHECK(!images.admits(image, at(VK_IMAGE_ASPECT_COLOR_BIT, 1u, 0u)));
  images.forget(image);
  CHECK(!images.admits(image, at(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u)));
  CHECK_STATUS(images.take(image, device, image_of(VK_FORMAT_R8_UNORM, 1u, 1u)), av::Status::ok);
  CHECK_STATUS(images.take(image + 1u, device + 1u, image_of(VK_FORMAT_R8_UNORM, 1u, 1u)), av::Status::ok);
  images.forget_device(device);
  CHECK_EQ(images.count(), 1u);
  CHECK(images.admits(image + 1u, at(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u)));
  CHECK(images.invariants_hold()); }

TEST(image_subresources, a_create_info_admits_only_the_mip_levels_layers_and_planes_it_would_make)
{ av::MockPlatform platform;
  const ImageSubresources images(platform);
  const VkImageCreateInfo color = image_of(VK_FORMAT_R8G8B8A8_UNORM, 1u, 1u);
  CHECK(images.admits(color, at(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u)));
  CHECK(!images.admits(color, at(VK_IMAGE_ASPECT_COLOR_BIT, 0x00FFFFFFu, 0u)));
  CHECK(!images.admits(color, at(VK_IMAGE_ASPECT_COLOR_BIT, 1u, 0u)));
  CHECK(!images.admits(color, at(VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u)));
  CHECK(!images.admits(color, at(VK_IMAGE_ASPECT_PLANE_1_BIT, 0u, 0u)));
  CHECK(!images.admits(color, at(VK_IMAGE_ASPECT_COLOR_BIT | VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 0u)));
  const VkImageCreateInfo planar = image_of(VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM, 2u, 3u);
  CHECK(images.admits(planar, at(VK_IMAGE_ASPECT_PLANE_2_BIT, 1u, 2u)));
  CHECK(!images.admits(planar, at(VK_IMAGE_ASPECT_PLANE_2_BIT, 2u, 0u)));
  CHECK_EQ(images.count(), 0u); }

TEST(image_subresources, a_range_names_levels_and_layers_the_image_has_and_aspects_its_format_has)
{ av::MockPlatform platform;
  ImageSubresources images(platform);
  CHECK_STATUS(images.take(image, device, image_of(VK_FORMAT_R8G8B8A8_UNORM, 3u, 2u)), av::Status::ok);
  CHECK_STATUS(images.take(image + 1u, device, image_of(VK_FORMAT_D32_SFLOAT_S8_UINT, 1u, 1u)), av::Status::ok);
  const VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, VK_REMAINING_MIP_LEVELS, 0u,
                                       VK_REMAINING_ARRAY_LAYERS};
  const VkImageSubresourceRange last = {VK_IMAGE_ASPECT_COLOR_BIT, 2u, 1u, 1u, 1u};
  const VkImageSubresourceRange past_level = {VK_IMAGE_ASPECT_COLOR_BIT, 2u, 2u, 0u, 1u};
  const VkImageSubresourceRange past_layer = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 4096u, 1u};
  const VkImageSubresourceRange empty = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 0u};
  const VkImageSubresourceRange depth_stencil = {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u};
  CHECK(images.admits(image, all));
  CHECK(images.admits(image, last));
  CHECK(!images.admits(image, past_level));
  CHECK(!images.admits(image, past_layer));
  CHECK(!images.admits(image, empty));
  CHECK(!images.admits(image, depth_stencil));
  CHECK(images.admits(image + 1u, depth_stencil));
  CHECK(!images.admits(image + 1u, all));
  CHECK(!images.admits(image + 2u, all)); }

TEST(image_subresources, a_region_lies_in_whole_texel_blocks_of_its_level_and_a_buffer_holds_its_rows)
{ av::MockPlatform platform;
  ImageSubresources images(platform);
  CHECK_STATUS(images.take(image, device, image_of(VK_FORMAT_BC3_UNORM_BLOCK, 2u, 1u)), av::Status::ok);
  const VkImageSubresourceLayers level_one = {VK_IMAGE_ASPECT_COLOR_BIT, 1u, 0u, 1u};
  CHECK(images.region_fits(image, level_one, {28, 28, 0}, {4u, 4u, 1u}));
  CHECK(images.region_fits(image, level_one, {0, 0, 0}, {32u, 32u, 1u}));
  CHECK(!images.region_fits(image, level_one, {32, 0, 0}, {4u, 4u, 1u}));
  CHECK(!images.region_fits(image, level_one, {0, 0, 1}, {4u, 4u, 1u}));
  CHECK(!images.region_fits(image, level_one, {-4, 0, 0}, {4u, 4u, 1u}));
  std::uint64_t bytes = 0u;
  CHECK(images.buffer_bytes(image, level_one, {32u, 32u, 1u}, 0u, 0u, bytes));
  CHECK_EQ(bytes, 8u * 8u * 16u);
  CHECK(!images.buffer_bytes(image, {VK_IMAGE_ASPECT_COLOR_BIT, 2u, 0u, 1u}, {4u, 4u, 1u}, 0u, 0u, bytes));
  CHECK(!images.buffer_bytes(image + 1u, level_one, {4u, 4u, 1u}, 0u, 0u, bytes)); }

TEST(image_subresources, a_copy_resolve_or_blit_holds_both_images_to_their_shapes)
{ av::MockPlatform platform;
  ImageSubresources images(platform);
  CHECK_STATUS(images.take(image, device, image_of(VK_FORMAT_R8G8B8A8_UNORM, 1u, 2u)), av::Status::ok);
  VkImageCreateInfo many = image_of(VK_FORMAT_R8G8B8A8_UNORM, 1u, 2u);
  many.samples = VK_SAMPLE_COUNT_4_BIT;
  CHECK_STATUS(images.take(image + 1u, device, many), av::Status::ok);
  const VkImageSubresourceLayers both = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 2u};
  const VkImageSubresourceLayers one = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 1u};
  const VkImageCopy2 copy = {VK_STRUCTURE_TYPE_IMAGE_COPY_2, nullptr, both, {0, 0, 0}, both, {0, 0, 0}, {64u, 64u, 1u}};
  const VkImageCopy2 uneven = {VK_STRUCTURE_TYPE_IMAGE_COPY_2, nullptr, both, {0, 0, 0}, one, {0, 0, 0}, {64u, 64u, 1u}};
  CHECK(images.copy_fits(image, image, copy));
  CHECK(!images.copy_fits(image, image, uneven));
  CHECK(!images.copy_fits(image, image + 1u, copy));
  const VkImageResolve2 resolve = {VK_STRUCTURE_TYPE_IMAGE_RESOLVE_2, nullptr, one, {0, 0, 0}, one, {32, 0, 0},
                                   {32u, 64u, 1u}};
  CHECK(images.resolve_fits(image + 1u, image, resolve));
  CHECK(!images.resolve_fits(image, image + 1u, resolve));
  const VkImageBlit2 blit = {VK_STRUCTURE_TYPE_IMAGE_BLIT_2, nullptr, one, {{64, 64, 1}, {0, 0, 0}}, one,
                             {{0, 0, 0}, {65, 64, 1}}};
  CHECK(!images.blit_fits(image, image, blit));
  const VkImageBlit2 inside = {VK_STRUCTURE_TYPE_IMAGE_BLIT_2, nullptr, one, {{64, 64, 1}, {0, 0, 0}}, one,
                               {{0, 0, 0}, {64, 64, 1}}};
  CHECK(images.blit_fits(image, image, inside));
  CHECK(!images.blit_fits(image + 1u, image, inside)); }

TEST(image_subresources, a_view_of_a_volume_as_layers_needs_the_flag_and_names_slices_of_one_level)
{ av::MockPlatform platform;
  ImageSubresources images(platform);
  VkImageCreateInfo volume = image_of(VK_FORMAT_R8G8B8A8_UNORM, 2u, 1u);
  volume.imageType = VK_IMAGE_TYPE_3D;
  volume.extent = {16u, 16u, 8u};
  volume.flags = VK_IMAGE_CREATE_2D_VIEW_COMPATIBLE_BIT_EXT;
  CHECK_STATUS(images.take(image, device, volume), av::Status::ok);
  VkImageViewCreateInfo view = {};
  view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  view.image = reinterpret_cast<VkImage>(image);
  view.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 1u, 1u, 3u, 1u};
  CHECK(images.views(view));
  view.subresourceRange.baseArrayLayer = 4u;
  CHECK(!images.views(view));
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 200u, 1u, 0u, 1u};
  CHECK(!images.views(view));
  view.viewType = VK_IMAGE_VIEW_TYPE_3D;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, VK_REMAINING_MIP_LEVELS, 0u, 1u};
  CHECK(images.views(view));
  CHECK(images.invariants_hold()); }
