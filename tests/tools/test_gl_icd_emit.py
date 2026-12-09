import pathlib
import re
import shutil
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ElementTree

from tool_run import ROOT

sys.path.insert(0, str(ROOT / "tools" / "codegen"))

from av_codegen.ir import CType  # noqa: E402
from av_codegen.opengl import emit  # noqa: E402
from av_codegen.opengl.model import Command, Length, LengthKind, Param, Registry, Role  # noqa: E402
from av_codegen.opengl.parse import _ctype_from  # noqa: E402

SCOPE = "const ::av::SyncCallScope av_call{av_t};"

ORDER = """# opengl32.dll sha256 0000
0 glNewList
1 glBegin
2 glColor3b_InRGBA
3 glCullFace
4 glGetPointerv
"""


def scalar(name, base):
    return Param(name=name, type=CType(base=base), role=Role.SCALAR)


def command(name, params, tier="core", returns="void", ident=0):
    return Command(name=name, return_type=CType(base=returns), params=params, tier=tier, command_id=ident)


def registry():
    reg = Registry()
    pixels = Param(name="data", type=CType(base="GLint", pointer_depth=1, is_const=True), role=Role.ARRAY_IN,
                   length=Length(LengthKind.PARAM, text="count"), element="GLint")
    for cmd in [
        command("glNewList", [scalar("list", "GLuint"), scalar("mode", "GLenum")], ident=1),
        command("glBegin", [scalar("mode", "GLenum")], tier="compat", ident=2),
        command("glColor3b", [scalar("red", "GLbyte"), scalar("green", "GLbyte"), scalar("blue", "GLbyte")],
                ident=3),
        command("glCullFace", [scalar("cap", "GLenum")], ident=4),
        command("glDrawArrays", [scalar("mode", "GLenum"), scalar("first", "GLint"), scalar("count", "GLsizei")],
                ident=5),
        command("glIsEnabled", [scalar("cap", "GLenum")], returns="GLboolean", ident=6),
        command("glGetString", [scalar("name", "GLenum")], ident=7,
                returns="const GLubyte*"),
        command("glUniform1iv", [scalar("location", "GLint"), scalar("count", "GLsizei"), pixels], ident=8),
        command("glTexSubImage2D", [scalar("width", "GLsizei"), scalar("height", "GLsizei"),
                                    scalar("format", "GLenum"), scalar("type", "GLenum"),
                                    Param(name="pixels", type=CType(base="void", pointer_depth=1, is_const=True),
                                          role=Role.PIXELS_IN)], ident=9),
        command("glReadnPixels", [scalar("width", "GLsizei"), scalar("height", "GLsizei"),
                                  scalar("format", "GLenum"), scalar("type", "GLenum"),
                                  scalar("bufSize", "GLsizei"),
                                  Param(name="data", type=CType(base="void", pointer_depth=1),
                                        role=Role.PIXELS_OUT)], ident=10),
        command("glGetQueryObjectiv", [scalar("id", "GLuint"), scalar("pname", "GLenum"),
                                       Param(name="params", type=CType(base="GLint", pointer_depth=1),
                                             role=Role.PIXELS_OUT)], ident=11),
    ]:
        reg.commands[cmd.name] = cmd
    reg.commands["glGetString"].return_type = CType(base="GLubyte", pointer_depth=1, is_const=True)
    reg.aliases["glDrawArraysEXT"] = "glDrawArrays"
    reg.driver_entries["glGetPointerv"] = ("void", "GLenum pname, void **params")
    reg.reads_window = {"glReadnPixels"}
    reg.reads_buffers = {"glTexSubImage2D"}
    reg.orders_mappings = {"glCullFace"}
    return reg


def body_of(source, name):
    match = re.search(r"\b" + name + r"\(.*?\) \{\n(.*?)\n\}\n", source, re.S)
    assert match is not None, name
    return match.group(1)


