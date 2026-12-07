#include "harness/framework/test_registry.hpp"
#include "harness/guest/mock_kmt.hpp"
#include "harness/guest/scripted_host.hpp"
#include "harness/icd/icd_rig.hpp"
#include "harness/icd/scripted_vulkan_device.hpp"
#include "core/trace/state_writer.hpp"
#include "icd/vulkan/icd_entry_lookup.hpp"
#include "icd/vulkan/presentation.hpp"
#include "icd/vulkan/surface_properties.hpp"
#include "icd/vulkan/win32_surface_create_record.hpp"

#include <cstdint>
#include <cstring>

namespace av {
struct KeyedSlotsProbe {
    template <typename Key, typename Entry>
    static void corrupt_free_count(KeyedSlots<Key, Entry> &table, std::uint32_t count) { table.free_count_ = count; }
};

}

namespace av::icd {
struct SurfaceTableProbe {
    static void strip_the_instance(SurfaceTable &table)
    {
        table.slots_.at(table.slots_.next_live(0u))->instance_ = VK_NULL_HANDLE;
    }
};

struct SwapchainProbe {
    static void hold_past_the_count(Swapchain &chain) { chain.holders_[chain.count_] = Swapchain::Holder::application; }
    static void repair(Swapchain &chain) { chain.holders_[chain.count_] = Swapchain::Holder::none; }
};

struct PresentationProbe {
    static void miscount_chains(Presentation &wsi, std::uint32_t count)
    {
        KeyedSlotsProbe::corrupt_free_count(wsi.swapchains_, count);
    }
    static void forget_a_chain(Presentation &wsi, std::uint64_t &key, Swapchain *&chain)
    {
        key = 0u;
        chain = nullptr;
        wsi.swapchains_.for_each([&key, &chain](std::uint64_t handle, Swapchain *const &held) {
            key = handle;
            chain = held;
        });
        static_cast<void>(wsi.swapchains_.erase(key));
    }
    static void forget_key(Presentation &wsi, std::uint64_t key) { static_cast<void>(wsi.swapchains_.erase(key)); }
    static void remember_a_chain(Presentation &wsi, std::uint64_t key, Swapchain *chain)
    {
        std::uint32_t slot = 0u;
        static_cast<void>(wsi.swapchains_.insert(key, chain, slot));
    }
    static void repair_swapchains(Presentation &wsi)
    {
        wsi.swapchains_.for_each([](uint64_t, Swapchain *const &chain) { SwapchainProbe::repair(*chain); });
    }
    static void orphan_a_surface(Presentation &wsi) { SurfaceTableProbe::strip_the_instance(wsi.surfaces_); }
    static void break_a_swapchain(Presentation &wsi)
    {
        wsi.swapchains_.for_each([](uint64_t, Swapchain *const &chain) { SwapchainProbe::hold_past_the_count(*chain); });
    }
};

}

using av::IcdRig;
using av::ScriptedHost;
using av::ScriptedVulkanDevice;
using av::icd::Presentation;
using av::icd::SurfaceProperties;
using av::icd::PresentationProbe;
using av::icd::Win32SurfaceCreateRecord;
using av::icd::win32_surface_create_info;

namespace {

using CreateDevice = VkResult (*)(VkPhysicalDevice, const VkDeviceCreateInfo *, const VkAllocationCallbacks *,
                                  VkDevice *);

constexpr std::uint32_t width = 4u;
constexpr std::uint32_t height = 2u;
constexpr std::uint32_t images = 2u;

void *as_window(std::uintptr_t number) { return reinterpret_cast<void *>(number); }

VkSwapchainCreateInfoKHR create_info(VkSurfaceKHR surface)
{ VkSwapchainCreateInfoKHR info = {};
  info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
  info.surface = surface;
  info.minImageCount = images;
  info.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
  info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  info.imageExtent = {width, height};
  info.imageArrayLayers = 1u;
  info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  info.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
  info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
  info.clipped = VK_TRUE;
  return info; }

class PresentationRig {
public:
    PresentationRig()
        : wsi_(rig_.platform(), rig_.kmt(), rig_.windows(), rig_.chains(), rig_.lines(), rig_.root(), host_,
               rig_.present_thread(), rig_.handed(), rig_.shown(), rig_.present_lock(), rig_.tables_lock())
    { instance_ = rig_.create_instance();
      physical_ = rig_.physical_device(instance_);
      VkDeviceCreateInfo info = {};
      info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
      rig_.host().vk_handle(0, ScriptedHost::vk_device);
      CHECK_EQ(rig_.entry<CreateDevice>(instance_, "vkCreateDevice")(physical_, &info, nullptr, &device_), VK_SUCCESS);
      rig_.windows().add_dc(as_window(0x20u), window(), width, height);
      Win32SurfaceCreateRecord surface = {};
      surface.type_ = win32_surface_create_info;
      surface.window_ = window();
      CHECK_EQ(wsi_.create_surface(instance_, &surface, &surface_), VK_SUCCESS); }
    ~PresentationRig() { rig_.destroy_instance(instance_); }

