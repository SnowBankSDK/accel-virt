"""How the generated host dispatch reaches the commands the loader does not export: each extension command calls the
entry point its own device or instance resolved, so nothing one object resolved is used for another, and nothing
outlives the object it came from (VK-R1-02)."""
import sys
import unittest

from tool_run import ROOT

sys.path.insert(0, str(ROOT / "tools" / "codegen"))

from av_codegen.emit import server_backends  # noqa: E402
from av_codegen.ir import Command, CType, Param, Registry  # noqa: E402


def param(name, base, pointer_depth=0, is_const=False):
    return Param(name=name, type=CType(base=base, pointer_depth=pointer_depth, is_const=is_const))


def command(cmd_id, name, returns, *params, extension_only=False):
    return Command(name=name, return_type=CType(base=returns), params=list(params), cmd_id=cmd_id,
                   extension_only=extension_only)


def registry(*commands):
    reg = Registry()
    for cmd in commands:
        reg.commands[cmd.name] = cmd
    return reg


CREATE_INSTANCE = command(0, "vkCreateInstance", "VkResult",
                          param("pCreateInfo", "VkInstanceCreateInfo", 1, True),
                          param("pAllocator", "VkAllocationCallbacks", 1, True),
                          param("pInstance", "VkInstance", 1))
LOGIC_OP = command(4, "vkCmdSetLogicOpEXT", "void", param("commandBuffer", "VkCommandBuffer"),
                   param("logicOp", "VkLogicOp"), extension_only=True)
SAMPLE_GRID = command(2, "vkGetPhysicalDeviceMultisamplePropertiesEXT", "void",
                      param("physicalDevice", "VkPhysicalDevice"), param("samples", "VkSampleCountFlagBits"),
                      param("pMultisampleProperties", "VkMultisamplePropertiesEXT", 1), extension_only=True)
OPERATION_RESULT = command(3, "vkGetDeferredOperationResultKHR", "VkResult", param("device", "VkDevice"),
                           param("operation", "VkDeferredOperationKHR"), extension_only=True)
CONCURRENCY = command(1, "vkGetDeferredOperationMaxConcurrencyKHR", "uint32_t", param("device", "VkDevice"),
                      param("operation", "VkDeferredOperationKHR"), extension_only=True)
ACQUIRE = command(5, "vkAcquireNextImage2KHR", "VkResult", param("device", "VkDevice"),
                  param("pAcquireInfo", "VkAcquireNextImageInfoKHR", 1, True), param("pImageIndex", "uint32_t", 1),
                  extension_only=True)
ALL = (CREATE_INSTANCE, LOGIC_OP, SAMPLE_GRID, OPERATION_RESULT, CONCURRENCY, ACQUIRE)


def body_of(text, name):
    start = text.index(f" on_{name}(")
    return text[start:text.index("\n    }", start)]


