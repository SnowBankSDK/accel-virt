from __future__ import annotations

import re

from pathlib import Path

from ..ir import Command, Param, Registry
from .command_extensions import DEVICE_LEVEL_HANDLES, INSTANCE_LEVEL_HANDLES
from .common import GENERATED_BANNER, header_guard, write


def _param_cpp(t) -> str:
    s = t.base
    eff_ptr = t.pointer_depth + (1 if t.fixed_dim is not None else 0)
    if eff_ptr:
        s += "*" * eff_ptr
    if t.is_const:
        s = "const " + s
    return s


def _signature(cmd: Command, body: str = "") -> str:
    parts = []
    for p in cmd.params:
        used = body and re.search(r"\b" + re.escape(p.name) + r"\b", body) is not None
        parts.append(f"{_param_cpp(p.type)} {p.name}" if used else f"{_param_cpp(p.type)}")
    return f"{cmd.return_type.cpp()} on_{cmd.name}({', '.join(parts)})"


def _is_count_param(cmd: Command, idx: int) -> bool:
    if idx + 1 >= len(cmd.params):
        return False
    a, b = cmd.params[idx], cmd.params[idx + 1]
    if a.type.base not in ("uint32_t", "size_t"):
        return False
    if a.type.pointer_depth != 1 or b.type.pointer_depth != 1:
        return False
    return b.len_expr == a.name


def _default_body(cmd: Command) -> list[str]:
    body: list[str] = []
    for i, p in enumerate(cmd.params):
        if _is_count_param(cmd, i):
            body.append(
                f"        if ({p.name} != nullptr) {{ *{p.name} = 0; }}"
            )
    if cmd.return_type.base != "void":
        body.append("        return VK_SUCCESS;")
    return body


def _emit_default(reg: Registry) -> str:
    lines: list[str] = [
        GENERATED_BANNER,
        "",
        "#include <stdint.h>",
        "",
        "#include <vulkan/vulkan_core.h>",
        "",
        '#include "vk_dispatch_server.h"',
        "",
        "namespace av::vkproto {",
        "",
        "// Concrete ServerDispatch with a no-op default for every command.",
        "// Subclasses override only the methods they care about; new commands",
        "// added to the codegen profile inherit a sane default automatically.",
        "class DefaultServerDispatch : public ServerDispatch {",
        "public:",
        "    // Every number is a handle and nothing is remembered, as the",
        "    // commands do nothing: there is no driver behind them to protect.",
        "    bool handle_for(HandleKind, uint64_t wire, uint64_t& handle) const override {",
        "        handle = wire;",
        "        return true;",
        "    }",
        "    uint64_t template_bytes(VkDescriptorUpdateTemplate) const override { return 0; }",
        "    void made(HandleKind, uint64_t) override {}",
        "    bool room_for(uint64_t) override { return true; }",
        "    void made_through(uint64_t) override {}",
        "    void ended(uint64_t) override {}",
        "    void children_ended(uint64_t) override {}",
        "",
    ]
    for cmd in sorted(reg.commands.values(), key=lambda c: c.cmd_id):
        body = _default_body(cmd)
        if not body:
            lines.append(f"    {_signature(cmd)} override {{}}")
        else:
            lines.append(f"    {_signature(cmd, chr(10).join(body))} override {{")
            lines.extend(body)
            lines.append("    }")
    lines.append("};")
    lines.append("")
    lines.append("}  // namespace av::vkproto")
    lines.append("")
    return "\n".join(lines[1:])


def _real_call_args(cmd: Command) -> list[str]:
    out: list[str] = []
    for p in cmd.params:
        if p.type.base == "VkAllocationCallbacks":
            out.append("nullptr")
        else:
            out.append(p.name)
    return out


def _resolved_through(cmd: Command) -> str:
    """Whose entry point an extension command calls: the device's (vkGetDeviceProcAddr on the VkDevice owning its
    first parameter) or the instance's (vkGetInstanceProcAddr on the VkInstance owning it). There is no third
    answer: an entry point taken from anything but the call's own object is another object's."""
    first = cmd.params[0].type if cmd.params else None
    if first is not None and first.pointer_depth == 0 and first.base in DEVICE_LEVEL_HANDLES:
        return "device"
    if first is not None and first.pointer_depth == 0 and first.base in INSTANCE_LEVEL_HANDLES:
        return "instance"
    raise SystemExit(f"{cmd.name}: an extension command needs an instance or device as its first parameter "
                     "to resolve its entry point through")


def _device_entries(reg: Registry) -> list[Command]:
    return [cmd for cmd in sorted(reg.commands.values(), key=lambda c: c.cmd_id)
            if cmd.extension_only and _resolved_through(cmd) == "device"]