    IcdRig               &rig() { return rig_; }
    Presentation         &wsi() { return wsi_; }
    ScriptedVulkanDevice &host() { return host_; }
    VkInstance            instance() const { return instance_; }
    VkDevice              device() const { return device_; }
    VkSurfaceKHR          surface() const { return surface_; }
    void                 *window() { return as_window(0x10u); }

    void pump() { rig_.present_thread().run_until_done(); }

    VkSwapchainKHR create(const VkSwapchainCreateInfoKHR &info)
    { VkSwapchainKHR swapchain = VK_NULL_HANDLE;
      CHECK_EQ(wsi_.create_swapchain(device_, &info, &swapchain), VK_SUCCESS);
      return swapchain; }

private:
    IcdRig               rig_;
    ScriptedVulkanDevice host_;
    Presentation         wsi_;
    VkInstance           instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice     physical_ = VK_NULL_HANDLE;
    VkDevice             device_ = VK_NULL_HANDLE;
    VkSurfaceKHR         surface_ = VK_NULL_HANDLE;
};

}

TEST(icd_presentation, a_swapchain_presents_its_frame_on_the_window)
{ PresentationRig rig;
  const VkSwapchainKHR swapchain = rig.create(create_info(rig.surface()));
  CHECK(swapchain != VK_NULL_HANDLE);
  CHECK(reinterpret_cast<const av::icd::Swapchain *>(swapchain)->invariants_hold());
  CHECK_EQ(rig.wsi().swapchains(), 1u);
  CHECK(rig.wsi().invariants_hold());
  std::uint32_t count = 0u;
  CHECK_EQ(rig.wsi().swapchain_images(rig.device(), swapchain, &count, nullptr), VK_SUCCESS);
  CHECK_EQ(count, images);
  VkImage made[images] = {};
  CHECK_EQ(rig.wsi().swapchain_images(rig.device(), swapchain, &count, made), VK_SUCCESS);
  std::uint32_t index = 9u;
  CHECK_EQ(rig.wsi().acquire(rig.device(), swapchain, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &index), VK_SUCCESS);
  CHECK_EQ(index, 0u);
  rig.host().paint(made[index], 0x81u, 0x82u, 0x83u, 0xFFu);
  VkPresentInfoKHR present = {};
  present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  present.swapchainCount = 1u;
  present.pSwapchains = &swapchain;
  present.pImageIndices = &index;
  CHECK_EQ(rig.wsi().present(rig.host().queue(), &present), VK_SUCCESS);
  rig.pump();
  CHECK_EQ(rig.rig().windows().blits(), 1u);
  CHECK_EQ(rig.rig().windows().last_blit_bytes()[0], 0x81u);
  CHECK_EQ(rig.rig().windows().last_blit_bytes()[3], 0xFFu);
  rig.wsi().destroy_swapchain(rig.device(), swapchain);
  CHECK_EQ(rig.wsi().swapchains(), 0u);
  CHECK(rig.wsi().invariants_hold()); }

