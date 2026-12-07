#include "harness/framework/test_registry.hpp"
#include "harness/guest/mock_kmt.hpp"
#include "harness/guest/scripted_host.hpp"
#include "harness/icd/icd_rig.hpp"
#include "icd/vulkan/icd_root.hpp"
#include "proto/generated/vulkan/vk_protocol_ids.h"
#include "proto/submission/command_header.hpp"
#include "proto/wire/wire_reader.hpp"

#include <cstdint>

using av::CommandHeader;
using av::IcdRig;
using av::MockKmt;
using av::ScriptedHost;
using av::WireReader;
using namespace av::vkproto;

namespace av::icd {

struct IcdRootProbe {
    static std::uint32_t memcpy_images(IcdRoot &root) { return root.memcpy_sizes_.live(); }
    static std::uint32_t copy_images(IcdRoot &root) { return root.host_copies_.live(); }
};

}

using av::icd::IcdRootProbe;

namespace {

using CreateDevice = VkResult (*)(VkPhysicalDevice, const VkDeviceCreateInfo *, const VkAllocationCallbacks *,
                                  VkDevice *);
using DestroyDevice = void (*)(VkDevice, const VkAllocationCallbacks *);
using CreateImage = VkResult (*)(VkDevice, const VkImageCreateInfo *, const VkAllocationCallbacks *, VkImage *);
using DestroyImage = void (*)(VkDevice, VkImage, const VkAllocationCallbacks *);
using ToImage = VkResult (*)(VkDevice, const VkCopyMemoryToImageInfo *);
using ToMemory = VkResult (*)(VkDevice, const VkCopyImageToMemoryInfo *);
using Between = VkResult (*)(VkDevice, const VkCopyImageToImageInfo *);
using Layout2 = void (*)(VkDevice, VkImage, const VkImageSubresource2 *, VkSubresourceLayout2 *);
using DeviceLayout = void (*)(VkDevice, const VkDeviceImageSubresourceInfo *, VkSubresourceLayout2 *);

constexpr std::uint64_t image_host = 0x9500u;
constexpr std::uint64_t unset = 7u;
constexpr VkImageSubresourceLayers color_layer = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
constexpr VkExtent3D image_extent = {16u, 8u, 1u};

VkImageCreateInfo host_image(VkImageUsageFlags usage)
{
    VkImageCreateInfo create = {};
    create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    create.imageType = VK_IMAGE_TYPE_2D;
    create.format = VK_FORMAT_R8G8B8A8_UNORM;
    create.extent = image_extent;
    create.mipLevels = 2u;
    create.arrayLayers = 1u;
    create.samples = VK_SAMPLE_COUNT_1_BIT;
    create.usage = usage;
    return create;
}

class CopyRig {
public:
    CopyRig()
    {
        instance_ = rig_.create_instance();
        const VkPhysicalDevice physical_device = rig_.physical_device(instance_);
        VkDeviceCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        rig_.host().vk_handle(0, ScriptedHost::vk_device);
        CHECK_EQ(entry<CreateDevice>("vkCreateDevice")(physical_device, &info, nullptr, &device_), VK_SUCCESS);
    }
    ~CopyRig() { rig_.destroy_instance(instance_); }

    IcdRig  &rig() { return rig_; }
    VkDevice device() const { return device_; }

    template <typename Function>
    Function entry(const char *name) { return rig_.entry<Function>(instance_, name); }

    VkResult make_image(VkImageUsageFlags usage, std::uint64_t host, VkImage &made)
    {
        const VkImageCreateInfo create = host_image(usage);
        rig_.host().vk_handle(0, host);
        return entry<CreateImage>("vkCreateImage")(device_, &create, nullptr, &made);
    }

    std::uint32_t last_command() { return rig_.kmt().command_id(rig_.kmt().commands() - 1u); }

