#include "executor/vulkan/vulkan_sparse_resources.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::VulkanSparseResources;

namespace {

constexpr std::uint64_t device = 0x100u;
constexpr std::uint64_t buffer = 0x200u;
constexpr std::uint64_t image = 0x300u;
constexpr std::uint64_t block = 65536u;
const VkDeviceMemory    memory = reinterpret_cast<VkDeviceMemory>(std::uintptr_t{0x400u});

VkBufferCreateInfo sparse_buffer(VkBufferCreateFlags flags = VK_BUFFER_CREATE_SPARSE_BINDING_BIT)
{
    VkBufferCreateInfo create = {};
    create.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    create.flags = flags;
    create.size = 4u * block;
    return create;
}

VkImageCreateInfo sparse_image(VkImageCreateFlags flags = VK_IMAGE_CREATE_SPARSE_BINDING_BIT |
                                                          VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT)
{
    VkImageCreateInfo create = {};
    create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    create.flags = flags;
    create.imageType = VK_IMAGE_TYPE_2D;
    create.format = VK_FORMAT_R8G8B8A8_UNORM;
    create.extent = {1000u, 600u, 1u};
    create.mipLevels = 3u;
    create.arrayLayers = 2u;
    return create;
}

VkSparseImageMemoryRequirements color()
{
    VkSparseImageMemoryRequirements needs = {};
    needs.formatProperties.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    needs.formatProperties.imageGranularity = {128u, 128u, 1u};
    needs.imageMipTailFirstLod = 2u;
    return needs;
}

VkSparseImageMemoryBind blocks(std::uint32_t mip, std::uint32_t layer, VkOffset3D offset, VkExtent3D extent)
{
    VkSparseImageMemoryBind bind = {};
    bind.subresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, layer};
    bind.offset = offset;
    bind.extent = extent;
    bind.memory = memory;
    return bind;
}

class Rig {
public:
    Rig() : sparse_(platform_)
    {
        CHECK_STATUS(sparse_.note_buffer(buffer, device, sparse_buffer()), av::Status::ok);
        CHECK_STATUS(sparse_.note_image(image, device, sparse_image()), av::Status::ok);
    }

    VulkanSparseResources &sparse() { return sparse_; }

    bool fits(const VkSparseImageMemoryBind &bind, std::uint64_t &bytes)
    {
        const VkSparseImageMemoryRequirements needs[1] = {color()};
        return sparse_.blocks_fit(device, image, bind, needs, 1u, block, bytes);
    }

private:
    av::MockPlatform      platform_;
    VulkanSparseResources sparse_;
};

}

TEST(vulkan_sparse_resources, only_resources_made_for_sparse_binding_are_held_as_what_they_are_on_their_device)
{ Rig rig;
  CHECK(rig.sparse().buffer(device, buffer));
  CHECK(rig.sparse().image(device, image));
  CHECK(!rig.sparse().image(device, buffer));
  CHECK(!rig.sparse().buffer(device, image));
  CHECK(!rig.sparse().buffer(device + 1u, buffer));
  CHECK_STATUS(rig.sparse().note_buffer(0x210u, device, sparse_buffer(0u)), av::Status::ok);
  CHECK_STATUS(rig.sparse().note_image(0x310u, device, sparse_image(0u)), av::Status::ok);
  CHECK(!rig.sparse().buffer(device, 0x210u));
  CHECK(!rig.sparse().image(device, 0x310u));
  VkImageCreateInfo flat = sparse_image();
  flat.mipLevels = 0u;
  CHECK_STATUS(rig.sparse().note_image(0x320u, device, flat), av::Status::invalid_parameter);
  CHECK_STATUS(rig.sparse().note_buffer(0u, device, sparse_buffer()), av::Status::invalid_parameter);
  CHECK_EQ(rig.sparse().count(), 2u);
  CHECK(rig.sparse().invariants_hold()); }

TEST(vulkan_sparse_resources, an_opaque_bind_stays_inside_the_requirements_and_on_sparse_blocks)
{ Rig rig;
  const VkMemoryRequirements needs = {4u * block, block, 1u};
  CHECK(rig.sparse().opaque_fits(VkSparseMemoryBind{0u, 4u * block, memory, 0u, 0u}, needs, true));
  CHECK(rig.sparse().opaque_fits(VkSparseMemoryBind{3u * block, block, memory, 7u * block, 0u}, needs, true));
  CHECK(!rig.sparse().opaque_fits(VkSparseMemoryBind{3u * block, 2u * block, memory, 0u, 0u}, needs, true));
  CHECK(!rig.sparse().opaque_fits(VkSparseMemoryBind{4u * block, block, memory, 0u, 0u}, needs, true));
  CHECK(!rig.sparse().opaque_fits(VkSparseMemoryBind{~std::uint64_t{0} - block + 1u, 2u * block, memory, 0u, 0u},
                                  needs, true));
  CHECK(!rig.sparse().opaque_fits(VkSparseMemoryBind{0u, 0u, memory, 0u, 0u}, needs, true));
  CHECK(!rig.sparse().opaque_fits(VkSparseMemoryBind{4096u, block, memory, 0u, 0u}, needs, true));
  CHECK(!rig.sparse().opaque_fits(VkSparseMemoryBind{0u, block, memory, 4096u, 0u}, needs, true));
  CHECK(rig.sparse().opaque_fits(VkSparseMemoryBind{0u, block, VK_NULL_HANDLE, 4096u, 0u}, needs, true));
  CHECK(!rig.sparse().opaque_fits(VkSparseMemoryBind{0u, 4096u, memory, 0u, 0u}, needs, true));
  CHECK(rig.sparse().opaque_fits(VkSparseMemoryBind{3u * block, 4096u, memory, 0u, 0u}, needs, false));
  CHECK(!rig.sparse().opaque_fits(VkSparseMemoryBind{0u, block, memory, 0u, VK_SPARSE_MEMORY_BIND_METADATA_BIT},
                                  needs, false)); }