TEST(icd_presentation, the_entries_a_swapchain_calls_are_the_icd_s_own)
{ PresentationRig rig;
  av::icd::IcdEntryLookup lookup(rig.rig().root());
  CHECK(lookup.entry("vkCreateImage") ==
        rig.rig().root().instance_proc_addr(rig.instance(), "vkCreateImage"));
  CHECK(lookup.entry("vkQueueSubmit") != nullptr);
  CHECK(lookup.entry("vkCmdCopyImageToBuffer") != nullptr);
  CHECK(lookup.entry("vkNotAnEntryPoint") == nullptr); }

TEST(icd_presentation, a_swapchain_needs_this_driver_s_own_device_and_surface)
{ PresentationRig rig;
  VkSwapchainKHR swapchain = reinterpret_cast<VkSwapchainKHR>(0x1u);
  const VkSwapchainCreateInfoKHR info = create_info(rig.surface());
  int stack = 0;
  CHECK_EQ(rig.wsi().create_swapchain(reinterpret_cast<VkDevice>(&stack), &info, &swapchain),
           VK_ERROR_INITIALIZATION_FAILED);
  CHECK(swapchain == VK_NULL_HANDLE);
  CHECK_EQ(rig.wsi().create_swapchain(rig.device(), nullptr, &swapchain), VK_ERROR_INITIALIZATION_FAILED);
  const VkSwapchainCreateInfoKHR nowhere = create_info(reinterpret_cast<VkSurfaceKHR>(0x40u));
  CHECK_EQ(rig.wsi().create_swapchain(rig.device(), &nowhere, &swapchain), VK_ERROR_SURFACE_LOST_KHR);
  VkSwapchainCreateInfoKHR mailbox = info;
  mailbox.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
  CHECK_EQ(rig.wsi().create_swapchain(rig.device(), &mailbox, &swapchain), VK_ERROR_INITIALIZATION_FAILED);
  CHECK_EQ(rig.wsi().swapchains(), 0u);
  CHECK(rig.wsi().invariants_hold()); }

TEST(icd_presentation, swapchains_are_kept_as_far_as_the_host_has_images_and_one_that_needs_memory_leaves_nothing)
{ { PresentationRig rig;
    const VkSwapchainCreateInfoKHR info = create_info(rig.surface());
    constexpr std::uint32_t        many = ScriptedVulkanDevice::max_images / images;
    VkSwapchainKHR                 made[many] = {};
    for (std::uint32_t index = 0u; index < many; index++) made[index] = rig.create(info);
    CHECK_EQ(rig.wsi().swapchains(), many);
    CHECK(rig.wsi().invariants_hold());
    rig.wsi().destroy_swapchain(rig.device(), made[0]);
    CHECK_EQ(rig.wsi().swapchains(), many - 1u);
    CHECK(rig.wsi().invariants_hold()); }

  bool refused_somewhere = false;
  for (std::uint32_t failing = 1u; failing <= 10u; failing++) {
      PresentationRig                rig;
      const VkSwapchainCreateInfoKHR info = create_info(rig.surface());
      VkSwapchainKHR                 made = reinterpret_cast<VkSwapchainKHR>(0x1u);
      rig.rig().platform().fail_allocation_at(failing);
      const VkResult result = rig.wsi().create_swapchain(rig.device(), &info, &made);
      rig.rig().platform().fail_allocation_at(0u);
      CHECK(rig.wsi().invariants_hold());
      if (result == VK_SUCCESS) {
          CHECK_EQ(rig.wsi().swapchains(), 1u);
          continue;
      }
      refused_somewhere = true;
      CHECK(made == VK_NULL_HANDLE);
      CHECK_EQ(rig.wsi().swapchains(), 0u);
      CHECK_EQ(rig.host().images(), 0u);
  }
  CHECK(refused_somewhere); }

TEST(icd_presentation, the_old_swapchain_a_recreation_names_is_retired)
{ PresentationRig rig;
  const VkSwapchainKHR first = rig.create(create_info(rig.surface()));
  VkSwapchainCreateInfoKHR again = create_info(rig.surface());
  again.oldSwapchain = first;
  const VkSwapchainKHR second = rig.create(again);
  CHECK(second != first);
  CHECK_EQ(rig.wsi().swapchains(), 2u);
  std::uint32_t index = 9u;
  CHECK_EQ(rig.wsi().acquire(rig.device(), first, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &index), VK_ERROR_OUT_OF_DATE_KHR);
  CHECK_EQ(rig.wsi().acquire(rig.device(), second, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &index), VK_SUCCESS);
  rig.wsi().destroy_swapchain(rig.device(), first);
  CHECK_EQ(rig.wsi().swapchains(), 1u);
  CHECK(rig.wsi().invariants_hold()); }