    // A host copy's payload is the device, then the info's sType, an empty chain and its flags.
    std::uint32_t last_flags()
    {
        WireReader    reader(rig_.kmt().command_bytes(rig_.kmt().commands() - 1u) + CommandHeader::encoded_size,
                             MockKmt::journal_bytes - CommandHeader::encoded_size);
        std::uint64_t device = 0u;
        std::uint32_t type = 0u;
        std::uint32_t chained = 1u;
        std::uint32_t flags = 0xFFu;
        CHECK(reader.read_pod(device) && reader.read_pod(type) && reader.read_varint(chained) && reader.read_pod(flags));
        CHECK_EQ(chained, 0u);
        return flags;
    }

private:
    IcdRig     rig_;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkDevice   device_ = VK_NULL_HANDLE;
};

class Asked {
public:
    Asked()
    {
        memcpy_.sType = VK_STRUCTURE_TYPE_SUBRESOURCE_HOST_MEMCPY_SIZE;
        memcpy_.size = unset;
        layout_.sType = VK_STRUCTURE_TYPE_SUBRESOURCE_LAYOUT_2;
        layout_.pNext = &memcpy_;
    }

    VkSubresourceLayout2 *layout() { return &layout_; }
    std::uint64_t         size() const { return memcpy_.size; }

private:
    VkSubresourceHostMemcpySize memcpy_ = {};
    VkSubresourceLayout2        layout_ = {};
};

}

// IcdRoot::copy_memory_to_image
TEST(icd_host_copy, copy_memory_to_image_sends_a_memcpy_copy_as_the_plain_copy_it_equals)
{ CopyRig rig;
  VkImage image = VK_NULL_HANDLE;
  CHECK_EQ(rig.make_image(VK_IMAGE_USAGE_HOST_TRANSFER_BIT, image_host, image), VK_SUCCESS);
  std::uint8_t texels[16u * 8u * 4u] = {};
  VkMemoryToImageCopy upload = {};
  upload.sType = VK_STRUCTURE_TYPE_MEMORY_TO_IMAGE_COPY;
  upload.pHostPointer = texels;
  upload.imageSubresource = color_layer;
  upload.imageExtent = image_extent;
  VkCopyMemoryToImageInfo to_image = {};
  to_image.sType = VK_STRUCTURE_TYPE_COPY_MEMORY_TO_IMAGE_INFO;
  to_image.flags = VK_HOST_IMAGE_COPY_MEMCPY_EXT;
  to_image.dstImage = image;
  to_image.dstImageLayout = VK_IMAGE_LAYOUT_GENERAL;
  to_image.regionCount = 1u;
  to_image.pRegions = &upload;
  static_cast<void>(rig.entry<ToImage>("vkCopyMemoryToImageEXT")(rig.device(), &to_image));
  CHECK_EQ(rig.last_command(), static_cast<std::uint32_t>(kCmd_vkCopyMemoryToImageEXT));
  CHECK_EQ(rig.last_flags(), 0u);
  CHECK_EQ(to_image.flags, static_cast<VkHostImageCopyFlags>(VK_HOST_IMAGE_COPY_MEMCPY_EXT)); }

// IcdRoot::copy_image_to_memory
TEST(icd_host_copy, copy_image_to_memory_sends_a_memcpy_copy_as_the_plain_copy_it_equals)
{ CopyRig rig;
  VkImage image = VK_NULL_HANDLE;
  CHECK_EQ(rig.make_image(VK_IMAGE_USAGE_HOST_TRANSFER_BIT, image_host, image), VK_SUCCESS);
  std::uint8_t texels[16u * 8u * 4u] = {};
  VkImageToMemoryCopy download = {};
  download.sType = VK_STRUCTURE_TYPE_IMAGE_TO_MEMORY_COPY;
  download.pHostPointer = texels;
  download.imageSubresource = color_layer;
  download.imageExtent = image_extent;
  VkCopyImageToMemoryInfo to_memory = {};
  to_memory.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_MEMORY_INFO;
  to_memory.flags = VK_HOST_IMAGE_COPY_MEMCPY_EXT;
  to_memory.srcImage = image;
  to_memory.srcImageLayout = VK_IMAGE_LAYOUT_GENERAL;
  to_memory.regionCount = 1u;
  to_memory.pRegions = &download;
  static_cast<void>(rig.entry<ToMemory>("vkCopyImageToMemoryEXT")(rig.device(), &to_memory));
  CHECK_EQ(rig.last_command(), static_cast<std::uint32_t>(kCmd_vkCopyImageToMemoryEXT));
  CHECK_EQ(rig.last_flags(), 0u); }