TEST(vulkan_sparse_resources, an_image_bind_covers_whole_blocks_of_one_subresource_or_ends_at_its_edge)
{ Rig rig;
  std::uint64_t bytes = 0u;
  CHECK(rig.fits(blocks(0u, 1u, {0, 0, 0}, {128u, 128u, 1u}), bytes));
  CHECK_EQ(bytes, block);
  CHECK(rig.fits(blocks(0u, 0u, {896, 512, 0}, {104u, 88u, 1u}), bytes));
  CHECK_EQ(bytes, block);
  CHECK(rig.fits(blocks(0u, 0u, {0, 0, 0}, {1000u, 600u, 1u}), bytes));
  CHECK_EQ(bytes, 40u * block);
  CHECK(rig.fits(blocks(1u, 0u, {384, 256, 0}, {116u, 44u, 1u}), bytes));
  CHECK_EQ(bytes, block);
  CHECK(!rig.fits(blocks(0u, 0u, {896, 512, 0}, {128u, 88u, 1u}), bytes));
  CHECK(!rig.fits(blocks(0u, 0u, {64, 0, 0}, {128u, 128u, 1u}), bytes));
  CHECK(!rig.fits(blocks(0u, 0u, {0, 0, 0}, {100u, 128u, 1u}), bytes));
  CHECK(!rig.fits(blocks(0u, 0u, {-128, 0, 0}, {128u, 128u, 1u}), bytes));
  CHECK(!rig.fits(blocks(0u, 0u, {0, 0, 0}, {0u, 128u, 1u}), bytes));
  CHECK(!rig.fits(blocks(0u, 0u, {0, 0, 1}, {128u, 128u, 1u}), bytes));
  CHECK(!rig.fits(blocks(2u, 0u, {0, 0, 0}, {128u, 128u, 1u}), bytes));
  CHECK(!rig.fits(blocks(3u, 0u, {0, 0, 0}, {1u, 1u, 1u}), bytes));
  CHECK(!rig.fits(blocks(0u, 2u, {0, 0, 0}, {128u, 128u, 1u}), bytes)); }

TEST(vulkan_sparse_resources, an_image_bind_of_an_unreported_aspect_or_a_resource_not_resident_is_refused)
{ Rig rig;
  std::uint64_t           bytes = 0u;
  VkSparseImageMemoryBind bind = blocks(0u, 0u, {0, 0, 0}, {128u, 128u, 1u});
  const VkSparseImageMemoryRequirements needs[1] = {color()};
  bind.subresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
  CHECK(!rig.fits(bind, bytes));
  bind.subresource.aspectMask = 0u;
  CHECK(!rig.fits(bind, bytes));
  bind.subresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  bind.flags = VK_SPARSE_MEMORY_BIND_METADATA_BIT;
  CHECK(!rig.fits(bind, bytes));
  bind.flags = 0u;
  bind.memoryOffset = 4096u;
  CHECK(!rig.fits(bind, bytes));
  bind.memory = VK_NULL_HANDLE;
  CHECK(rig.fits(bind, bytes));
  CHECK(!rig.sparse().blocks_fit(device, image, bind, needs, 1u, 0u, bytes));
  CHECK(!rig.sparse().blocks_fit(device, image, bind, needs, 0u, block, bytes));
  CHECK(!rig.sparse().blocks_fit(device, buffer, bind, needs, 1u, block, bytes));
  CHECK(!rig.sparse().blocks_fit(device + 1u, image, bind, needs, 1u, block, bytes));
  VkSparseImageMemoryRequirements coarse[1] = {color()};
  coarse[0].formatProperties.imageGranularity.width = 0u;
  CHECK(!rig.sparse().blocks_fit(device, image, bind, coarse, 1u, block, bytes));
  coarse[0] = color();
  coarse[0].formatProperties.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT | VK_IMAGE_ASPECT_METADATA_BIT;
  CHECK(!rig.sparse().blocks_fit(device, image, bind, coarse, 1u, block, bytes));
  CHECK_STATUS(rig.sparse().note_image(0x330u, device, sparse_image(VK_IMAGE_CREATE_SPARSE_BINDING_BIT)), av::Status::ok);
  CHECK(!rig.sparse().blocks_fit(device, 0x330u, bind, needs, 1u, block, bytes)); }

TEST(vulkan_sparse_resources, resources_are_forgotten_one_by_one_by_device_and_by_clearing)
{ Rig rig;
  CHECK_STATUS(rig.sparse().note_buffer(0x220u, device + 1u, sparse_buffer()), av::Status::ok);
  rig.sparse().forget(buffer);
  CHECK(!rig.sparse().buffer(device, buffer));
  CHECK(rig.sparse().image(device, image));
  rig.sparse().forget_device(device);
  CHECK(!rig.sparse().image(device, image));
  CHECK(rig.sparse().buffer(device + 1u, 0x220u));
  rig.sparse().clear();
  CHECK_EQ(rig.sparse().count(), 0u);
  CHECK(rig.sparse().invariants_hold()); }