TEST(icd_presentation, the_old_swapchain_is_retired_even_when_its_recreation_fails)
{ PresentationRig rig;
  const VkSwapchainKHR first = rig.create(create_info(rig.surface()));
  VkSwapchainCreateInfoKHR again = create_info(rig.surface());
  again.oldSwapchain = first;
  again.imageArrayLayers = 2u;
  VkSwapchainKHR second = VK_NULL_HANDLE;
  CHECK_EQ(rig.wsi().create_swapchain(rig.device(), &again, &second), VK_ERROR_INITIALIZATION_FAILED);
  CHECK(second == VK_NULL_HANDLE);
  std::uint32_t index = 9u;
  CHECK_EQ(rig.wsi().acquire(rig.device(), first, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &index), VK_ERROR_OUT_OF_DATE_KHR);
  CHECK_EQ(rig.wsi().swapchains(), 1u); }

TEST(icd_presentation, a_swapchain_this_driver_did_not_make_is_out_of_date_or_refused)
{ PresentationRig rig;
  const VkSwapchainKHR swapchain = rig.create(create_info(rig.surface()));
  const VkSwapchainKHR nowhere = reinterpret_cast<VkSwapchainKHR>(0x50u);
  std::uint32_t count = 1u;
  VkImage image = VK_NULL_HANDLE;
  CHECK_EQ(rig.wsi().swapchain_images(rig.device(), nowhere, &count, &image), VK_ERROR_INITIALIZATION_FAILED);
  std::uint32_t index = 9u;
  CHECK_EQ(rig.wsi().acquire(rig.device(), nowhere, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &index), VK_ERROR_OUT_OF_DATE_KHR);
  int stack = 0;
  VkDevice other = reinterpret_cast<VkDevice>(&stack);
  CHECK_EQ(rig.wsi().acquire(other, swapchain, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &index), VK_ERROR_OUT_OF_DATE_KHR);
  rig.wsi().destroy_swapchain(other, swapchain);
  rig.wsi().destroy_swapchain(rig.device(), nowhere);
  CHECK_EQ(rig.wsi().swapchains(), 1u);
  CHECK(rig.wsi().invariants_hold()); }

TEST(icd_presentation, a_present_of_several_swapchains_answers_the_worst_result)
{ PresentationRig rig;
  const VkSwapchainKHR first = rig.create(create_info(rig.surface()));
  const VkSwapchainKHR second = rig.create(create_info(rig.surface()));
  const VkSwapchainKHR chains[] = {first, second, reinterpret_cast<VkSwapchainKHR>(0x60u)};
  std::uint32_t indices[3] = {0u, 0u, 0u};
  for (std::uint32_t index = 0u; index < 2u; index++)
      CHECK_EQ(rig.wsi().acquire(rig.device(), chains[index], 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &indices[index]), VK_SUCCESS);
  VkResult results[3] = {VK_SUCCESS, VK_SUCCESS, VK_SUCCESS};
  VkPresentInfoKHR present = {};
  present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  present.swapchainCount = 3u;
  present.pSwapchains = chains;
  present.pImageIndices = indices;
  present.pResults = results;
  CHECK_EQ(rig.wsi().present(rig.host().queue(), &present), VK_ERROR_OUT_OF_DATE_KHR);
  rig.pump();
  CHECK_EQ(results[0], VK_SUCCESS);
  CHECK_EQ(results[1], VK_SUCCESS);
  CHECK_EQ(results[2], VK_ERROR_OUT_OF_DATE_KHR);
  CHECK_EQ(rig.rig().windows().blits(), 2u);
  CHECK(rig.wsi().invariants_hold()); }

