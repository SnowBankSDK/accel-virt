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