def _emit_device_entries(reg: Registry) -> str:
    entries = _device_entries(reg)
    lines: list[str] = [
        GENERATED_BANNER,
        "",
        "#include <stdint.h>",
        "",
        "namespace av::vkproto {",
        "",
        "// The extension commands RealVulkanDispatch calls through a device: each",
        "// one's slot among the entry points vkGetDeviceProcAddr resolved for one",
        "// VkDevice, and the name it was resolved by.",
        "enum class DeviceEntry : uint16_t {",
    ]
    lines.extend(f"    {cmd.name}," for cmd in entries)
    lines += [
        "};",
        "",
        f"inline constexpr uint32_t kDeviceEntryCount = {len(entries)}u;",
        "",
        "inline constexpr const char* kDeviceEntryNames[kDeviceEntryCount] = {",
    ]
    lines.extend(f'    "{cmd.name}",' for cmd in entries)
    lines += [
        "};",
        "",
        "}  // namespace av::vkproto",
        "",
    ]
    return "\n".join(lines[1:])


def _resolution(cmd: Command) -> str:
    owner = _resolved_through(cmd)
    first = cmd.params[0].name
    if owner == "device":
        return f"device_entry(reinterpret_cast<uint64_t>({first}), DeviceEntry::{cmd.name})"
    return f'instance_entry(reinterpret_cast<uint64_t>({first}), "{cmd.name}")'


def _extension_body(cmd: Command, sig: str, args: str) -> list[str]:
    body = [
        f"    {sig} override {{",
        f"        const auto resolved = reinterpret_cast<PFN_{cmd.name}>({_resolution(cmd)});",
        "        if (resolved == nullptr) {",
        f'            unresolved("{cmd.name}");',
    ]
    if cmd.return_type.base == "void":
        body.append("            return;")
    elif cmd.return_type.base == "VkResult":
        body.append("            return VK_ERROR_DEVICE_LOST;")
    else:
        body.append(f"            return {cmd.return_type.cpp()}{{}};")
    body.append("        }")
    call = f"resolved({args})"
    body.append(f"        {call};" if cmd.return_type.base == "void" else f"        return {call};")
    body.append("    }")
    return body


def _emit_real(reg: Registry) -> str:
    lines: list[str] = [
        GENERATED_BANNER,
        "",
        "#include <stdint.h>",
        "",
        "#include <vulkan/vulkan_core.h>",
        "",
        '#include "vk_device_entries.h"',
        '#include "vk_dispatch_server.h"',
        "",
        "namespace av::vkproto {",
        "",
        "// Concrete ServerDispatch that forwards every command into the host",
        "// Vulkan loader. Use this when the server should drive a real GPU.",
        "// VkAllocationCallbacks parameters are always replaced with nullptr",
        "// — the AV protocol does not forward the client's allocator.",
        "// The loader exports no extension command, so each one calls the entry",
        "// point of the object it is for: the device owning its first parameter,",
        "// or the instance owning it. Nothing is resolved through any other object,",
        "// which may not have enabled the extension or may be gone.",
        "class RealVulkanDispatch : public ServerDispatch {",
        "public:",
    ]
    for cmd in sorted(reg.commands.values(), key=lambda c: c.cmd_id):
        args = ", ".join(_real_call_args(cmd))
        sig = _signature(cmd, args)
        if cmd.extension_only:
            lines.extend(_extension_body(cmd, sig, args))
            continue
        call = f"::{cmd.alias_of or cmd.name}({args})"
        if cmd.return_type.base == "void":
            lines.extend([f"    {sig} override {{", f"        {call};", "    }"])
        else:
            lines.extend([f"    {sig} override {{", f"        return {call};", "    }"])

    lines += [
        "",
        "protected:",
        "    // The entry point of a DeviceEntry, as vkGetDeviceProcAddr answered it for",
        "    // the VkDevice that owns `handle` (that device, or a queue or command",
        "    // buffer of it): null when no device owns `handle` or its device has none.",
        "    virtual PFN_vkVoidFunction device_entry(uint64_t handle, DeviceEntry entry) = 0;",
        "    // The entry point vkGetInstanceProcAddr answers for `name` on the",
        "    // VkInstance that owns `handle` (that instance or a physical device of",
        "    // it): null when no instance owns `handle` or its instance has none.",
        "    virtual PFN_vkVoidFunction instance_entry(uint64_t handle, const char* name) = 0;",
        "    // Called before a command whose object answered no entry point for it",
        "    // returns without reaching the driver: the device is lost, as the",
        "    // command's work or answer would otherwise be dropped unseen.",
        "    virtual void unresolved(const char* name) = 0;",
        "};",
        "",
        "}  // namespace av::vkproto",
        "",
    ]
    return "\n".join(lines[1:])


def emit(reg: Registry, out_dir: Path) -> None:
    write(out_dir / "vk_default_dispatch.h", header_guard(_emit_default(reg)))
    write(out_dir / "vk_device_entries.h", header_guard(_emit_device_entries(reg)))
    write(out_dir / "vk_real_dispatch.h", header_guard(_emit_real(reg)))
