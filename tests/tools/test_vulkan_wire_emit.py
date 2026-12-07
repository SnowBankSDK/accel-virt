"""What the Vulkan generator refuses to put on the wire, and how it lays out
what it does: a guest is untrusted, so nothing it sends may reach the host as
a pointer, a function, a handle the host never made or a chain it can make
as deep as it likes (feature 042)."""
import sys
import unittest
import xml.etree.ElementTree as ET

from tool_run import ROOT

sys.path.insert(0, str(ROOT / "tools" / "codegen"))

from av_codegen import lower  # noqa: E402
from av_codegen.emit import serialize  # noqa: E402
from av_codegen.ir import Command, CType, Handle, Param, Registry, Struct, StructMember  # noqa: E402
from av_codegen.profile import Profile  # noqa: E402

REGISTRY = """
<registry>
  <types>
    <type category="struct" name="VkPlain"><member><type>uint32_t</type> <name>value</name></member></type>
    <type category="struct" name="VkCallback">
      <member><type>VkStructureType</type> <name>sType</name></member>
      <member>const <type>void</type>* <name>pNext</name></member>
      <member><type>PFN_vkVoidFunction</type> <name>pfnCall</name></member>
    </type>
    <type category="struct" name="VkCallbackList">
      <member><type>VkStructureType</type> <name>sType</name></member>
      <member>const <type>void</type>* <name>pNext</name></member>
      <member><type>uint32_t</type> <name>count</name></member>
      <member len="count">const <type>VkCallback</type>* <name>pCallbacks</name></member>
    </type>
    <type category="struct" name="VkCoreInfo"/>
    <type category="struct" name="VkOfferedInfo"/>
    <type category="struct" name="VkOfferedInfoKHR" alias="VkOfferedInfo"/>
    <type category="struct" name="VkChainOnlyInfo"/>
    <type category="struct" name="VkNeverOfferedInfo"/>
    <type category="struct" name="VkWindowsInfo"/>
  </types>
  <feature api="vulkan" name="VK_VERSION_1_0"><require><type name="VkCoreInfo"/></require></feature>
  <feature api="vulkan" name="VK_VERSION_1_4"><require><type name="VkNeverOfferedInfo"/></require></feature>
  <extensions>
    <extension name="VK_KHR_offered" supported="vulkan"><require><type name="VkOfferedInfoKHR"/></require></extension>
    <extension name="VK_EXT_chain_only" supported="vulkan"><require><type name="VkChainOnlyInfo"/></require></extension>
    <extension name="VK_LUNARG_never" supported="vulkan"><require><type name="VkNeverOfferedInfo"/></require></extension>
    <extension name="VK_KHR_windows" supported="vulkan" platform="win32">
      <require><type name="VkWindowsInfo"/></require>
    </extension>
  </extensions>
</registry>
"""


def member(name, base, pointer_depth=0, fixed_dim=None, len_expr=None, values=(), object_type=None,
           api_constant=None):
    return StructMember(name=name, type=CType(base=base, pointer_depth=pointer_depth, fixed_dim=fixed_dim,
                                              api_constant=api_constant),
                        len_expr=len_expr, values=tuple(values), object_type=object_type)


def chained(name, stype, *members, extends=()):
    return Struct(name=name, extends=tuple(extends), members=[
        member("sType", "VkStructureType", values=(stype,)),
        member("pNext", "void", pointer_depth=1),
        *members,
    ])


def registry(*structs, handles=()):
    reg = Registry()
    for s in structs:
        reg.structs[s.name] = s
        reg.struct_order.append(s.name)
    for h in handles:
        reg.handles[h.name] = h
    return reg


