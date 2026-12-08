import pathlib
import re
import shutil
import sys
import tempfile
import unittest

from tool_run import ROOT

sys.path.insert(0, str(ROOT / "tools" / "codegen"))

from av_codegen.ir import CType                                  # noqa: E402
from av_codegen.opencl import emit as cl_emit                    # noqa: E402
from av_codegen.opencl import lower as cl_lower                  # noqa: E402
from av_codegen.opencl import model as cl_model                  # noqa: E402
from av_codegen.opencl import parse as cl_parse                  # noqa: E402
from av_codegen.opencl import profile as cl_profile              # noqa: E402

CL_XML = ROOT / "third_party" / "khronos" / "cl.xml"

ADDED = ("clEnqueueMapBuffer", "clEnqueueUnmapMemObject", "clSVMAlloc", "clSVMFree",
         "clEnqueueSVMMap", "clEnqueueSVMUnmap", "clEnqueueSVMMemcpy", "clEnqueueSVMMemFill",
         "clSetKernelArgSVMPointer", "clSetEventCallback")


def function_body(text, name):
    for spelling in (f"decode_{name}(", f"av_{name}(", f"on_{name}("):
        if spelling in text:
            start = text.rindex("\n", 0, text.index(spelling)) + 1
            break
    else:
        raise AssertionError(f"no {name} in the emitted text")
    opened = text.index("{", start)
    depth = 0
    for index in range(opened, len(text)):
        if text[index] == "{":
            depth += 1
        elif text[index] == "}":
            depth -= 1
            if depth == 0:
                return text[start:index + 1]
    raise AssertionError(f"{name} does not close")


