import pathlib
import sys
import tempfile
import unittest

from tool_run import ROOT

sys.path.insert(0, str(ROOT / "tools" / "codegen"))

from av_codegen.d3d import emit as d3d_emit                      # noqa: E402
from av_codegen.d3d import model as d3d_model                    # noqa: E402

REGISTRIES = ROOT / "tools" / "codegen" / "registry"

SLOTTED = """
[meta]
api = 4
prefix = "d3d"

[[command]]
name = "Bind"
id = 1
params = ["u32 start", "u32 count", "u32 views[count] max 14 from start"]
"""

# Every command that fills a range of the host's binding slots, with the parameter naming its first slot.
SLOT_RANGES = {
    "d3d.toml": {"SetConstantBuffers": "start", "SetShaderResources": "start", "SetSamplers": "start",
                 "SetComputeUnorderedAccessViews": "start", "SetRenderTargets": "uav_start",
                 "SetVertexBuffers": "start"},
    "d3d12.toml": {"SetVertexBuffers12": "start", "SetStreamOutputTargets12": "start"},
    "d3d9.toml": {"SetConstantsB9": "start"},
}


def registry(text):
    with tempfile.TemporaryDirectory() as scratch:
        path = pathlib.Path(scratch) / "registry.toml"
        path.write_text(text, encoding="utf-8")
        return d3d_model.load(path)


class SlotRangeTest(unittest.TestCase):
    def test_a_slot_range_is_bounded_from_its_first_slot_on_both_ends_without_a_sum_that_wraps(self):
        reg = registry(SLOTTED)
        bound = "start > 14u || count > 14u - start"
        self.assertIn(f"if ({bound}) return false;", d3d_emit.emit_server_cpp(reg))
        self.assertIn(f"if ({bound} || (count != 0u && views == nullptr)) return abandon(t);",
                      d3d_emit.emit_client_cpp(reg))
        self.assertNotIn("start + count", d3d_emit.emit_server_cpp(reg))

    def test_an_array_with_no_first_slot_keeps_its_count_bound(self):
        reg = registry(SLOTTED.replace(" from start", ""))
        self.assertIn("if (count > 14u) return false;", d3d_emit.emit_server_cpp(reg))

    def test_the_first_slot_is_an_earlier_u32(self):
        for wrong in ("u32 views[count] max 14 from absent", "u32 views[count] max 14 from views"):
            with self.subTest(wrong=wrong):
                with self.assertRaises(d3d_model.RegistryError):
                    registry(SLOTTED.replace("u32 views[count] max 14 from start", wrong))
        with self.assertRaises(d3d_model.RegistryError):
            registry(SLOTTED.replace('"u32 start", "u32 count", "u32 views[count] max 14 from start"',
                                     '"u32 count", "u32 views[count] max 14 from start", "u32 start"'))

    def test_every_command_filling_host_slots_names_its_first_slot(self):
        for name, commands in SLOT_RANGES.items():
            reg = d3d_model.load(REGISTRIES / name)
            by_name = {command.name: command for command in reg.commands}
            for command, first in commands.items():
                with self.subTest(registry=name, command=command):
                    arrays = [p for p in by_name[command].params if p.is_array]
                    self.assertEqual([p.start for p in arrays][-1], first)


if __name__ == "__main__":
    unittest.main()