TEST(icd_presentation, the_present_s_semaphores_are_waited_on_once_ahead_of_every_swapchain_s_copy)
{ PresentationRig rig;
  const VkSwapchainKHR first = rig.create(create_info(rig.surface()));
  const VkSwapchainKHR second = rig.create(create_info(rig.surface()));
  const VkSwapchainKHR chains[] = {first, second};
  std::uint32_t indices[2] = {0u, 0u};
  for (std::uint32_t index = 0u; index < 2u; index++)
      CHECK_EQ(rig.wsi().acquire(rig.device(), chains[index], 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &indices[index]), VK_SUCCESS);
  const VkSemaphore waits[] = {reinterpret_cast<VkSemaphore>(0x700u), reinterpret_cast<VkSemaphore>(0x708u)};
  VkPresentInfoKHR present = {};
  present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  present.waitSemaphoreCount = 2u;
  present.pWaitSemaphores = waits;
  present.swapchainCount = 2u;
  present.pSwapchains = chains;
  present.pImageIndices = indices;
  CHECK_EQ(rig.wsi().present(rig.host().queue(), &present), VK_SUCCESS);
  CHECK_EQ(rig.host().submits(), 3u);
  CHECK_EQ(rig.host().submitted(0u).waits, 2u);
  CHECK_EQ(rig.host().submitted(0u).commands, 0u);
  CHECK(rig.host().submitted(0u).first_wait == waits[0]);
  CHECK(rig.host().submitted(0u).last_wait == waits[1]);
  for (std::uint32_t copy = 1u; copy < 3u; copy++) {
      CHECK_EQ(rig.host().submitted(copy).waits, 0u);
      CHECK_EQ(rig.host().submitted(copy).commands, 1u);
  } }

TEST(icd_presentation, a_present_with_more_semaphores_than_one_submission_carries_waits_on_all_of_them)
{ PresentationRig rig;
  const VkSwapchainKHR swapchain = rig.create(create_info(rig.surface()));
  std::uint32_t index = 9u;
  CHECK_EQ(rig.wsi().acquire(rig.device(), swapchain, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &index), VK_SUCCESS);
  VkSemaphore waits[19] = {};
  for (std::uint32_t at = 0u; at < 19u; at++) waits[at] = reinterpret_cast<VkSemaphore>(0x1000u + at * 8u);
  VkPresentInfoKHR present = {};
  present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  present.waitSemaphoreCount = 19u;
  present.pWaitSemaphores = waits;
  present.swapchainCount = 1u;
  present.pSwapchains = &swapchain;
  present.pImageIndices = &index;
  CHECK_EQ(rig.wsi().present(rig.host().queue(), &present), VK_SUCCESS);
  CHECK_EQ(rig.host().submits(), 4u);
  const std::uint32_t chunks[] = {8u, 8u, 3u};
  std::uint32_t       seen = 0u;
  for (std::uint32_t at = 0u; at < 3u; at++) {
      CHECK_EQ(rig.host().submitted(at).waits, chunks[at]);
      CHECK_EQ(rig.host().submitted(at).commands, 0u);
      CHECK(rig.host().submitted(at).first_wait == waits[seen]);
      seen += chunks[at];
      CHECK(rig.host().submitted(at).last_wait == waits[seen - 1u]);
  }
  CHECK_EQ(rig.host().submitted(3u).waits, 0u);
  CHECK_EQ(rig.host().submitted(3u).commands, 1u); }