class GeneratedGlIcd(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out = pathlib.Path(tempfile.mkdtemp())
        emit.emit_icd(registry(), cls.out, emit.read_proc_table(ORDER))
        emit.emit_client(registry(), cls.out)
        cls.table = (cls.out / "gl_icd_table.h").read_text()
        cls.header = (cls.out / "gl_icd_entries.h").read_text()
        cls.source = (cls.out / "gl_icd_entries.cpp").read_text()
        cls.client = (cls.out / "gl_dispatch_client.cpp").read_text()

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.out)

    def slots(self):
        return re.findall(r"table\.slots\[(\d+)\] = (.*?);", self.table)

    def test_the_table_is_the_order_files_with_every_slot_filled(self):
        self.assertIn("inline constexpr uint32_t kProcTableSlots = 5u;", self.table)
        self.assertIn("table.entries = static_cast<int32_t>(kProcTableSlots);", self.table)
        self.assertEqual(self.slots(), [
            ("0", "reinterpret_cast<GlProc>(&Wrap_glNewList)"),
            ("1", "reinterpret_cast<GlProc>(&Wrap_glBegin)"),
            ("2", "reinterpret_cast<GlProc>(&Wrap_glColor3b)"),
            ("3", "reinterpret_cast<GlProc>(&Wrap_glCullFace)"),
            ("4", "reinterpret_cast<GlProc>(&Wrap_glGetPointerv)"),
        ])
        self.assertIn("GlProc slots[kProcTableSlots];", self.table)
        self.assertIn("int32_t entries;", self.table)

    def test_every_other_entry_is_answered_by_name_and_no_table_entry_is(self):
        rows = re.findall(r'\{"(\w+)", reinterpret_cast<GlProc>\(&(\w+)\)\}', self.table)
        self.assertEqual(sorted(rows), sorted([
            ("glDrawArrays", "Wrap_glDrawArrays"),
            ("glIsEnabled", "Wrap_glIsEnabled"),
            ("glGetString", "Wrap_glGetString"),
            ("glUniform1iv", "Wrap_glUniform1iv"),
            ("glTexSubImage2D", "Wrap_glTexSubImage2D"),
            ("glReadnPixels", "Wrap_glReadnPixels"),
            ("glGetQueryObjectiv", "Wrap_glGetQueryObjectiv"),
            ("glDrawArraysEXT", "Wrap_glDrawArrays"),
        ]))

    def test_nothing_has_a_c_name(self):
        for text in (self.header, self.source, self.table):
            self.assertNotIn('extern "C"', text)
        self.assertIn("namespace av::glicd::generated {", self.header)
        self.assertIn("void APIENTRY Wrap_glCullFace(GLenum cap);", self.header)
        self.assertIn("GLboolean APIENTRY Wrap_glIsEnabled(GLenum cap);", self.header)
        self.assertNotRegex(self.header, r"APIENTRY gl\w+\(")
        self.assertFalse((self.out / "gl_icd_exports.def").exists())

    def test_a_manual_entry_is_declared_for_the_icd_and_not_defined(self):
        self.assertIn("void APIENTRY Wrap_glGetPointerv(GLenum pname, void **params);", self.header)
        self.assertNotIn("Wrap_glGetPointerv(", self.source)
        self.assertNotIn("legacy_entry", self.table)

    def test_a_compatibility_entry_asks_the_granted_profile_before_it_sends(self):
        begin = body_of(self.source, "Wrap_glBegin")
        self.assertIn("if (!::av::glicd::legacy_calls_live()) {", begin)
        self.assertIn("::av::glicd::refuse_legacy();", begin)
        self.assertIn("::av::glproto::av_glBegin(*av_t, mode);", begin)
        self.assertNotIn("legacy_calls_live", body_of(self.source, "Wrap_glCullFace"))

    def test_forwarding_entries_are_defined_and_handwritten_ones_are_left_to_the_icd(self):
        self.assertIn("void APIENTRY Wrap_glCullFace(GLenum cap) {", self.source)
        self.assertIn("::av::glproto::av_glCullFace(*av_t, cap);", body_of(self.source, "Wrap_glCullFace"))
        self.assertIn("const GLubyte* APIENTRY Wrap_glGetString(GLenum name);", self.header)
        self.assertNotIn("Wrap_glGetString(GLenum name) {", self.source)
        self.assertNotIn("Wrap_glDrawArrays(GLenum mode, GLint first, GLsizei count) {", self.source)

    def test_a_pixel_transfer_is_staged_when_it_cannot_cross_with_its_command(self):
        upload = body_of(self.source, "Wrap_glTexSubImage2D")
        self.assertIn("const bool av_pixels_staged = !av_pixels_offset && "
                      "::av::glicd::stage_upload(pixels, av_pixels_bytes);", upload)
        self.assertIn("av_pixels_staged ? nullptr : pixels, av_pixels_staged ? 0 : av_pixels_bytes, "
                      "av_pixels_offset || av_pixels_staged);", upload)
        self.assertLess(upload.index("av_glTexSubImage2D("),
                        upload.index("if (av_pixels_staged) ::av::glicd::finish_upload();"))
        download = body_of(self.source, "Wrap_glReadnPixels")
        self.assertIn("const size_t av_data_bytes = av_data_offset ? 0 : static_cast<size_t>(bufSize);", download)
        self.assertIn("::av::glicd::stage_download(data, av_data_bytes);", download)
        self.assertIn("if (av_data_staged) ::av::glicd::finish_download(data, av_data_bytes);", download)
        self.assertNotIn("stage", body_of(self.source, "Wrap_glGetQueryObjectiv"))

    def test_a_read_of_the_window_is_resolved_around_its_command_only(self):
        read = body_of(self.source, "Wrap_glReadnPixels")
        resolve = read.index("const bool av_resolved = ::av::glicd::resolve_window_read();")
        sent = read.index("::av::glproto::av_glReadnPixels(")
        done = read.index("if (av_resolved) ::av::glicd::window_read_done();")
        self.assertLess(read.index("if (av_t == nullptr) return;"), resolve)
        self.assertLess(read.index("if (av_data_slice && !::av::glicd::slice_pack_pixels"), resolve)
        self.assertLess(resolve, sent)
        self.assertLess(sent, done)
        self.assertLess(read.index("if (av_data_staged) ::av::glicd::finish_download(data, av_data_bytes);"), done)
        for name in ("Wrap_glTexSubImage2D", "Wrap_glCullFace", "Wrap_glGetQueryObjectiv"):
            self.assertNotIn("resolve_window_read", body_of(self.source, name), name)

    def test_a_window_read_the_generator_does_not_forward_is_refused(self):
        for name in ("glUnknown", "glGetString", "glIsEnabled"):
            reg = registry()
            reg.reads_window = {name}
            with self.subTest(name=name), tempfile.TemporaryDirectory() as directory:
                with self.assertRaisesRegex(emit.GenerationError, name):
                    emit.emit_icd(reg, pathlib.Path(directory), emit.read_proc_table(ORDER))

    def test_only_a_command_the_profile_lists_as_reading_buffers_sends_persistent_writes_first(self):
        upload = body_of(self.source, "Wrap_glTexSubImage2D")
        flush = upload.index("::av::glicd::flush_persistent_mappings();")
        self.assertLess(flush, upload.index("::av::glproto::av_glTexSubImage2D("))
        for name in ("Wrap_glCullFace", "Wrap_glUniform1iv", "Wrap_glReadnPixels"):
            self.assertNotIn("flush_persistent_mappings", body_of(self.source, name), name)

    def test_an_ordering_command_sends_every_persistent_write_and_a_reader_only_the_ones_it_must_see(self):
        ordering = body_of(self.source, "Wrap_glCullFace")
        self.assertIn("::av::glicd::order_persistent_mappings();", ordering)
        self.assertNotIn("flush_persistent_mappings", ordering)
        self.assertNotIn("order_persistent_mappings", body_of(self.source, "Wrap_glTexSubImage2D"))

    def test_an_ordering_command_that_is_also_a_reader_is_refused(self):
        reg = registry()
        reg.orders_mappings = {"glTexSubImage2D"}
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaisesRegex(emit.GenerationError, "glTexSubImage2D"):
                emit.emit_icd(reg, pathlib.Path(directory), emit.read_proc_table(ORDER))

    def test_a_buffer_reader_the_generator_does_not_forward_is_refused(self):
        for name in ("glUnknown", "glGetString"):
            reg = registry()
            reg.reads_buffers = {name}
            with self.subTest(name=name), tempfile.TemporaryDirectory() as directory:
                with self.assertRaisesRegex(emit.GenerationError, name):
                    emit.emit_icd(reg, pathlib.Path(directory), emit.read_proc_table(ORDER))

    def test_a_staged_transfer_that_answers_a_value_is_refused(self):
        reg = registry()
        reg.commands["glTexSubImage2D"].return_type = CType(base="GLboolean")
        out = pathlib.Path(tempfile.mkdtemp())
        try:
            with self.assertRaises(AssertionError):
                emit.emit_icd(reg, out, emit.read_proc_table(ORDER))
        finally:
            shutil.rmtree(out)

    def test_a_sync_call_ends_on_every_path_from_the_writer(self):
        body = body_of(self.client, "av_glIsEnabled")
        self.assertEqual(body.count(SCOPE), 1)
        scope = body.index(SCOPE)
        self.assertEqual(body.index("\n", body.index("av_t.request_writer()")) + 1,
                         body.rindex("\n", 0, scope) + 1)
        self.assertNotIn("return", body[:scope])
        self.assertLess(scope, body.index("av_t.send_sync("))
        self.assertNotIn("end_call", body)
        self.assertIn('#include "proto/client/sync_call_scope.hpp"', self.client)

    def test_a_one_way_call_ends_only_when_its_payload_is_dropped(self):
        for name in ("av_glCullFace", "av_glUniform1iv"):
            body = body_of(self.client, name)
            self.assertNotIn("SyncCallScope", body, name)
            self.assertEqual(body.count("av_t.end_call();"), 1, name)
            dropped = body[body.index("if (av_b.status()"):body.index("av_t.send_async(")]
            self.assertIn("av_t.end_call();", dropped, name)
            self.assertLess(dropped.index("av_t.end_call();"), dropped.index("return;"), name)

    def test_the_client_leases_as_the_arena_class_names_it(self):
        body = body_of(self.client, "av_glUniform1iv")
        self.assertIn("::av::ClientBlobLease data_lease{};", body)
        self.assertIn("data_lease.taken()", body)
        self.assertIn("data_lease.data()", body)
        self.assertIn("data_lease.offset()", body)
        for gone in ("ClientBlobArena::Lease", ".ok()", "retire_after_last", "data_lease.data,",
                     "data_lease.offset)"):
            self.assertNotIn(gone, self.client)

    def test_a_one_way_call_keeps_its_leases_until_an_answer_retires_them(self):
        body = body_of(self.client, "av_glUniform1iv")
        after_send = body[body.index("av_t.send_async("):]
        self.assertNotIn("give_back", after_send)
        dropped = body[body.index("if (av_b.status()"):body.index("av_t.send_async(")]
        self.assertIn("av_t.blobs()", dropped)
        self.assertIn(".give_back(data_lease)", dropped)


