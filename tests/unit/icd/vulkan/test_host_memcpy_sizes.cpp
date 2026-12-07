#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "icd/vulkan/host_memcpy_sizes.hpp"

#include <cstdint>

using av::MockPlatform;
using av::icd::HostMemcpySizes;

namespace {

constexpr std::uint64_t device = 0x1000u;
constexpr std::uint64_t unset = 7u;

VkImageCreateInfo host_image(VkFormat format, VkExtent3D extent, std::uint32_t mips)
{
    VkImageCreateInfo create = {};
    create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    create.imageType = extent.depth > 1u ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    create.format = format;
    create.extent = extent;
    create.mipLevels = mips;
    create.arrayLayers = 1u;
    create.usage = VK_IMAGE_USAGE_HOST_TRANSFER_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    return create;
}

class Asked {
public:
    Asked()
    {
        memcpy_.sType = VK_STRUCTURE_TYPE_SUBRESOURCE_HOST_MEMCPY_SIZE;
        memcpy_.size = unset;
        other_.sType = VK_STRUCTURE_TYPE_IMAGE_COMPRESSION_PROPERTIES_EXT;
        other_.pNext = &memcpy_;
        layout_.sType = VK_STRUCTURE_TYPE_SUBRESOURCE_LAYOUT_2;
        layout_.pNext = &other_;
    }

    VkSubresourceLayout2 &layout() { return layout_; }
    std::uint64_t         size() const { return memcpy_.size; }

private:
    VkSubresourceHostMemcpySize      memcpy_ = {};
    VkImageCompressionPropertiesEXT other_ = {};
    VkSubresourceLayout2             layout_ = {};
};

std::uint64_t asked(const HostMemcpySizes &sizes, std::uint64_t image, VkImageAspectFlags aspect, std::uint32_t mip)
{
    Asked question;
    sizes.answer(image, VkImageSubresource{aspect, mip, 0u}, question.layout());
    return question.size();
}

}

TEST(host_memcpy_sizes, a_host_transfer_image_answers_the_tightly_packed_size_of_each_level)
{ MockPlatform    platform;
  HostMemcpySizes sizes(platform);
  CHECK(sizes.record(0x10u, device, host_image(VK_FORMAT_R8G8B8A8_UNORM, VkExtent3D{64u, 32u, 1u}, 4u)));
  CHECK(sizes.record(0x20u, device, host_image(VK_FORMAT_BC1_RGB_UNORM_BLOCK, VkExtent3D{10u, 10u, 1u}, 2u)));
  CHECK(sizes.record(0x30u, device, host_image(VK_FORMAT_R8_UNORM, VkExtent3D{8u, 8u, 8u}, 4u)));
  CHECK(sizes.record(0x40u, device, host_image(VK_FORMAT_D32_SFLOAT, VkExtent3D{4u, 4u, 1u}, 1u)));
  CHECK_EQ(asked(sizes, 0x10u, VK_IMAGE_ASPECT_COLOR_BIT, 0u), 64u * 32u * 4u);
  CHECK_EQ(asked(sizes, 0x10u, VK_IMAGE_ASPECT_COLOR_BIT, 3u), 8u * 4u * 4u);
  CHECK_EQ(asked(sizes, 0x20u, VK_IMAGE_ASPECT_COLOR_BIT, 0u), 3u * 3u * 8u);
  CHECK_EQ(asked(sizes, 0x20u, VK_IMAGE_ASPECT_COLOR_BIT, 1u), 2u * 2u * 8u);
  CHECK_EQ(asked(sizes, 0x30u, VK_IMAGE_ASPECT_COLOR_BIT, 1u), 4u * 4u * 4u);
  CHECK_EQ(asked(sizes, 0x30u, VK_IMAGE_ASPECT_COLOR_BIT, 3u), 1u);
  CHECK_EQ(asked(sizes, 0x40u, VK_IMAGE_ASPECT_DEPTH_BIT, 0u), 4u * 4u * 4u);
  CHECK_EQ(sizes.live(), 4u);
  CHECK(sizes.invariants_hold()); }