TEST(icd_presentation, a_present_that_fails_still_waits_on_its_semaphores)
{ PresentationRig rig;
  const VkSwapchainKHR swapchain = rig.create(create_info(rig.surface()));
  const VkSwapchainKHR other = rig.create(create_info(rig.surface()));
  std::uint32_t index = 9u;
  CHECK_EQ(rig.wsi().acquire(rig.device(), swapchain, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &index), VK_SUCCESS);
  std::uint32_t other_index = 9u;
  CHECK_EQ(rig.wsi().acquire(rig.device(), other, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &other_index), VK_SUCCESS);
  const VkSemaphore waits[] = {reinterpret_cast<VkSemaphore>(0x700u)};
  const VkSwapchainKHR nowhere = reinterpret_cast<VkSwapchainKHR>(0x60u);
  VkPresentInfoKHR present = {};
  present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  present.waitSemaphoreCount = 1u;
  present.pWaitSemaphores = waits;
  present.swapchainCount = 1u;
  present.pSwapchains = &nowhere;
  present.pImageIndices = &index;
  CHECK_EQ(rig.wsi().present(rig.host().queue(), &present), VK_ERROR_OUT_OF_DATE_KHR);
  CHECK_EQ(rig.host().submits(), 1u);
  CHECK(rig.host().submitted(0u).first_wait == waits[0]);
  rig.rig().windows().resize(rig.window(), width + 1u, height);
  present.pSwapchains = &swapchain;
  CHECK_EQ(rig.wsi().present(rig.host().queue(), &present), VK_ERROR_OUT_OF_DATE_KHR);
  CHECK_EQ(rig.host().submits(), 2u);
  CHECK_EQ(rig.host().submitted(1u).waits, 1u);
  CHECK_EQ(rig.host().submitted(1u).commands, 0u);
  rig.rig().windows().close_window(rig.window());
  present.pSwapchains = &other;
  present.pImageIndices = &other_index;
  CHECK_EQ(rig.wsi().present(rig.host().queue(), &present), VK_ERROR_SURFACE_LOST_KHR);
  CHECK_EQ(rig.host().submits(), 3u);
  CHECK_EQ(rig.host().submitted(2u).waits, 1u);
  CHECK(rig.wsi().invariants_hold()); }

TEST(icd_presentation, a_present_whose_semaphores_cannot_be_waited_on_presents_nothing_and_says_why)
{ PresentationRig rig;
  const VkSwapchainKHR swapchain = rig.create(create_info(rig.surface()));
  std::uint32_t index = 9u;
  CHECK_EQ(rig.wsi().acquire(rig.device(), swapchain, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &index), VK_SUCCESS);
  const VkSemaphore waits[] = {reinterpret_cast<VkSemaphore>(0x700u)};
  VkResult result = VK_SUCCESS;
  VkPresentInfoKHR present = {};
  present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  present.waitSemaphoreCount = 1u;
  present.pWaitSemaphores = waits;
  present.swapchainCount = 1u;
  present.pSwapchains = &swapchain;
  present.pImageIndices = &index;
  present.pResults = &result;
  rig.host().refuse("vkQueueSubmit", 1u, VK_ERROR_DEVICE_LOST);
  CHECK_EQ(rig.wsi().present(rig.host().queue(), &present), VK_ERROR_DEVICE_LOST);
  CHECK_EQ(result, VK_ERROR_DEVICE_LOST);
  CHECK_EQ(rig.host().submits(), 0u);
  CHECK_EQ(rig.host().image_copies() + rig.host().copies(), 0u);
  CHECK(rig.wsi().invariants_hold()); }

TEST(icd_presentation, acquiring_through_the_second_entry_holds_the_image_the_first_entry_would)
{ PresentationRig rig;
  const VkSwapchainKHR swapchain = rig.create(create_info(rig.surface()));
  VkAcquireNextImageInfoKHR info = {};
  info.sType = VK_STRUCTURE_TYPE_ACQUIRE_NEXT_IMAGE_INFO_KHR;
  info.swapchain = swapchain;
  info.timeout = 0u;
  info.deviceMask = 1u;
  std::uint32_t index = 9u;
  CHECK_EQ(rig.wsi().acquire2(rig.device(), &info, &index), VK_SUCCESS);
  CHECK_EQ(index, 0u);
  std::uint32_t next = 9u;
  CHECK_EQ(rig.wsi().acquire2(rig.device(), &info, &next), VK_SUCCESS);
  CHECK_EQ(next, 1u);
  CHECK_EQ(rig.wsi().acquire2(rig.device(), &info, &next), VK_NOT_READY);
  VkPresentInfoKHR present = {};
  present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  present.swapchainCount = 1u;
  present.pSwapchains = &swapchain;
  present.pImageIndices = &index;
  CHECK_EQ(rig.wsi().present(rig.host().queue(), &present), VK_SUCCESS);
  info.swapchain = reinterpret_cast<VkSwapchainKHR>(0x60u);
  CHECK_EQ(rig.wsi().acquire2(rig.device(), &info, &next), VK_ERROR_OUT_OF_DATE_KHR);
  CHECK(rig.wsi().invariants_hold()); }