class ServerFramebufferNames(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        def framebuffer(name="framebuffer"):
            return Param(name=name, type=CType(base="GLuint"), role=Role.SCALAR, object_class="framebuffer")
        reg = Registry()
        for cmd in [
            command("glBindFramebuffer", [scalar("target", "GLenum"), framebuffer()], ident=1),
            command("glIsFramebuffer", [framebuffer()], returns="GLboolean", ident=2),
            command("glCheckNamedFramebufferStatus", [framebuffer(), scalar("target", "GLenum")], returns="GLenum",
                    ident=3),
            command("glBlitNamedFramebuffer", [framebuffer("readFramebuffer"), framebuffer("drawFramebuffer")],
                    ident=4),
            command("glObjectLabel", [scalar("identifier", "GLenum"), scalar("name", "GLuint")], ident=5),
            command("glCullFace", [scalar("cap", "GLenum")], ident=6),
        ]:
            reg.commands[cmd.name] = cmd
        cls.out = pathlib.Path(tempfile.mkdtemp())
        emit.emit_server(reg, cls.out)
        cls.server = (cls.out / "gl_dispatch_server.cpp").read_text()

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.out)

    def decoder(self, name):
        match = re.search(r"static bool decode_" + name + r"\(.*?\n\}\n", self.server, re.S)
        assert match is not None, name
        return match.group(0)

    def test_every_framebuffer_name_crosses_the_contexts_table_before_the_host_call(self):
        for name, names in (("glCheckNamedFramebufferStatus", ["framebuffer"]),
                            ("glBlitNamedFramebuffer", ["readFramebuffer", "drawFramebuffer"])):
            body = self.decoder(name)
            for param in names:
                line = (f"!av_gl.av_framebuffer_named(av_gl.av_framebuffer_user, &{param})) "
                        "return av_refuse(0x0502u);")
                self.assertIn(line, body, name)
                self.assertLess(body.index(line), body.index(f"av_gl.{name}("), name)

    def test_a_bind_may_make_the_name_and_a_question_about_an_unknown_one_is_answered_no(self):
        self.assertIn("!av_gl.av_framebuffer_bound(av_gl.av_framebuffer_user, &framebuffer)) return av_refuse(0x0502u);",
                      self.decoder("glBindFramebuffer"))
        asked = self.decoder("glIsFramebuffer")
        self.assertIn("!av_gl.av_framebuffer_named(av_gl.av_framebuffer_user, &framebuffer)) {", asked)
        self.assertNotIn("av_refuse(0x0502u)", asked)

    def test_a_label_names_a_framebuffer_only_when_it_says_so(self):
        self.assertIn("if (identifier == 0x8D40u && av_gl.av_framebuffer_named != nullptr && "
                      "!av_gl.av_framebuffer_named(av_gl.av_framebuffer_user, &name)) return av_refuse(0x0501u);",
                      self.decoder("glObjectLabel"))
        self.assertNotIn("av_framebuffer", self.decoder("glCullFace"))


