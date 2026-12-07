#include "harness/framework/test_registry.hpp"
#include "icd/vulkan/device_command_gate.hpp"

using av::icd::DeviceCommandGate;

TEST(device_command_gate, a_device_with_no_extensions_admits_core_commands_and_the_driver_s_own_and_no_extension_s)
{ DeviceCommandGate gate;
  CHECK(gate.invariants_hold());
  const char *const core[] = {"vkCmdDraw", "vkCreateBuffer", "vkGetDeviceProcAddr", "vkAvLastKernelStatus",
                              "vkMapMemory", "vkQueueSubmit2"};
  for (const char *name : core) CHECK(gate.admits(name));
  const char *const extension[] = {"vkCmdBeginConditionalRenderingEXT", "vkCreateSwapchainKHR",
                                   "vkQueuePresentKHR", "vkAcquireNextImage2KHR", "vkGetMemoryWin32HandleKHR",
                                   "vkImportSemaphoreWin32HandleKHR", "vkGetBufferOpaqueCaptureDescriptorDataEXT",
                                   "vkCmdPushDescriptorSetWithTemplateKHR", "vkGetMemoryFdKHR"};
  for (const char *name : extension) CHECK(!gate.admits(name));
  CHECK(!gate.admits(nullptr)); }

TEST(device_command_gate, each_extension_enabled_admits_its_commands_and_one_of_several_is_enough)
{ DeviceCommandGate gate;
  const char *const names[] = {"VK_KHR_swapchain", "VK_EXT_conditional_rendering", "VK_KHR_external_memory_win32",
                               "VK_KHR_push_descriptor", nullptr, "VK_NOT_an_extension"};
  gate.enable(names, sizeof names / sizeof names[0]);
  CHECK(gate.invariants_hold());
  const char *const admitted[] = {"vkCreateSwapchainKHR", "vkQueuePresentKHR", "vkAcquireNextImage2KHR",
                                  "vkCmdBeginConditionalRenderingEXT", "vkGetMemoryWin32HandleKHR",
                                  "vkGetMemoryWin32HandlePropertiesKHR", "vkCmdPushDescriptorSetWithTemplateKHR",
                                  "vkCmdDraw"};
  for (const char *name : admitted) CHECK(gate.admits(name));
  const char *const refused[] = {"vkImportSemaphoreWin32HandleKHR", "vkGetBufferOpaqueCaptureDescriptorDataEXT",
                                 "vkGetMemoryFdKHR", "vkCmdBeginTransformFeedbackEXT"};
  for (const char *name : refused) CHECK(!gate.admits(name)); }

TEST(device_command_gate, enabling_again_forgets_what_was_enabled_before)
{ DeviceCommandGate gate;
  const char *const first[] = {"VK_KHR_swapchain", "VK_KHR_external_semaphore_win32", "VK_EXT_descriptor_buffer"};
  gate.enable(first, 3u);
  CHECK(gate.admits("vkCreateSwapchainKHR"));
  CHECK(gate.admits("vkGetSemaphoreWin32HandleKHR"));
  CHECK(gate.admits("vkGetSamplerOpaqueCaptureDescriptorDataEXT"));
  gate.enable(nullptr, 3u);
  CHECK(!gate.admits("vkCreateSwapchainKHR"));
  CHECK(!gate.admits("vkGetSemaphoreWin32HandleKHR"));
  CHECK(!gate.admits("vkGetSamplerOpaqueCaptureDescriptorDataEXT"));
  CHECK(gate.invariants_hold()); }