TEST(icd_presentation, a_single_device_presents_its_own_images_locally_on_every_surface_it_knows)
{ PresentationRig rig;
  VkDeviceGroupPresentCapabilitiesKHR capabilities = {};
  capabilities.sType = VK_STRUCTURE_TYPE_DEVICE_GROUP_PRESENT_CAPABILITIES_KHR;
  capabilities.presentMask[3] = 7u;
  CHECK_EQ(rig.wsi().group_capabilities(&capabilities), VK_SUCCESS);
  CHECK_EQ(capabilities.presentMask[0], 1u);
  CHECK_EQ(capabilities.presentMask[3], 0u);
  CHECK_EQ(capabilities.modes, static_cast<VkDeviceGroupPresentModeFlagsKHR>(VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR));
  VkDeviceGroupPresentModeFlagsKHR modes = 0u;
  CHECK_EQ(rig.wsi().group_modes(rig.surface(), &modes), VK_SUCCESS);
  CHECK_EQ(modes, static_cast<VkDeviceGroupPresentModeFlagsKHR>(VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR));
  CHECK_EQ(rig.wsi().group_modes(reinterpret_cast<VkSurfaceKHR>(0x40u), &modes), VK_ERROR_SURFACE_LOST_KHR);
  CHECK_EQ(modes, 0u); }

TEST(icd_presentation, a_surface_s_one_present_rectangle_is_its_whole_window)
{ PresentationRig rig;
  std::uint32_t count = 0u;
  CHECK_EQ(rig.wsi().present_rectangles(rig.surface(), &count, nullptr), VK_SUCCESS);
  CHECK_EQ(count, 1u);
  VkRect2D rectangle = {{5, 5}, {1u, 1u}};
  CHECK_EQ(rig.wsi().present_rectangles(rig.surface(), &count, &rectangle), VK_SUCCESS);
  CHECK_EQ(count, 1u);
  CHECK_EQ(rectangle.offset.x, 0);
  CHECK_EQ(rectangle.offset.y, 0);
  CHECK_EQ(rectangle.extent.width, width);
  CHECK_EQ(rectangle.extent.height, height);
  count = 0u;
  CHECK_EQ(rig.wsi().present_rectangles(rig.surface(), &count, &rectangle), VK_INCOMPLETE);
  CHECK_EQ(count, 0u);
  rig.rig().windows().resize(rig.window(), 0u, 0u);
  count = 1u;
  CHECK_EQ(rig.wsi().present_rectangles(rig.surface(), &count, &rectangle), VK_SUCCESS);
  CHECK_EQ(rectangle.extent.width, 0u); }

TEST(icd_presentation, a_device_that_goes_takes_its_swapchains)
{ PresentationRig rig;
  static_cast<void>(rig.create(create_info(rig.surface())));
  CHECK_EQ(rig.wsi().swapchains(), 1u);
  CHECK_EQ(rig.host().images(), images);
  int stack = 0;
  rig.wsi().forget_device(reinterpret_cast<VkDevice>(&stack));
  CHECK_EQ(rig.wsi().swapchains(), 1u);
  rig.wsi().forget_device(rig.device());
  CHECK_EQ(rig.wsi().swapchains(), 0u);
  CHECK_EQ(rig.host().images(), 0u);
  CHECK(rig.wsi().invariants_hold()); }

TEST(icd_presentation, its_report_names_the_surfaces_and_each_swapchain_s_presents)
{ PresentationRig rig;
  const VkSwapchainKHR swapchain = rig.create(create_info(rig.surface()));
  std::uint32_t index = 0u;
  CHECK_EQ(rig.wsi().acquire(rig.device(), swapchain, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &index), VK_SUCCESS);
  VkPresentInfoKHR present = {};
  present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  present.swapchainCount = 1u;
  present.pSwapchains = &swapchain;
  present.pImageIndices = &index;
  CHECK_EQ(rig.wsi().present(rig.host().queue(), &present), VK_SUCCESS);
  char text[512] = {};
  av::StateWriter writer(text, sizeof text);
  rig.wsi().report(writer);
  CHECK(std::strstr(text, "presentation/0") != nullptr);
  CHECK(std::strstr(text, "surfaces=1") != nullptr);
  CHECK(std::strstr(text, "swapchains=1") != nullptr);
  CHECK(std::strstr(text, "swapchain/0") != nullptr);
  CHECK(std::strstr(text, "presented=1") != nullptr); }