// IcdRoot::copy_image_to_image
TEST(icd_host_copy, copy_image_to_image_sends_a_memcpy_copy_as_the_plain_copy_it_equals)
{ CopyRig rig;
  VkImage image = VK_NULL_HANDLE;
  CHECK_EQ(rig.make_image(VK_IMAGE_USAGE_HOST_TRANSFER_BIT, image_host, image), VK_SUCCESS);
  VkImageCopy2 whole = {};
  whole.sType = VK_STRUCTURE_TYPE_IMAGE_COPY_2;
  whole.srcSubresource = color_layer;
  whole.dstSubresource = color_layer;
  whole.extent = image_extent;
  VkCopyImageToImageInfo between = {};
  between.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_IMAGE_INFO;
  between.flags = VK_HOST_IMAGE_COPY_MEMCPY_EXT;
  between.srcImage = image;
  between.srcImageLayout = VK_IMAGE_LAYOUT_GENERAL;
  between.dstImage = image;
  between.dstImageLayout = VK_IMAGE_LAYOUT_GENERAL;
  between.regionCount = 1u;
  between.pRegions = &whole;
  static_cast<void>(rig.entry<Between>("vkCopyImageToImageEXT")(rig.device(), &between));
  CHECK_EQ(rig.last_command(), static_cast<std::uint32_t>(kCmd_vkCopyImageToImageEXT));
  CHECK_EQ(rig.last_flags(), 0u); }

TEST(icd_host_copy, a_missing_copy_info_is_answered_without_reaching_the_host)
{ CopyRig             rig;
  const std::uint32_t commands = rig.rig().kmt().commands();
  CHECK_EQ(rig.entry<ToImage>("vkCopyMemoryToImageEXT")(rig.device(), nullptr), VK_ERROR_INITIALIZATION_FAILED);
  CHECK_EQ(rig.entry<ToMemory>("vkCopyImageToMemoryEXT")(rig.device(), nullptr), VK_ERROR_INITIALIZATION_FAILED);
  CHECK_EQ(rig.entry<Between>("vkCopyImageToImageEXT")(rig.device(), nullptr), VK_ERROR_INITIALIZATION_FAILED);
  CHECK_EQ(rig.rig().kmt().commands(), commands); }