class Emitted(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out = pathlib.Path(tempfile.mkdtemp())
        registry = cl_model.Registry()
        registry.handles = {"cl_command_queue", "cl_mem", "cl_context", "cl_kernel", "cl_event"}
        registry.commands["clAllocTest"] = cl_model.Command(
            name="clAllocTest",
            return_type=CType(base="void", pointer_depth=1),
            cmd_id=0x20100,
            since="CL_VERSION_2_0",
            params=[cl_model.Param("context", CType(base="cl_context"), cl_model.Role.HANDLE,
                                   element="cl_context"),
                    cl_model.Param("size", CType(base="size_t"), cl_model.Role.SCALAR)])
        registry.commands["clFillTest"] = cl_model.Command(
            name="clFillTest",
            return_type=CType(base="cl_int"),
            cmd_id=0x20101,
            since="CL_VERSION_2_0",
            params=[cl_model.Param("command_queue", CType(base="cl_command_queue"),
                                   cl_model.Role.HANDLE, element="cl_command_queue"),
                    cl_model.Param("svm_ptr", CType(base="void", pointer_depth=1),
                                   cl_model.Role.SVM_POINTER, len_param="size"),
                    cl_model.Param("size", CType(base="size_t"), cl_model.Role.SCALAR)])
        registry.commands["clCopyTest"] = cl_model.Command(
            name="clCopyTest",
            return_type=CType(base="cl_int"),
            cmd_id=0x20102,
            since="CL_VERSION_2_0",
            params=[cl_model.Param("dst_ptr", CType(base="void", pointer_depth=1),
                                   cl_model.Role.SVM_POINTER, len_param="size", reach="host"),
                    cl_model.Param("size", CType(base="size_t"), cl_model.Role.SCALAR)])
        registry.commands["clUnmapTest"] = cl_model.Command(
            name="clUnmapTest",
            return_type=CType(base="cl_int"),
            cmd_id=0x20103,
            since="CL_VERSION_1_0",
            params=[cl_model.Param("mapped_ptr", CType(base="void", pointer_depth=1),
                                   cl_model.Role.SVM_POINTER, reach="mapping")])
        cl_emit.emit_client(registry, cls.out)
        cl_emit.emit_server(registry, cls.out)
        cl_emit.emit_default_dispatch(registry, cls.out)
        cls.client = (cls.out / "cl_dispatch_client_words.h").read_text()
        cls.client_header = (cls.out / "cl_dispatch_client.h").read_text()
        cls.server = (cls.out / "cl_dispatch_server.cpp").read_text()
        cls.server_header = (cls.out / "cl_dispatch_server.h").read_text()
        cls.default = (cls.out / "cl_default_dispatch.h").read_text()

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.out)

    def test_an_address_returning_client_answers_a_wire_word_not_a_pointer(self):
        self.assertIn("uint64_t av_clAllocTest(", self.client_header)
        self.assertNotIn("void* av_clAllocTest(", self.client_header)

    def test_an_address_returning_client_fails_with_zero(self):
        body = function_body(self.client, "clAllocTest")
        self.assertNotIn("CL_OUT_OF_RESOURCES", body)
        self.assertIn("return 0;", body)

    def test_an_address_returning_client_reads_the_reply_whole(self):
        body = function_body(self.client, "clAllocTest")
        self.assertIn("read_pod(ret)", body)
        self.assertNotIn("read_varint", body)

    def test_an_address_returning_server_writes_the_pointer_it_got(self):
        body = function_body(self.server, "clAllocTest")
        self.assertIn("const void* ret = s.on_clAllocTest(", body)
        self.assertRegex(body, r"reply\.write_pod<uint64_t>\(.*reinterpret_cast<uintptr_t>\(ret\)")

    def test_an_address_returning_default_answers_null(self):
        body = function_body(self.default, "clAllocTest")
        self.assertIn("return nullptr;", body)

    def test_an_svm_pointer_crosses_as_a_wire_word(self):
        self.assertIn("uint64_t svm_ptr", self.client_header)

    def test_an_svm_pointer_is_written_whole(self):
        body = function_body(self.client, "clFillTest")
        self.assertRegex(body, r"write_pod<uint64_t>\(svm_ptr\)")

    def test_the_server_resolves_an_svm_pointer_against_its_extent(self):
        body = function_body(self.server, "clFillTest")
        self.assertIn("svm_for(", body)
        self.assertRegex(body, r"svm_for\(\s*svm_ptr_wire\s*,[^)]*size")

    def test_a_refused_svm_pointer_stops_the_command(self):
        body = function_body(self.server, "clFillTest")
        self.assertRegex(body, r"if \(svm_ptr == nullptr\)[\s\S]*return false;")

    def test_svm_for_is_on_the_server_interface(self):
        self.assertRegex(self.server_header,
                         r"virtual void\s*\*\s*svm_for\(uint64_t address, uint64_t bytes\) const = 0;")

    def test_mapping_for_is_on_the_server_interface(self):
        self.assertRegex(self.server_header,
                         r"virtual void\s*\*\s*mapping_for\(uint64_t address, uint64_t bytes\) const = 0;")

    def test_an_svm_pointer_reaches_no_mapping(self):
        body = function_body(self.server, "clFillTest")
        self.assertNotIn("mapping_for(", body)

    def test_a_mapping_reach_resolves_only_a_mapping(self):
        body = function_body(self.server, "clUnmapTest")
        self.assertIn("s.mapping_for(mapped_ptr_wire, 0u)", body)
        self.assertNotIn("svm_for(", body)
        self.assertRegex(body, r"if \(mapped_ptr == nullptr\) return false;")

    def test_a_host_reach_tries_svm_then_a_mapping_then_refuses(self):
        body = function_body(self.server, "clCopyTest")
        svm = body.index("s.svm_for(dst_ptr_wire")
        mapping = body.index("if (dst_ptr == nullptr) dst_ptr = static_cast<void*>(s.mapping_for(dst_ptr_wire")
        refused = body.index("if (dst_ptr == nullptr) return false;")
        self.assertLess(svm, mapping)
        self.assertLess(mapping, refused)