class WhatTheProfileCarries(unittest.TestCase):
    def setUp(self):
        self.root = ET.fromstring(REGISTRY)

    def test_a_structure_holding_a_function_pointer_and_every_one_holding_it_is_unsendable(self):
        structs = lower.parse.find_structs(self.root)
        self.assertEqual(lower._function_pointer_holders(structs, {}), {"VkCallback", "VkCallbackList"})

    def test_chain_structures_come_only_from_the_core_and_the_extensions_the_profile_takes(self):
        profile = Profile(api_version=(1, 3), platforms=["common", "linux"], chain_only=["VK_EXT_chain_only"])
        allowed = lower._chain_struct_allowlist(self.root, profile, {"VK_KHR_offered", "VK_KHR_windows"})
        self.assertIn("VkCoreInfo", allowed)
        self.assertIn("VkOfferedInfoKHR", allowed)
        self.assertIn("VkOfferedInfo", allowed, "an alias brings the structure it names")
        self.assertIn("VkChainOnlyInfo", allowed)
        self.assertNotIn("VkNeverOfferedInfo", allowed, "an extension the profile never offers, or a later core")
        self.assertNotIn("VkWindowsInfo", allowed, "a platform the profile does not build for")


class WhatNeverCrosses(unittest.TestCase):
    def test_a_function_pointer_member_has_no_encoding(self):
        owner = chained("VkCallback", "VK_STRUCTURE_TYPE_CALLBACK", member("pfnCall", "PFN_vkVoidFunction"))
        reg = registry(owner)
        self.assertEqual(serialize._classify_member(reg, owner.members[2]), "function_pointer")
        with self.assertRaisesRegex(SystemExit, "function pointer"):
            serialize._serialize_member(reg, owner.members[2], owner)
        with self.assertRaisesRegex(SystemExit, "function pointer"):
            serialize._deserialize_member(reg, owner.members[2], owner)

    def test_a_fixed_array_whose_width_differs_between_guest_and_host_has_no_raw_encoding(self):
        owner = Struct(name="VkSizes", members=[member("sizes", "size_t", fixed_dim=4)])
        with self.assertRaisesRegex(SystemExit, "per-element"):
            serialize._serialize_member(registry(owner), owner.members[0], owner)

    def test_a_fixed_array_of_structures_crosses_element_by_element_never_with_its_padding(self):
        heap = Struct(name="VkHeap", members=[member("size", "uint64_t"), member("flags", "uint32_t")])
        owner = Struct(name="VkHeaps", members=[member("heaps", "VkHeap", fixed_dim=2)])
        lines = "\n".join(serialize._serialize_member(registry(heap, owner), owner.members[0], owner))
        self.assertIn("serialize_VkHeap(buf, v.heaps[i]);", lines)
        self.assertNotIn("sizeof(v.heaps))", lines)

    def test_a_fixed_array_of_handles_needs_the_count_before_it(self):
        device = Handle(name="VkPhysicalDevice", dispatchable=True)
        uncounted = Struct(name="VkGroup", members=[member("devices", "VkPhysicalDevice", fixed_dim=4)])
        with self.assertRaisesRegex(SystemExit, "no uint32_t count before it"):
            serialize._serialize_member(registry(uncounted, handles=[device]), uncounted.members[0], uncounted)

    def test_a_fixed_array_of_handles_crosses_each_counted_handle_translated(self):
        device = Handle(name="VkPhysicalDevice", dispatchable=True)
        group = Struct(name="VkGroup", members=[
            member("count", "uint32_t"),
            member("devices", "VkPhysicalDevice", fixed_dim=32, len_expr="count", api_constant="VK_MAX_GROUP"),
        ])
        reg = registry(group, handles=[device])
        self.assertEqual(serialize._classify_member(reg, group.members[1]), "handle_fixed_array")
        encoded = "\n".join(serialize._serialize_member(reg, group.members[1], group))
        self.assertIn("as_number(v.count) < VK_MAX_GROUP", encoded)
        self.assertIn("serialize_VkPhysicalDevice(buf, handles, v.devices[i]);", encoded)
        decoded = "\n".join(serialize._deserialize_member(reg, group.members[1], group))
        self.assertIn("handles.handle_for(HandleKind::physical_device, raw, named)", decoded)
        self.assertIn("answered[i] = named;", decoded)
        self.assertIs(serialize.answered_handles(reg, group), group.members[1])

    def test_an_object_handle_is_translated_by_the_object_type_beside_it(self):
        named = Struct(name="VkNameInfo", members=[
            member("objectType", "VkObjectType"),
            member("objectHandle", "uint64_t", object_type="objectType"),
        ])
        reg = registry(named)
        self.assertEqual(serialize._classify_member(reg, named.members[1]), "object_handle")
        self.assertIn("serialize_object_handle(buf, handles, v.objectType, v.objectHandle);",
                      serialize._serialize_member(reg, named.members[1], named)[0])
        self.assertIn("deserialize_object_handle(r, handles, out->objectType, out->objectHandle)",
                      serialize._deserialize_member(reg, named.members[1], named)[0])

    def test_an_object_handle_beside_another_kind_of_type_is_refused(self):
        marker = Struct(name="VkMarkerInfo", members=[
            member("objectType", "VkDebugReportObjectTypeEXT"),
            member("object", "uint64_t", object_type="objectType"),
        ])
        with self.assertRaisesRegex(SystemExit, "not a VkObjectType"):
            serialize._serialize_member(registry(marker), marker.members[1], marker)

    def test_an_object_handle_parameter_is_translated_and_one_without_its_type_is_refused(self):
        handle = Param(name="objectHandle", type=CType(base="uint64_t"), object_type="objectType")
        command = Command(name="vkSetPrivateData", return_type=CType(base="VkResult"), cmd_id=1, params=[
            Param(name="objectType", type=CType(base="VkObjectType")), handle])
        self.assertEqual(serialize.object_type_param(command, handle), "objectType")
        command.params = [handle]
        with self.assertRaisesRegex(SystemExit, "not a VkObjectType"):
            serialize.object_type_param(command, handle)

    def test_a_structure_decodes_as_the_type_its_place_names(self):
        owner = chained("VkInfo", "VK_STRUCTURE_TYPE_INFO")
        decoded = serialize._deserialize_member(registry(owner), owner.members[0], owner)
        self.assertEqual(decoded[-1], "    out->sType = VK_STRUCTURE_TYPE_INFO;")

    def test_a_conditional_structure_left_out_is_a_zeroed_one(self):
        absent = StructMember(name="pDepths", type=CType(base="VkDepth", pointer_depth=1, is_const=True),
                              conditional=True)
        lines = serialize._absent_struct(absent)
        self.assertEqual(lines, [
            "            auto* zeroes = arena.allocate<VkDepth>();",
            "            *zeroes = VkDepth{};",
            "            out->pDepths = zeroes;",
        ])