TEST(icd_presentation, its_invariants_refuse_a_swapchain_that_lost_one)
{ PresentationRig rig;
  static_cast<void>(rig.create(create_info(rig.surface())));
  CHECK(rig.wsi().invariants_hold());
  PresentationProbe::break_a_swapchain(rig.wsi());
  CHECK(!rig.wsi().invariants_hold()); }

TEST(icd_presentation, its_invariants_refuse_a_surface_no_instance_owns)
{ PresentationRig rig;
  CHECK(rig.wsi().invariants_hold());
  PresentationProbe::orphan_a_surface(rig.wsi());
  CHECK(!rig.wsi().invariants_hold()); }

TEST(icd_presentation, a_destroyed_swapchain_s_handle_answers_nothing)
{ PresentationRig rig;
  const VkSwapchainKHR live = rig.create(create_info(rig.surface()));
  const VkSwapchainKHR swapchain = rig.create(create_info(rig.surface()));
  rig.wsi().destroy_swapchain(rig.device(), swapchain);
  std::uint32_t index = 9u;
  CHECK_EQ(rig.wsi().acquire(rig.device(), swapchain, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &index), VK_ERROR_OUT_OF_DATE_KHR);
  std::uint32_t count = 0u;
  CHECK_EQ(rig.wsi().swapchain_images(rig.device(), swapchain, &count, nullptr), VK_ERROR_INITIALIZATION_FAILED);
  CHECK_EQ(rig.wsi().acquire(rig.device(), live, 0u, VK_NULL_HANDLE, VK_NULL_HANDLE, &index), VK_SUCCESS);
  const VkSwapchainKHR chains[] = {swapchain, live};
  std::uint32_t indices[2] = {0u, index};
  VkPresentInfoKHR present = {};
  present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  present.swapchainCount = 2u;
  present.pSwapchains = chains;
  present.pImageIndices = indices;
  CHECK_EQ(rig.wsi().present(rig.host().queue(), &present), VK_ERROR_OUT_OF_DATE_KHR);
  rig.pump();
  CHECK_EQ(rig.rig().windows().blits(), 1u); }

TEST(icd_presentation, its_invariants_see_every_swapchain_when_an_earlier_one_is_already_broken)
{ PresentationRig rig;
  static_cast<void>(rig.create(create_info(rig.surface())));
  static_cast<void>(rig.create(create_info(rig.surface())));
  CHECK(rig.wsi().invariants_hold());
  PresentationProbe::break_a_swapchain(rig.wsi());
  CHECK(!rig.wsi().invariants_hold());
  PresentationProbe::repair_swapchains(rig.wsi());
  CHECK(rig.wsi().invariants_hold()); }

TEST(icd_presentation, its_invariants_refuse_a_swapchain_the_table_lost_or_keeps_under_another_handle_or_miscounts)
{ PresentationRig rig;
  static_cast<void>(rig.create(create_info(rig.surface())));
  static_cast<void>(rig.create(create_info(rig.surface())));
  CHECK(rig.wsi().invariants_hold());
  std::uint64_t     key = 0u;
  av::icd::Swapchain *chain = nullptr;
  PresentationProbe::forget_a_chain(rig.wsi(), key, chain);
  CHECK(!rig.wsi().invariants_hold());
  PresentationProbe::remember_a_chain(rig.wsi(), key + 8u, chain);
  CHECK(!rig.wsi().invariants_hold());
  PresentationProbe::forget_key(rig.wsi(), key + 8u);
  PresentationProbe::remember_a_chain(rig.wsi(), key, chain);
  CHECK(rig.wsi().invariants_hold());
  PresentationProbe::miscount_chains(rig.wsi(), 5u);
  CHECK(!rig.wsi().invariants_hold());
  PresentationProbe::miscount_chains(rig.wsi(), 0u);
  CHECK(rig.wsi().invariants_hold()); }