TEST(icd_host_copy, a_memcpy_size_is_the_guest_s_tightly_packed_one)
{ CopyRig rig;
  VkImage image = VK_NULL_HANDLE;
  VkImage sampled = VK_NULL_HANDLE;
  CHECK_EQ(rig.make_image(VK_IMAGE_USAGE_HOST_TRANSFER_BIT, image_host, image), VK_SUCCESS);
  CHECK_EQ(rig.make_image(VK_IMAGE_USAGE_SAMPLED_BIT, image_host + 1u, sampled), VK_SUCCESS);
  VkImageSubresource2 level = {};
  level.sType = VK_STRUCTURE_TYPE_IMAGE_SUBRESOURCE_2;
  level.imageSubresource = VkImageSubresource{VK_IMAGE_ASPECT_COLOR_BIT, 1u, 0u};
  const char *const names[] = {"vkGetImageSubresourceLayout2EXT", "vkGetImageSubresourceLayout2KHR"};
  const std::uint32_t ids[] = {kCmd_vkGetImageSubresourceLayout2EXT, kCmd_vkGetImageSubresourceLayout2KHR};
  for (std::uint32_t at = 0u; at < 2u; at++) {
      Asked question;
      rig.rig().host().vk_result(VK_SUCCESS);
      rig.entry<Layout2>(names[at])(rig.device(), image, &level, question.layout());
      CHECK_EQ(rig.last_command(), ids[at]);
      CHECK_EQ(question.size(), 8u * 4u * 4u);
      Asked untouched;
      rig.rig().host().vk_result(VK_SUCCESS);
      rig.entry<Layout2>(names[at])(rig.device(), sampled, &level, untouched.layout());
      CHECK_EQ(untouched.size(), unset);
      const std::uint32_t sent = rig.rig().kmt().commands();
      rig.entry<Layout2>(names[at])(rig.device(), image, nullptr, untouched.layout());
      CHECK_EQ(rig.rig().kmt().commands(), sent);
      CHECK_EQ(untouched.size(), unset);
  }
  const VkImageCreateInfo create = host_image(VK_IMAGE_USAGE_HOST_TRANSFER_BIT);
  VkDeviceImageSubresourceInfo info = {};
  info.sType = VK_STRUCTURE_TYPE_DEVICE_IMAGE_SUBRESOURCE_INFO;
  info.pCreateInfo = &create;
  info.pSubresource = &level;
  Asked by_create;
  rig.rig().host().vk_result(VK_SUCCESS);
  rig.entry<DeviceLayout>("vkGetDeviceImageSubresourceLayoutKHR")(rig.device(), &info, by_create.layout());
  CHECK_EQ(rig.last_command(), static_cast<std::uint32_t>(kCmd_vkGetDeviceImageSubresourceLayoutKHR));
  CHECK_EQ(by_create.size(), 8u * 4u * 4u);
  info.pSubresource = nullptr;
  Asked no_level;
  const std::uint32_t before_no_level = rig.rig().kmt().commands();
  rig.entry<DeviceLayout>("vkGetDeviceImageSubresourceLayoutKHR")(rig.device(), &info, no_level.layout());
  CHECK_EQ(rig.rig().kmt().commands(), before_no_level);
  CHECK_EQ(no_level.size(), unset);
  rig.entry<DestroyImage>("vkDestroyImage")(rig.device(), image, nullptr);
  Asked forgotten;
  rig.rig().host().vk_result(VK_SUCCESS);
  rig.entry<Layout2>("vkGetImageSubresourceLayout2EXT")(rig.device(), image, &level, forgotten.layout());
  CHECK_EQ(forgotten.size(), unset);
  CHECK_EQ(IcdRootProbe::memcpy_images(rig.rig().root()), 0u); }

TEST(icd_host_copy, a_device_destroyed_forgets_its_images_sizes)
{ CopyRig rig;
  VkImage image = VK_NULL_HANDLE;
  CHECK_EQ(rig.make_image(VK_IMAGE_USAGE_HOST_TRANSFER_BIT, image_host, image), VK_SUCCESS);
  CHECK_EQ(IcdRootProbe::memcpy_images(rig.rig().root()), 1u);
  rig.entry<DestroyDevice>("vkDestroyDevice")(rig.device(), nullptr);
  CHECK_EQ(IcdRootProbe::memcpy_images(rig.rig().root()), 0u);
  CHECK(rig.rig().root().invariants_hold()); }

// Each allocation of the create is failed in turn, so the one after the copy record is among them.
TEST(icd_host_copy, an_image_that_cannot_be_recorded_is_destroyed_and_left_in_no_table)
{ bool made = false;
  for (std::uint32_t nth = 1u; nth < 16u && !made; nth++) {
      CopyRig rig;
      VkImage image = VK_NULL_HANDLE;
      const VkImageCreateInfo create = host_image(VK_IMAGE_USAGE_HOST_TRANSFER_BIT);
      rig.rig().host().vk_handle(0, image_host);
      rig.rig().platform().fail_allocation_at(nth);
      const VkResult result = rig.entry<CreateImage>("vkCreateImage")(rig.device(), &create, nullptr, &image);
      made = result == VK_SUCCESS;
      if (made) continue;
      CHECK(image == VK_NULL_HANDLE);
      CHECK_EQ(IcdRootProbe::memcpy_images(rig.rig().root()), 0u);
      CHECK_EQ(IcdRootProbe::copy_images(rig.rig().root()), 0u);
  }
  CHECK(made); }