class EventLists(unittest.TestCase):
    @staticmethod
    def command(name, return_type, list_name="event_wait_list", count="num_events_in_wait_list", extra=()):
        return cl_model.Command(
            name=name, return_type=return_type, cmd_id=0x20200, since="CL_VERSION_1_2",
            params=[cl_model.Param(count, CType(base="cl_uint"), cl_model.Role.SCALAR),
                    cl_model.Param(list_name, CType(base="cl_event", pointer_depth=1, is_const=True),
                                   cl_model.Role.HANDLE_ARRAY, len_param=count, element="cl_event"),
                    *extra])

    def emitted(self, command):
        out = pathlib.Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, out)
        registry = cl_model.Registry()
        registry.handles = {"cl_event"}
        registry.commands[command.name] = command
        cl_emit.emit_server(registry, out)
        return (out / "cl_dispatch_server.cpp").read_text()

    def test_a_wait_list_whose_count_and_pointer_disagree_is_refused_before_the_handler(self):
        body = function_body(self.emitted(self.command("clWaitTest", CType(base="cl_int"))), "clWaitTest")
        refused = body.index("(event_wait_list == nullptr) != (num_events_in_wait_list == 0) ? "
                             "CL_INVALID_EVENT_WAIT_LIST : ")
        self.assertLess(refused, body.index("s.on_clWaitTest("))

    def test_a_list_a_command_waits_on_by_itself_is_refused_as_an_invalid_value(self):
        body = function_body(self.emitted(self.command("clEventsTest", CType(base="cl_int"), "event_list",
                                                       "num_events")), "clEventsTest")
        self.assertIn("(event_list == nullptr) != (num_events == 0) ? CL_INVALID_VALUE : s.on_clEventsTest(",
                      body)

    def test_an_address_returning_command_refuses_its_list_through_errcode_ret(self):
        errcode = cl_model.Param("errcode_ret", CType(base="cl_int", pointer_depth=1), cl_model.Role.SCALAR_OUT)
        body = function_body(self.emitted(self.command("clMapTest", CType(base="void", pointer_depth=1),
                                                       extra=(errcode,))), "clMapTest")
        refused = body.index("if ((event_wait_list == nullptr) != (num_events_in_wait_list == 0)) {\n"
                             "        if (errcode_ret != nullptr) *errcode_ret = CL_INVALID_EVENT_WAIT_LIST;\n"
                             "    }\n    else ret = s.on_clMapTest(")
        self.assertGreater(refused, 0)

    def test_a_list_of_events_the_generator_has_no_refusal_for_stops_it(self):
        with self.assertRaisesRegex(ValueError, "no refusal"):
            self.emitted(self.command("clOddTest", CType(base="cl_int"), "events_named_oddly"))

    def test_a_command_that_cannot_answer_an_error_may_not_list_events(self):
        with self.assertRaisesRegex(ValueError, "no error to refuse"):
            self.emitted(self.command("clQuietTest", CType(base="void")))
        with self.assertRaisesRegex(ValueError, "no error to refuse"):
            self.emitted(self.command("clBareTest", CType(base="void", pointer_depth=1)))