class ChainsAreBounded(unittest.TestCase):
    def loop(self, limited=()):
        """A list whose elements' chains may hold a vulkan-properties
        structure, which holds a properties root whose chain may hold the
        list again: the layered-API loop of VK_KHR_maintenance7."""
        listing = chained("VkList", "VK_STRUCTURE_TYPE_LIST", member("count", "uint32_t"),
                          member("pItems", "VkItem", pointer_depth=1, len_expr="count"), extends=("VkRoot",))
        item = chained("VkItem", "VK_STRUCTURE_TYPE_ITEM")
        vulkan = chained("VkVulkanItem", "VK_STRUCTURE_TYPE_VULKAN_ITEM", member("properties", "VkRoot"),
                         extends=("VkItem",))
        root = chained("VkRoot", "VK_STRUCTURE_TYPE_ROOT")
        driver = chained("VkDriver", "VK_STRUCTURE_TYPE_DRIVER", member("id", "uint32_t"), extends=("VkRoot",))
        reg = registry(driver, root, item, vulkan, listing)
        reg.limited_chains = set(limited)
        return reg

    def test_a_loop_through_chains_is_refused_at_generation(self):
        with self.assertRaisesRegex(SystemExit, "recurse without bound"):
            serialize.check_bounded_recursion(self.loop())

    def test_a_limited_chain_breaks_the_loop_and_keeps_what_cannot_lead_back(self):
        reg = self.loop({"VkVulkanItem.properties"})
        serialize.check_bounded_recursion(reg)
        contexts = serialize.chain_contexts(reg)
        self.assertEqual(sorted(contexts["VkRoot"]), ["VkDriver", "VkList"])
        self.assertEqual(contexts["VkVulkanItem_properties"], ["VkDriver"])
        vulkan = reg.structs["VkVulkanItem"]
        self.assertEqual(serialize.limited_member(reg, vulkan, vulkan.members[2]), "VkVulkanItem_properties")


if __name__ == "__main__":
    unittest.main()