class ServerBufferStorage(unittest.TestCase):
    def server_of(self, commands):
        reg = Registry()
        for cmd in commands:
            reg.commands[cmd.name] = cmd
        with tempfile.TemporaryDirectory() as directory:
            emit.emit_server(reg, pathlib.Path(directory))
            return (pathlib.Path(directory) / "gl_dispatch_server.cpp").read_text()

    def test_storage_the_application_makes_takes_sub_data_on_the_host_and_its_hook_sees_the_flags_given(self):
        storage = [scalar("buffer", "GLuint"), scalar("size", "GLsizeiptr"), scalar("flags", "GLbitfield")]
        server = self.server_of([command("glNamedBufferStorage", storage, ident=1),
                                 command("glNamedBufferStorageEXT", storage, ident=2),
                                 command("glBufferStorage", [scalar("target", "GLenum")] + storage[1:], ident=3),
                                 command("glCullFace", [scalar("cap", "GLenum")], ident=4)])
        for name in ("glNamedBufferStorage", "glNamedBufferStorageEXT", "glBufferStorage"):
            match = re.search(r"static bool decode_" + name + r"\(.*?\n\}\n", server, re.S)
            self.assertIsNotNone(match, name)
            body = match.group(0)
            self.assertIn("    flags |= 0x0100u;\n", body, name)
            self.assertLess(body.index("av_vram_hook("), body.index("flags |= 0x0100u;"), name)
            self.assertLess(body.index("flags |= 0x0100u;"), body.index(f"av_gl.{name}("), name)
        self.assertEqual(server.count("flags |= 0x0100u;"), 3)

    def test_the_applications_sub_data_is_judged_by_the_executors_hook_before_the_driver_writes_it(self):
        sub_data = [scalar("offset", "GLintptr"), scalar("size", "GLsizeiptr")]
        server = self.server_of([command("glNamedBufferSubData", [scalar("buffer", "GLuint")] + sub_data, ident=1),
                                 command("glNamedBufferSubDataEXT", [scalar("buffer", "GLuint")] + sub_data, ident=2),
                                 command("glBufferSubData", [scalar("target", "GLenum")] + sub_data, ident=3)])
        for name in ("glNamedBufferSubData", "glNamedBufferSubDataEXT", "glBufferSubData"):
            match = re.search(r"static bool decode_" + name + r"\(.*?\n\}\n", server, re.S)
            self.assertIsNotNone(match, name)
            body = match.group(0)
            hook = f"!av_gl.av_hook_{name}(av_gl.av_hook_user, "
            self.assertIn(hook, body, name)
            self.assertLess(body.index(hook), body.index(f"    av_gl.{name}("), name)

    def test_every_bind_is_followed_by_the_executors_binding_hook_before_the_driver_runs_it(self):
        server = self.server_of([command("glBindBuffer", [scalar("target", "GLenum"), scalar("buffer", "GLuint")], ident=1),
                                 command("glPopClientAttrib", [], ident=2),
                                 command("glBindVertexArray", [scalar("array", "GLuint")], ident=3)])
        for name, args in (("glBindBuffer", "av_gl.av_binding_user, target, buffer"),
                           ("glPopClientAttrib", "av_gl.av_binding_user"),
                           ("glBindVertexArray", "av_gl.av_binding_user, array")):
            match = re.search(r"static bool decode_" + name + r"\(.*?\n\}\n", server, re.S)
            self.assertIsNotNone(match, name)
            body = match.group(0)
            hook = f"!av_gl.av_hook_{name}({args})) return true;"
            self.assertIn(hook, body, name)
            self.assertLess(body.index(hook), body.index(f"    av_gl.{name}("), name)
        for name in emit.BINDING_HOOKED:
            self.assertNotIn(name, emit.BUFFER_HOOKED + emit.TEXTURE_HOOKED)

    def test_a_storage_command_with_no_flags_to_make_dynamic_is_refused(self):
        with self.assertRaisesRegex(emit.GenerationError, "glNamedBufferStorage"):
            self.server_of([command("glNamedBufferStorage", [scalar("buffer", "GLuint"), scalar("size", "GLsizeiptr")],
                                    ident=1)])