class TheRealDispatch(unittest.TestCase):
    def setUp(self):
        self.text = server_backends._emit_real(registry(*ALL))

    def test_keeps_no_session_wide_instance_or_resolved_pointer(self):
        self.assertNotIn("instance_", self.text.replace("instance_entry", ""))
        self.assertNotIn("pfn_", self.text)
        self.assertNotIn("::vkGetInstanceProcAddr(", self.text)
        self.assertNotIn("::vkGetDeviceProcAddr(", self.text)

    def test_creating_an_instance_only_forwards_it(self):
        self.assertEqual(body_of(self.text, "vkCreateInstance").splitlines()[-1].strip(),
                         "return ::vkCreateInstance(pCreateInfo, nullptr, pInstance);")

    def test_a_device_level_command_calls_its_own_device_s_entry_point(self):
        self.assertIn("device_entry(reinterpret_cast<uint64_t>(commandBuffer), DeviceEntry::vkCmdSetLogicOpEXT)",
                      body_of(self.text, "vkCmdSetLogicOpEXT"))
        self.assertIn("device_entry(reinterpret_cast<uint64_t>(device), DeviceEntry::vkGetDeferredOperationResultKHR)",
                      body_of(self.text, "vkGetDeferredOperationResultKHR"))
        self.assertNotIn("instance_entry", body_of(self.text, "vkCmdSetLogicOpEXT"))

    def test_an_instance_level_command_calls_its_own_instance_s_entry_point(self):
        body = body_of(self.text, "vkGetPhysicalDeviceMultisamplePropertiesEXT")
        self.assertIn('instance_entry(reinterpret_cast<uint64_t>(physicalDevice), '
                      '"vkGetPhysicalDeviceMultisamplePropertiesEXT")', body)
        self.assertNotIn("device_entry", body)

    def test_a_command_its_object_lacks_is_reported_by_name_and_answers_device_lost_without_calling_anything(self):
        for name in ("vkGetDeferredOperationResultKHR", "vkGetDeferredOperationMaxConcurrencyKHR", "vkCmdSetLogicOpEXT",
                     "vkGetPhysicalDeviceMultisamplePropertiesEXT"):
            body = body_of(self.text, name)
            missing = body[body.index("if (resolved == nullptr) {"):]
            self.assertTrue(missing.splitlines()[1].strip() == f'unresolved("{name}");', name)
        self.assertIn("return VK_ERROR_DEVICE_LOST;", body_of(self.text, "vkGetDeferredOperationResultKHR"))
        self.assertNotIn("VK_ERROR_EXTENSION_NOT_PRESENT", self.text)
        self.assertIn("return uint32_t{};", body_of(self.text, "vkGetDeferredOperationMaxConcurrencyKHR"))
        self.assertIn("            return;", body_of(self.text, "vkCmdSetLogicOpEXT"))
        self.assertIn("resolved(commandBuffer, logicOp);", body_of(self.text, "vkCmdSetLogicOpEXT"))

    def test_the_owners_answer_through_hooks_the_backend_must_provide(self):
        self.assertIn("virtual PFN_vkVoidFunction device_entry(uint64_t handle, DeviceEntry entry) = 0;", self.text)
        self.assertIn("virtual PFN_vkVoidFunction instance_entry(uint64_t handle, const char* name) = 0;", self.text)
        self.assertIn("virtual void unresolved(const char* name) = 0;", self.text)

    def test_an_extension_command_without_an_owner_to_resolve_through_is_refused(self):
        for first in (param("pDevices", "VkDevice", 1, True), param("flags", "uint32_t")):
            ownerless = command(6, "vkOwnerlessEXT", "void", first, extension_only=True)
            with self.assertRaises(SystemExit):
                server_backends._emit_real(registry(CREATE_INSTANCE, ownerless))
        with self.assertRaises(SystemExit):
            server_backends._emit_real(registry(command(6, "vkNoParametersEXT", "void", extension_only=True)))


class TheDeviceEntries(unittest.TestCase):
    def setUp(self):
        self.text = server_backends._emit_device_entries(registry(*ALL))

    def test_list_the_device_level_extension_commands_in_command_order(self):
        enum = self.text[self.text.index("enum class DeviceEntry"):self.text.index("};")]
        self.assertEqual([line.strip().rstrip(",") for line in enum.splitlines()[1:]],
                         ["vkGetDeferredOperationMaxConcurrencyKHR", "vkGetDeferredOperationResultKHR",
                          "vkCmdSetLogicOpEXT", "vkAcquireNextImage2KHR"])
        self.assertIn("inline constexpr uint32_t kDeviceEntryCount = 4u;", self.text)

    def test_name_each_entry_in_the_same_order(self):
        names = self.text[self.text.index("kDeviceEntryNames"):]
        self.assertLess(names.index('"vkGetDeferredOperationMaxConcurrencyKHR"'),
                        names.index('"vkGetDeferredOperationResultKHR"'))
        self.assertLess(names.index('"vkGetDeferredOperationResultKHR"'), names.index('"vkCmdSetLogicOpEXT"'))
        self.assertLess(names.index('"vkCmdSetLogicOpEXT"'), names.index('"vkAcquireNextImage2KHR"'))

    def test_leave_out_core_and_instance_level_commands(self):
        self.assertNotIn("vkCreateInstance", self.text)
        self.assertNotIn("vkGetPhysicalDeviceMultisamplePropertiesEXT", self.text)


if __name__ == "__main__":
    unittest.main()