TEST(host_memcpy_sizes, a_level_aspect_or_image_it_cannot_size_keeps_the_host_s_answer)
{ MockPlatform    platform;
  HostMemcpySizes sizes(platform);
  VkImageCreateInfo plain = host_image(VK_FORMAT_R8G8B8A8_UNORM, VkExtent3D{16u, 16u, 1u}, 1u);
  plain.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
  CHECK(sizes.record(0x10u, device, plain));
  CHECK_EQ(sizes.live(), 0u);
  CHECK_EQ(asked(sizes, 0x10u, VK_IMAGE_ASPECT_COLOR_BIT, 0u), unset);
  CHECK(sizes.record(0x20u, device, host_image(VK_FORMAT_R8G8B8A8_UNORM, VkExtent3D{16u, 16u, 1u}, 2u)));
  CHECK_EQ(asked(sizes, 0x20u, VK_IMAGE_ASPECT_COLOR_BIT, 2u), unset);
  CHECK_EQ(asked(sizes, 0x20u, VK_IMAGE_ASPECT_COLOR_BIT, 40u), unset);
  CHECK_EQ(asked(sizes, 0x20u, VK_IMAGE_ASPECT_PLANE_0_BIT, 0u), unset);
  CHECK_EQ(asked(sizes, 0x20u, VK_IMAGE_ASPECT_DEPTH_BIT, 0u), unset);
  CHECK_EQ(asked(sizes, 0x20u, VK_IMAGE_ASPECT_COLOR_BIT | VK_IMAGE_ASPECT_DEPTH_BIT, 0u), unset);
  CHECK(sizes.record(0x30u, device, host_image(VK_FORMAT_R32G32B32A32_SFLOAT, VkExtent3D{0xFFFFFFFFu, 0xFFFFFFFFu, 1u}, 1u)));
  CHECK_EQ(asked(sizes, 0x30u, VK_IMAGE_ASPECT_COLOR_BIT, 0u), unset);
  CHECK(sizes.record(0x40u, device, host_image(VK_FORMAT_R8_UNORM, VkExtent3D{0x80000000u, 0x80000000u, 0x80000000u}, 1u)));
  CHECK_EQ(asked(sizes, 0x40u, VK_IMAGE_ASPECT_COLOR_BIT, 0u), unset);
  Asked bare;
  bare.layout().pNext = nullptr;
  sizes.answer(0x20u, VkImageSubresource{VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u}, bare.layout());
  CHECK_EQ(bare.size(), unset); }

TEST(host_memcpy_sizes, a_create_info_is_sized_as_its_image_would_be)
{ MockPlatform    platform;
  HostMemcpySizes sizes(platform);
  Asked           question;
  VkImageCreateInfo create = host_image(VK_FORMAT_R16G16_SFLOAT, VkExtent3D{20u, 10u, 1u}, 2u);
  sizes.answer_for(create, VkImageSubresource{VK_IMAGE_ASPECT_COLOR_BIT, 1u, 0u}, question.layout());
  CHECK_EQ(question.size(), 10u * 5u * 4u);
  Asked plain;
  create.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
  sizes.answer_for(create, VkImageSubresource{VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u}, plain.layout());
  CHECK_EQ(plain.size(), unset);
  CHECK_EQ(sizes.live(), 0u); }

TEST(host_memcpy_sizes, an_image_or_a_device_forgotten_takes_its_sizes_with_it)
{ MockPlatform    platform;
  HostMemcpySizes sizes(platform);
  const VkImageCreateInfo create = host_image(VK_FORMAT_R8_UNORM, VkExtent3D{4u, 4u, 1u}, 1u);
  CHECK(sizes.record(0x10u, device, create));
  CHECK(sizes.record(0x10u, device, host_image(VK_FORMAT_R8_UNORM, VkExtent3D{8u, 4u, 1u}, 1u)));
  CHECK_EQ(sizes.live(), 1u);
  CHECK_EQ(asked(sizes, 0x10u, VK_IMAGE_ASPECT_COLOR_BIT, 0u), 32u);
  CHECK(sizes.record(0x20u, device, create));
  CHECK(sizes.record(0x30u, device + 1u, create));
  sizes.forget(0x10u);
  CHECK_EQ(asked(sizes, 0x10u, VK_IMAGE_ASPECT_COLOR_BIT, 0u), unset);
  sizes.forget_device(device);
  CHECK_EQ(sizes.live(), 1u);
  CHECK_EQ(asked(sizes, 0x30u, VK_IMAGE_ASPECT_COLOR_BIT, 0u), 16u);
  CHECK(sizes.invariants_hold()); }

TEST(host_memcpy_sizes, a_null_image_or_no_memory_is_refused)
{ MockPlatform    platform;
  HostMemcpySizes sizes(platform);
  const VkImageCreateInfo create = host_image(VK_FORMAT_R8_UNORM, VkExtent3D{4u, 4u, 1u}, 1u);
  CHECK(!sizes.record(0u, device, create));
  platform.fail_allocation_at(1u);
  CHECK(!sizes.record(0x10u, device, create));
  CHECK_EQ(sizes.live(), 0u);
  CHECK(sizes.invariants_hold()); }