class ProcTableOrder(unittest.TestCase):
    def test_a_table_row_the_registry_does_not_carry_is_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaisesRegex(emit.GenerationError, "glUnknown"):
                emit.emit_icd(registry(), pathlib.Path(directory),
                              emit.read_proc_table("0 glNewList\n1 glUnknown\n"))

    def test_order_files_out_of_sequence_or_malformed_are_refused(self):
        for text in ("1 glNewList\n", "0 glNewList\n0 glBegin\n", "0\n", "x glNewList\n", "0 glNewList extra\n",
                     "# nothing\n"):
            with self.subTest(text=text), self.assertRaises(emit.GenerationError):
                emit.read_proc_table(text)

    def test_the_rgba_suffix_names_the_same_command(self):
        self.assertEqual(emit.read_proc_table("0 glColor3b_InRGBA\n1 glCullFace\n"), ["glColor3b", "glCullFace"])


class ParameterTypes(unittest.TestCase):
    def rendered(self, text):
        return _ctype_from(ElementTree.fromstring(text)).cpp()

    def test_a_list_of_const_pointers_keeps_both_consts(self):
        self.assertEqual(self.rendered('<param len="count">const <ptype>GLchar</ptype> *const*<name>string</name>'
                                       '</param>'), "const GLchar*const*")
        self.assertEqual(self.rendered('<param len="drawcount">const void *const*<name>indices</name></param>'),
                         "const void*const*")

    def test_a_list_of_plain_pointers_and_a_single_pointer_are_unchanged(self):
        self.assertEqual(self.rendered('<param>const <ptype>GLchar</ptype> **<name>string</name></param>'),
                         "const GLchar**")
        self.assertEqual(self.rendered('<param>const <ptype>GLchar</ptype> *<name>name</name></param>'),
                         "const GLchar*")
        self.assertEqual(CType(base="GLchar", pointer_depth=1, is_const=True, inner_const=True).cpp(),
                         "const GLchar*")


if __name__ == "__main__":
    unittest.main()