class LoweredFromTheRegistry(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not CL_XML.is_file():
            raise unittest.SkipTest("no cl.xml; run tools/fetch_khronos_registries.py")
        cls.profile = cl_profile.load(
            ROOT / "tools" / "codegen" / "profiles" / "opencl.toml",
            ROOT / "tools" / "codegen" / "profiles" / "opencl_ids.toml")
        cls.raw = cl_parse.parse(CL_XML, cls.profile.structs)

    def test_every_added_command_is_carried(self):
        self.assertTrue(set(ADDED).issubset(set(self.profile.commands)),
                        sorted(set(ADDED) - set(self.profile.commands)))

    def test_every_added_command_lowers(self):
        registry = cl_lower.lower(self.raw, self.profile)
        for name in ADDED:
            with self.subTest(command=name):
                self.assertIn(name, registry.commands)

    def test_an_extension_is_carried_only_where_every_command_of_it_is(self):
        registry = cl_lower.lower(self.raw, self.profile)
        carried = set(registry.carried_extensions)
        self.assertIn("cl_khr_external_memory", carried)
        self.assertIn("cl_khr_external_memory_win32", carried)
        self.assertIn("cl_khr_gl_sharing", carried)
        self.assertNotIn("cl_khr_gl_event", carried)
        self.assertNotIn("cl_khr_command_buffer", carried)

    def test_an_extension_whose_dependency_is_not_carried_is_not_carried(self):
        profile = cl_profile.load(
            ROOT / "tools" / "codegen" / "profiles" / "opencl.toml",
            ROOT / "tools" / "codegen" / "profiles" / "opencl_ids.toml")
        profile.driver_implemented = set()
        carried = set(cl_lower.lower(self.raw, profile).carried_extensions)
        self.assertNotIn("cl_khr_external_memory", carried)
        self.assertNotIn("cl_khr_external_memory_win32", carried)

    def test_the_svm_pointers_lower_as_svm_pointers(self):
        registry = cl_lower.lower(self.raw, self.profile)
        wanted = {
            "clEnqueueUnmapMemObject": "mapped_ptr",
            "clSVMFree": "svm_pointer",
            "clEnqueueSVMMap": "svm_ptr",
            "clEnqueueSVMUnmap": "svm_ptr",
            "clEnqueueSVMMemFill": "svm_ptr",
            "clSetKernelArgSVMPointer": "arg_value",
        }
        for command, parameter in wanted.items():
            with self.subTest(command=command):
                found = [p for p in registry.commands[command].params if p.name == parameter]
                self.assertEqual(len(found), 1, parameter)
                self.assertEqual(found[0].role, cl_model.Role.SVM_POINTER)

    def test_a_memcpy_names_both_of_its_addresses(self):
        registry = cl_lower.lower(self.raw, self.profile)
        params = {p.name: p for p in registry.commands["clEnqueueSVMMemcpy"].params}
        for name in ("dst_ptr", "src_ptr"):
            self.assertEqual(params[name].role, cl_model.Role.SVM_POINTER, name)
            self.assertEqual(params[name].len_param, "size", name)

    def test_only_a_copy_and_an_unmap_reach_a_mapping(self):
        registry = cl_lower.lower(self.raw, self.profile)
        reaches = {(cmd.name, p.name): p.reach for cmd in registry.commands.values()
                   for p in cmd.params if p.role == cl_model.Role.SVM_POINTER}
        self.assertEqual({key: reach for key, reach in reaches.items() if reach != "svm"}, {
            ("clEnqueueUnmapMemObject", "mapped_ptr"): "mapping",
            ("clEnqueueSVMMemcpy", "dst_ptr"): "host",
            ("clEnqueueSVMMemcpy", "src_ptr"): "host",
        })

    def test_a_reach_the_generator_does_not_know_is_refused(self):
        profile = cl_profile.load(
            ROOT / "tools" / "codegen" / "profiles" / "opencl.toml",
            ROOT / "tools" / "codegen" / "profiles" / "opencl_ids.toml")
        profile.params["clSVMFree.svm_pointer"] = {"role": "svm_pointer", "reach": "anywhere"}
        with self.assertRaisesRegex(ValueError, r"clSVMFree.svm_pointer reaches 'anywhere'"):
            cl_lower.lower(self.raw, profile)

    def test_a_reach_on_what_is_not_an_svm_pointer_is_refused(self):
        profile = cl_profile.load(
            ROOT / "tools" / "codegen" / "profiles" / "opencl.toml",
            ROOT / "tools" / "codegen" / "profiles" / "opencl_ids.toml")
        profile.params["clEnqueueSVMMemFill.pattern"] = {"role": "bytes_in", "len": "pattern_size", "reach": "host"}
        with self.assertRaisesRegex(ValueError, r"clEnqueueSVMMemFill.pattern has a reach but is not an svm_pointer"):
            cl_lower.lower(self.raw, profile)

    def test_a_fill_pattern_is_still_bytes_with_its_own_length(self):
        registry = cl_lower.lower(self.raw, self.profile)
        pattern = {p.name: p for p in registry.commands["clEnqueueSVMMemFill"].params}["pattern"]
        self.assertEqual(pattern.role, cl_model.Role.BYTES_IN)
        self.assertEqual(pattern.len_param, "pattern_size")

    def test_the_two_map_and_alloc_commands_return_an_address(self):
        registry = cl_lower.lower(self.raw, self.profile)
        for name in ("clEnqueueMapBuffer", "clSVMAlloc"):
            with self.subTest(command=name):
                command = registry.commands[name]
                self.assertTrue(command.returns_address)
                self.assertFalse(command.returns_handle)
                self.assertFalse(command.returns_void)

    def test_a_struct_member_cl_xml_does_not_name_is_refused_unless_the_profile_describes_it(self):
        with self.assertRaisesRegex(ValueError, r"cl_image_desc has a member cl.xml does not name"):
            cl_parse.parse(CL_XML)
        members = dict(self.raw.structs["cl_image_desc"])
        self.assertEqual(members["buffer"].base, "cl_mem")

    def test_every_info_table_name_is_an_enum_of_cl_xml(self):
        for command, table in self.profile.info.items():
            for kind, names in table.items():
                for name in names:
                    with self.subTest(command=command, name=name):
                        self.assertIn(name, self.raw.enums)
                        self.assertIn(kind, cl_lower.INFO_KINDS)

    def test_a_table_name_that_is_not_an_enum_is_refused(self):
        profile = self.profile

        class Misspelt:
            def __getattr__(self, name):
                return getattr(profile, name)

            @property
            def info(self):
                tables = dict(profile.info)
                tables["clGetDeviceInfo"] = {"size_t": ["CL_DEVICE_MAX_WORK_GROUP_SIZES"]}
                return tables

        with self.assertRaisesRegex(KeyError, "CL_DEVICE_MAX_WORK_GROUP_SIZES is not an enum of cl.xml"):
            cl_lower.lower(self.raw, Misspelt())

    def test_an_info_command_without_a_table_is_refused(self):
        profile = self.profile

        class Untabled:
            def __getattr__(self, name):
                return getattr(profile, name)

            @property
            def info(self):
                tables = dict(profile.info)
                del tables["clGetPipeInfo"]
                return tables

        with self.assertRaisesRegex(ValueError, r"clGetPipeInfo answers an info value and the profile has no"):
            cl_lower.lower(self.raw, Untabled())

    def test_every_info_command_of_the_profile_has_a_table(self):
        registry = cl_lower.lower(self.raw, self.profile)
        answering = {cmd.name for cmd in registry.commands.values()
                     if any(p.role == cl_model.Role.INFO_VALUE for p in cmd.params)}
        self.assertEqual(answering, set(self.profile.info))

    def test_a_struct_with_word_members_is_never_copied_whole(self):
        out = pathlib.Path(tempfile.mkdtemp())
        try:
            registry = cl_lower.lower(self.raw, self.profile)
            cl_emit.emit_client(registry, out)
            cl_emit.emit_server(registry, out)
            client = (out / "cl_dispatch_client_words.h").read_text()
            server = (out / "cl_dispatch_server.cpp").read_text()
        finally:
            shutil.rmtree(out)
        self.assertNotIn("sizeof(*", client)
        self.assertNotIn("r.read(wire_item, sizeof(*wire_item))", server)
        body = function_body(client, "clCreateImage")
        self.assertIn("b.write_varint(static_cast<uint64_t>(image_desc->image_width));", body)
        self.assertIn("b.write_pod<uint64_t>(image_desc_buffer);", body)
        self.assertNotIn("image_desc->buffer", body)
        decode = function_body(server, "clCreateImage")
        self.assertIn("s.handle_for(HandleKind::mem, wire_handle)", decode)

    def test_a_raw_word_array_is_carried_word_by_word(self):
        registry = cl_lower.lower(self.raw, self.profile)
        params = {p.name: p for p in registry.commands["clGetKernelSubGroupInfo"].params}
        self.assertEqual(params["input_value"].role, cl_model.Role.SCALAR_ARRAY)
        self.assertEqual(params["input_value"].element, "size_t")
        self.assertTrue(params["input_value"].len_bytes)

    def test_the_ids_of_the_added_commands_are_new_and_in_opencl_s_range(self):
        for name in ADDED:
            with self.subTest(command=name):
                cmd_id = self.profile.command_id(name)
                self.assertEqual(cmd_id >> 16, 2, hex(cmd_id))
                self.assertGreaterEqual(cmd_id, 0x2006A, hex(cmd_id))


class CommittedTreeCarriesThem(unittest.TestCase):
    def test_the_client_declares_every_added_command(self):
        header = (ROOT / "src" / "proto" / "generated" / "opencl" / "cl_dispatch_client.h").read_text()
        for name in ADDED:
            self.assertIn(f"av_{name}(", header, name)

    def test_the_protocol_ids_carry_every_added_command(self):
        ids = (ROOT / "src" / "proto" / "generated" / "opencl" / "cl_protocol_ids.h").read_text()
        for name in ADDED:
            self.assertRegex(ids, rf"kCmd_{name} = 0x[0-9A-F]+U;", name)

    def test_the_server_interface_carries_svm_for(self):
        header = (ROOT / "src" / "proto" / "generated" / "opencl" / "cl_dispatch_server.h").read_text()
        self.assertIn("svm_for(", header)

    def test_the_carried_extensions_are_emitted_for_the_policy_gate(self):
        header = (ROOT / "src" / "proto" / "generated" / "opencl"
                  / "cl_supported_extensions.h").read_text()
        self.assertIn("kCarriedExtensions[]", header)
        self.assertIn('"cl_khr_external_memory_win32",', header)
        self.assertIn("extension_is_carried(const char* name)", header)

    def test_every_decoder_that_reads_a_wait_list_refuses_one_whose_count_and_pointer_disagree(self):
        server = (ROOT / "src" / "proto" / "generated" / "opencl" / "cl_dispatch_server.cpp").read_text()
        lists = server.count("const cl_event* event_wait_list = nullptr;")
        self.assertGreater(lists, 20)
        self.assertEqual(server.count("(event_wait_list == nullptr) != (num_events_in_wait_list == 0)"), lists)

    def test_exec_info_resolves_svm_pointers_and_refuses_the_ones_nothing_carries(self):
        server = (ROOT / "src" / "proto" / "generated" / "opencl" / "cl_dispatch_server.cpp").read_text()
        self.assertNotIn("if (param_name == CL_KERNEL_EXEC_INFO_SVM_PTRS) return false;", server)
        self.assertIn("!resolve_svm_pointers(s, arena, param_value_size, param_value)) return false;", server)
        self.assertIn("resolved[i] = s.svm_for(address, 1);", server)
        self.assertIn("if (param_name == 0x40B8) return false;  // CL_KERNEL_EXEC_INFO_SVM_PTRS_ARM", server)
        self.assertIn("if (param_name == 0x4203) return false;  // CL_KERNEL_EXEC_INFO_USM_PTRS_INTEL", server)

    def test_an_argument_the_server_cannot_vouch_for_is_answered_not_faulted(self):
        server = (ROOT / "src" / "proto" / "generated" / "opencl" / "cl_dispatch_server.cpp").read_text()
        self.assertIn("reply.write_varint(static_cast<uint64_t>(static_cast<int64_t>(CL_INVALID_ARG_VALUE)));", server)
        self.assertIn("if (!s.declared_argument(kernel, index, argument)) argument = KernelArgument::unknown;", server)
        header = (ROOT / "src" / "proto" / "generated" / "opencl" / "cl_dispatch_server.h").read_text()
        self.assertIn("virtual bool declared_argument(cl_kernel kernel, cl_uint index, KernelArgument& argument) = 0;",
                      header)

    def test_a_kernel_argument_hands_the_server_the_object_it_names_to_keep(self):
        server = (ROOT / "src" / "proto" / "generated" / "opencl" / "cl_dispatch_server.cpp").read_text()
        self.assertIn("const cl_int ret = s.set_kernel_argument(kernel, arg_index, arg_size, arg_value, named_kind, named);",
                      server)
        self.assertNotIn("ret = s.on_clSetKernelArg(", server)
        self.assertIn("    named = object;", server)
        header = (ROOT / "src" / "proto" / "generated" / "opencl" / "cl_dispatch_server.h").read_text()
        self.assertIn("virtual cl_int set_kernel_argument(cl_kernel kernel, cl_uint index, size_t size, const void* value,",
                      header)
        default = (ROOT / "src" / "proto" / "generated" / "opencl" / "cl_default_dispatch.h").read_text()
        self.assertIn("return on_clSetKernelArg(kernel, index, size, value);", default)


if __name__ == "__main__":
    unittest.main()
