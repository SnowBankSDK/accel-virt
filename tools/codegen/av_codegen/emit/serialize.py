from __future__ import annotations

import re
from pathlib import Path

from ..ir import Registry, Struct, StructMember
from . import classify
from .common import GENERATED_BANNER, header_guard, write


def _referenced_handle_names(reg: Registry) -> list[str]:
    seen: set[str] = set()
    for cmd in reg.commands.values():
        if cmd.return_type.base in reg.handles:
            seen.add(cmd.return_type.base)
        for p in cmd.params:
            if p.type.base in reg.handles:
                seen.add(p.type.base)
    for s in reg.structs.values():
        for m in s.members:
            if m.type.base in reg.handles:
                seen.add(m.type.base)
    return sorted(seen)


def handle_kind(name: str) -> str:
    return re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "_", name[2:]).lower()


def _emit_handle_helpers(name: str) -> list[str]:
    kind = handle_kind(name)
    return [
        f"inline void serialize_{name}(::av::WireWriter& buf, HandleTranslation& handles, {name} v) noexcept {{",
        f"    buf.write_pod(handles.wire_for(HandleKind::{kind}, as_number(v)));",
        "}",
        "",
        "[[nodiscard]] inline bool "
        f"deserialize_{name}(::av::WireReader& r, const HandleTranslation& handles, {name}& out) noexcept {{",
        "    uint64_t raw = 0;",
        "    if (!r.read_pod(raw)) {",
        "        return false;",
        "    }",
        "    uint64_t named = 0;",
        f"    if (!handles.handle_for(HandleKind::{kind}, raw, named)) {{",
        "        return false;",
        "    }",
        f"    out = as_handle<{name}>(named);",
        "    return true;",
        "}",
        "",
    ]


_CARRIERS: dict[int, tuple[Registry, frozenset[str]]] = {}


def carriers(reg: Registry) -> frozenset[str]:
    # Kept with the registry itself: an id alone is reused once a registry
    # is gone, and a later one would be answered for the earlier.
    key = id(reg)
    if key in _CARRIERS and _CARRIERS[key][0] is reg:
        return _CARRIERS[key][1]
    direct = ("pnext", "nested_handle", "handle_array", "template_blob", "handle_fixed_array",
              "object_handle")
    found = {name for name in BESPOKE_STRUCT_BODIES if name in reg.structs}
    for s in reg.structs.values():
        if s.is_union:
            continue
        if any(_classify_member(reg, m) in direct for m in s.members):
            found.add(s.name)
    nested = ("nested_struct", "struct_array", "optional_struct_ptr", "fixed_array")
    grew = True
    while grew:
        grew = False
        for s in reg.structs.values():
            if s.name in found or s.is_union:
                continue
            if any(m.type.base in found and _classify_member(reg, m) in nested for m in s.members):
                found.add(s.name)
                grew = True
    _CARRIERS[key] = (reg, frozenset(found))
    return _CARRIERS[key][1]


def serialize_call(reg: Registry, type_name: str, buf: str, value: str, via: str = "handles") -> str:
    if type_name in reg.handles or type_name in carriers(reg):
        return f"serialize_{type_name}({buf}, {via}, {value})"
    return f"serialize_{type_name}({buf}, {value})"


def deserialize_call(reg: Registry, type_name: str, r: str, out: str, arena: str,
                     via: str = "handles") -> str:
    if type_name in reg.handles:
        return f"deserialize_{type_name}({r}, {via}, {out})"
    if type_name in carriers(reg):
        return f"deserialize_{type_name}({r}, {via}, {out}, {arena})"
    return f"deserialize_{type_name}({r}, {out}, {arena})"


def _len_components(m: StructMember) -> list[str]:
    if not m.len_expr:
        return []
    return [s.strip() for s in m.len_expr.split(",") if s.strip()]


def _expr_to_cpp(expr: str, prefix: str) -> str:
    import re

    def sub(m: "re.Match[str]") -> str:
        name = m.group(0)
        if name.startswith("VK_"):
            return name
        return f"as_number({prefix}{name})"

    return re.sub(r"\b([a-zA-Z_][a-zA-Z_0-9]*)\b", sub, expr)


_TEMPLATE_SIBLINGS: dict[int, str | None] = {}


def _template_sibling(reg: Registry, m: StructMember) -> str | None:
    key = id(m)
    if key not in _TEMPLATE_SIBLINGS:
        found = None
        for owner in reg.structs.values():
            if any(member is m for member in owner.members):
                found = next((o.name for o in owner.members
                              if o.type.base == classify.TEMPLATE_HANDLE and o.type.pointer_depth == 0), None)
                break
        _TEMPLATE_SIBLINGS[key] = found
    return _TEMPLATE_SIBLINGS[key]


def _classify_member(reg: Registry, m: StructMember) -> str:
    if m.name == "pNext":
        return "pnext"
    if m.type.base.startswith("PFN_"):
        return "function_pointer"
    if m.object_type is not None:
        return "object_handle"
    if m.type.is_fixed_array:
        if m.type.base in reg.handles:
            return "handle_fixed_array"
        return "fixed_array"

    if m.type.pointer_depth == 0:
        if m.type.base in reg.structs:
            return "nested_struct"
        if m.type.base in reg.handles:
            return "nested_handle"
        return "pod"

    parts = _len_components(m)

    if m.type.pointer_depth == 1:
        if m.type.base == "char":
            if parts == ["null-terminated"]:
                return "string"
            return "unknown_ptr"
        if m.type.base == "void":
            if parts:
                return "void_blob"
            if _template_sibling(reg, m) is not None:
                return "template_blob"
            return "unknown_ptr"
        if m.type.base in reg.structs:
            if not parts:
                return "optional_struct_ptr"
            return "struct_array"
        if m.type.base in reg.handles and parts:
            return "handle_array"
        if parts:
            return "pod_array"
        return "unknown_ptr"

    if m.type.pointer_depth == 2:
        if m.type.base == "char" and parts and parts[-1] == "null-terminated":
            return "string_array"
        return "unknown_ptr"

    return "unknown_ptr"


CALLER_ARRAY_KINDS = ("handle_array", "pod_array", "struct_array")


def caller_arrays(reg: Registry, s: Struct) -> list[tuple[StructMember, StructMember]]:
    members = {m.name: m for m in s.members}
    pairs: list[tuple[StructMember, StructMember]] = []
    for m in s.members:
        if m.type.is_const or _classify_member(reg, m) not in CALLER_ARRAY_KINDS:
            continue
        parts = _len_components(m)
        count = members.get(parts[0]) if len(parts) == 1 else None
        if count is None or count.type.base != "uint32_t" or count.type.pointer_depth != 0:
            continue
        if sum(1 for other in s.members if _len_components(other)[:1] == [count.name]) != 1:
            continue
        pairs.append((m, count))
    return pairs


def _output_structs(reg: Registry) -> set[str]:
    found: set[str] = set()
    for cmd in reg.commands.values():
        for index, p in enumerate(cmd.params):
            kind = classify.classify(reg, p, cmd.params)
            paired = index > 0 and classify.is_count_array_pair(cmd.params, index - 1)
            if kind in ("out_struct", "out_struct_array") or (paired and p.type.base in reg.structs):
                found.add(p.type.base)
    chain = _chain_nodes(reg)
    grew = True
    while grew:
        grew = False
        reached = {m.type.base for name in found for m in reg.structs[name].members
                   if m.type.base in reg.structs and m.name != "pNext"}
        reached |= {s.name for s in chain if found.intersection(s.extends)}
        if not reached <= found:
            found |= reached
            grew = True
    return found


def _fixed_array_bounds(s: Struct) -> dict[str, str]:
    members = {m.name: m for m in s.members}
    bounds: dict[str, str] = {}
    for m in s.members:
        count = members.get(m.len_expr or "")
        if not m.type.is_fixed_array or count is None or count.type.base != "uint32_t":
            continue
        bounds[count.name] = m.type.api_constant or f"{m.type.fixed_dim}u"
    return bounds


def _deserialize_bounded_count(count: StructMember, bound: str) -> list[str]:
    answered = f"{count.name}_answered"
    return [
        "    {",
        f"        decltype(out->{count.name}) {answered}{{}};",
        f"        if (!r.read_pod({answered})) {{ return false; }}",
        f"        if ({answered} > {bound}) {{ return false; }}",
        f"        out->{count.name} = {answered};",
        "    }",
    ]


def _deserialize_caller_array(reg: Registry, m: StructMember, count: StructMember) -> list[str]:
    kind = _classify_member(reg, m)
    answered = f"{count.name}_answered"
    if kind in ("struct_array", "handle_array"):
        def read(array: str) -> str:
            element = f"&{array}[i]" if kind == "struct_array" else f"{array}[i]"
            return deserialize_call(reg, m.type.base, "r", element, "arena")
    else:
        def read(array: str) -> str:
            return f"r.read_pod({array}[i])"
    return [
        "    {",
        "        uint8_t present = 0;",
        "        if (!r.read_pod(present)) { return false; }",
        f"        if (out->{m.name} != nullptr) {{",
        f"            if ({answered} > out->{count.name}) {{ return false; }}",
        f"            if (present == 0 && {answered} != 0) {{ return false; }}",
        f"            for (uint32_t i = 0; i < {answered}; ++i) {{",
        f"                if (!{read('out->' + m.name)}) {{ return false; }}",
        "            }",
        f"            out->{count.name} = {answered};",
        "        } else {",
        f"            out->{count.name} = {answered};",
        f"            if (present != 0 && {answered} != 0) {{",
        f"                auto* arr = arena.allocate<{m.type.base}>(static_cast<size_t>({answered}));",
        f"                for (uint32_t i = 0; i < {answered}; ++i) {{",
        f"                    if (!{read('arr')}) {{ return false; }}",
        "                }",
        f"                out->{m.name} = arr;",
        "            }",
        "        }",
        "    }",
    ]


def _is_size_t(m) -> bool:
    return classify.is_machine_width(m.type)


def _raw_copyable(reg: Registry, type_name: str) -> bool:
    if type_name in reg.handles or type_name in classify.MACHINE_WIDTH_TYPES or type_name.startswith("PFN_"):
        return False
    s = reg.structs.get(type_name)
    if s is None:
        return True
    return all(m.type.pointer_depth == 0 and _raw_copyable(reg, m.type.base) for m in s.members)


def _refuse_function_pointer(owner: Struct, m: StructMember) -> SystemExit:
    return SystemExit(f"{owner.name}::{m.name} is a function pointer: a guest's code address means "
                      "nothing to the host, and the host must never call one")


def _object_type_member(owner: Struct, m: StructMember) -> str:
    names = [member.name for member in owner.members]
    sibling = next((member for member in owner.members if member.name == m.object_type), None)
    if sibling is None or sibling.type.base != "VkObjectType" or names.index(sibling.name) > names.index(m.name):
        raise SystemExit(f"{owner.name}::{m.name} names its handle's type in {m.object_type!r}, which is not "
                         "a VkObjectType decoded before it: the handle cannot be translated")
    return sibling.name


def _fixed_handle_count(owner: Struct, m: StructMember) -> str:
    names = [member.name for member in owner.members]
    count = next((member for member in owner.members if member.name == m.len_expr), None)
    if count is None or count.type.base != "uint32_t" or names.index(count.name) > names.index(m.name):
        raise SystemExit(f"{owner.name}::{m.name} is a fixed array of handles with no uint32_t count before it: "
                         "the handles that are there cannot be told from the slots that are not")
    return count.name


def answered_handles(reg: Registry, s: Struct) -> StructMember | None:
    return next((m for m in s.members if _classify_member(reg, m) == "handle_fixed_array"
                 and reg.handles[m.type.base].dispatchable), None)


def _fixed_bound(m: StructMember) -> str:
    return m.type.api_constant or f"{m.type.fixed_dim}u"


def _serialize_member(reg: Registry, m: StructMember, owner: Struct, root: str | None = None) -> list[str]:
    kind = _classify_member(reg, m)
    if kind == "pnext":
        return [f"    serialize_pnext_chain(buf, handles, v.pNext, {root or chain_root(owner.name)});"]
    limited = limited_member(reg, owner, m)
    if limited is not None:
        return [f"    serialize_{m.type.base}_within(buf, handles, v.{m.name}, {chain_root(limited)});"]
    if kind == "function_pointer":
        raise _refuse_function_pointer(owner, m)
    if kind == "object_handle":
        return [f"    serialize_object_handle(buf, handles, v.{_object_type_member(owner, m)}, v.{m.name});"]
    if kind == "handle_fixed_array":
        count = _fixed_handle_count(owner, m)
        bound = _fixed_bound(m)
        return [
            "    {",
            f"        const uint32_t av_n = as_number(v.{count}) < {bound} "
            f"? static_cast<uint32_t>(as_number(v.{count})) : {bound};",
            "        for (uint32_t i = 0; i < av_n; ++i) {",
            f"            serialize_{m.type.base}(buf, handles, v.{m.name}[i]);",
            "        }",
            "    }",
        ]
    if kind == "fixed_array" and m.type.base in reg.structs:
        # Element by element, as the structure crosses anywhere else: a
        # copy of the array would carry each element's padding, the bytes
        # of the host's stack the driver never wrote.
        return [
            f"    for (size_t i = 0; i < sizeof(v.{m.name}) / sizeof(v.{m.name}[0]); ++i) {{",
            f"        {serialize_call(reg, m.type.base, 'buf', f'v.{m.name}[i]')};",
            "    }",
        ]
    if kind == "fixed_array":
        if not _raw_copyable(reg, m.type.base):
            raise SystemExit(f"{owner.name}::{m.name} is a fixed array of {m.type.base}, whose width differs "
                             "between a 32-bit guest and a 64-bit host: it needs a per-element encoding")
        return [f"    buf.write(&v.{m.name}[0], sizeof(v.{m.name}));"]
    if kind in ("nested_struct", "nested_handle"):
        return [f"    {serialize_call(reg, m.type.base, 'buf', f'v.{m.name}')};"]
    if kind == "pod":
        if classify.is_machine_width(m.type):
            return [f"    buf.write_pod<uint64_t>(v.{m.name});"]
        return [f"    buf.write_pod(v.{m.name});"]
    if kind == "string":
        return [
            "    {",
            f"        const char* s = v.{m.name};",
            "        if (s == nullptr) {",
            "            buf.write_varint(0);",
            "        } else {",
            "            const size_t n = __builtin_strlen(s) + 1u;",
            "            buf.write_varint(n);",
            "            buf.write(s, n);",
            "        }",
            "    }",
        ]
    if kind == "optional_struct_ptr":
        return [
            "    {",
            f"        const auto* p = v.{m.name};",
            "        if (p == nullptr) {",
            "            buf.write_pod<uint8_t>(0);",
            "        } else {",
            "            buf.write_pod<uint8_t>(1);",
            f"            {serialize_call(reg, m.type.base, 'buf', '*p')};",
            "        }",
            "    }",
        ]
    if kind == "struct_array":
        count = _len_components(m)[0]
        return [
            "    {",
            f"        const uint8_t present = v.{m.name} != nullptr ? 1 : 0;",
            "        buf.write_pod(present);",
            "        if (present) {",
            f"            for (uint32_t i = 0; i < static_cast<uint32_t>({_expr_to_cpp(count, "v.")}); ++i) {{",
            f"                {serialize_call(reg, m.type.base, 'buf', f'v.{m.name}[i]')};",
            "            }",
            "        }",
            "    }",
        ]
    if kind == "pod_array":
        count = _len_components(m)[0]
        return [
            "    {",
            f"        const uint8_t present = v.{m.name} != nullptr ? 1 : 0;",
            "        buf.write_pod(present);",
            "        if (present) {",
            f"            for (uint32_t i = 0; i < static_cast<uint32_t>({_expr_to_cpp(count, "v.")}); ++i) {{",
            (f"                buf.write_pod<uint64_t>(v.{m.name}[i]);"
             if _is_size_t(m) else f"                buf.write_pod(v.{m.name}[i]);"),
            "            }",
            "        }",
            "    }",
        ]
    if kind == "template_blob":
        template = _template_sibling(reg, m)
        return [
            "    {",
            f"        const uint64_t av_blob = v.{m.name} != nullptr ? handles.template_bytes(v.{template}) : 0;",
            "        buf.write_varint(av_blob);",
            f"        if (av_blob != 0) {{ buf.write(v.{m.name}, static_cast<size_t>(av_blob)); }}",
            "    }",
        ]
    if kind == "void_blob":
        size = _len_components(m)[0]
        return [
            "    {",
            f"        const uint8_t present = v.{m.name} != nullptr ? 1 : 0;",
            "        buf.write_pod(present);",
            f"        if (present && {_expr_to_cpp(size, "v.")} != 0) {{",
            f"            buf.write(v.{m.name}, static_cast<size_t>({_expr_to_cpp(size, "v.")}));",
            "        }",
            "    }",
        ]
    if kind == "handle_array":
        count = _len_components(m)[0]
        return [
            "    {",
            f"        const uint8_t present = v.{m.name} != nullptr ? 1 : 0;",
            "        buf.write_pod(present);",
            "        if (present) {",
            f"            for (uint32_t i = 0; i < static_cast<uint32_t>({_expr_to_cpp(count, "v.")}); ++i) {{",
            f"                {serialize_call(reg, m.type.base, 'buf', f'v.{m.name}[i]')};",
            "            }",
            "        }",
            "    }",
        ]
    if kind == "string_array":
        count = _len_components(m)[0]
        return [
            "    {",
            f"        const uint8_t present = v.{m.name} != nullptr ? 1 : 0;",
            "        buf.write_pod(present);",
            "        if (present) {",
            f"            for (uint32_t i = 0; i < static_cast<uint32_t>({_expr_to_cpp(count, "v.")}); ++i) {{",
            f"                const char* s = v.{m.name}[i];",
            "                if (s == nullptr) {",
            "                    buf.write_varint(0);",
            "                } else {",
            "                    const size_t n = __builtin_strlen(s) + 1u;",
            "                    buf.write_varint(n);",
            "                    buf.write(s, n);",
            "                }",
            "            }",
            "        }",
            "    }",
        ]
    return [
        f"    // TODO: unhandled member shape {kind!r} for {m.name!r} ({m.type.cpp()})",
        f"    (void)v.{m.name};",
    ]


def _refuse_absent(m: StructMember, length: str) -> list[str]:
    if not m.required:
        return []
    return [f"        if (!present && {_expr_to_cpp(length, "out->")} != 0) {{ return false; }}"]


def _refuse_unsent(length: str) -> list[str]:
    return [f"            if (static_cast<size_t>({_expr_to_cpp(length, "out->")}) > r.remaining()) {{ return false; }}"]


def _zero_absent(m: StructMember, length: str, element: str) -> list[str]:
    if not m.conditional:
        return []
    count = _expr_to_cpp(length, "out->")
    return [
        f"        if (out->{m.name} == nullptr && {count} != 0) {{",
        f"            auto* zeroes = arena.allocate<{element}>(static_cast<size_t>({count}));",
        f"            for (uint32_t i = 0; i < static_cast<uint32_t>({count}); ++i) {{ zeroes[i] = {element}{{}}; }}",
        f"            out->{m.name} = zeroes;",
        "        }",
    ]


def _absent_struct(m: StructMember) -> list[str]:
    if m.required:
        return ["            return false;"]
    if m.conditional:
        return [
            f"            auto* zeroes = arena.allocate<{m.type.base}>();",
            f"            *zeroes = {m.type.base}{{}};",
            f"            out->{m.name} = zeroes;",
        ]
    return [f"            out->{m.name} = nullptr;"]


def _deserialize_fixed_handles(reg: Registry, m: StructMember, owner: Struct) -> list[str]:
    count = _fixed_handle_count(owner, m)
    lines = [
        f"    for (uint32_t i = 0; i < {_fixed_bound(m)}; ++i) {{",
        f"        if (i >= as_number(out->{count})) {{",
        f"            out->{m.name}[i] = {{}};",
        "            continue;",
        "        }",
    ]
    if not reg.handles[m.type.base].dispatchable:
        return lines + [
            f"        if (!deserialize_{m.type.base}(r, handles, out->{m.name}[i])) {{ return false; }}",
            "    }",
        ]
    return lines + [
        "        uint64_t raw = 0;",
        "        if (!r.read_pod(raw)) { return false; }",
        "        uint64_t named = 0;",
        f"        if (!handles.handle_for(HandleKind::{handle_kind(m.type.base)}, raw, named)) {{ return false; }}",
        f"        out->{m.name}[i] = as_handle<{m.type.base}>(named);",
        "        if (answered != nullptr) { answered[i] = named; }",
        "    }",
    ]


def _deserialize_member(reg: Registry, m: StructMember, owner: Struct, root: str | None = None) -> list[str]:
    kind = _classify_member(reg, m)
    limited = limited_member(reg, owner, m)
    if limited is not None:
        return [
            f"    if (!deserialize_{m.type.base}_within(r, handles, &out->{m.name}, arena, "
            f"{chain_root(limited)})) {{ return false; }}",
        ]
    if m.name == "sType" and any(v.startswith("VK_STRUCTURE_TYPE") for v in m.values):
        # The type a structure is, is the one its place on the wire says,
        # never the one a guest wrote into it.
        return [
            "    if (!r.read_pod(out->sType)) { return false; }",
            f"    out->sType = {_stype_of(owner)};",
        ]
    if kind == "pnext":
        return [
            "    if (!deserialize_pnext_chain(r, handles, "
            f"reinterpret_cast<VkBaseOutStructure*>(out), arena, {root or chain_root(owner.name)})) "
            "{ return false; }",
        ]
    if kind == "function_pointer":
        raise _refuse_function_pointer(owner, m)
    if kind == "object_handle":
        return [
            f"    if (!deserialize_object_handle(r, handles, out->{_object_type_member(owner, m)}, "
            f"out->{m.name})) {{ return false; }}",
        ]
    if kind == "handle_fixed_array":
        return _deserialize_fixed_handles(reg, m, owner)
    if kind == "fixed_array" and m.type.base in reg.structs:
        return [
            f"    for (size_t i = 0; i < sizeof(out->{m.name}) / sizeof(out->{m.name}[0]); ++i) {{",
            f"        if (!{deserialize_call(reg, m.type.base, 'r', f'&out->{m.name}[i]', 'arena')}) {{ return false; }}",
            "    }",
        ]
    if kind == "fixed_array":
        return [
            f"    if (!r.read(&out->{m.name}[0], sizeof(out->{m.name}))) {{ return false; }}"
        ]
    if kind == "nested_struct":
        return [
            f"    if (!{deserialize_call(reg, m.type.base, 'r', f'&out->{m.name}', 'arena')}) {{ return false; }}"
        ]
    if kind == "nested_handle":
        refuse = (
            [f"    if (out->{m.name} == VK_NULL_HANDLE) {{ return false; }}"]
            if m.handle_required and not reg.handles[m.type.base].dispatchable
            else []
        )
        return [
            f"    if (!{deserialize_call(reg, m.type.base, 'r', f'out->{m.name}', 'arena')}) {{ return false; }}",
            *refuse,
        ]
    if kind == "pod":
        if _is_size_t(m):
            return [
                "    {",
                "        uint64_t av_wide = 0;",
                "        if (!r.read_pod(av_wide)) { return false; }",
                f"        out->{m.name} = static_cast<decltype(out->{m.name})>(av_wide);",
                "    }",
            ]
        return [f"    if (!r.read_pod(out->{m.name})) {{ return false; }}"]
    if kind == "string":
        absent = (
            [
                "            char* empty = arena.allocate_chars(1u);",
                "            empty[0] = '\\0';",
                f"            out->{m.name} = empty;",
            ]
            if m.required
            else [f"            out->{m.name} = nullptr;"]
        )
        return [
            "    {",
            "        uint64_t n = 0;",
            "        if (!r.read_varint(n)) { return false; }",
            "        if (n == 0) {",
            *absent,
            "        } else {",
            "            // One byte more than the wire said, and a zero in it: the",
            "            // length is the guest's and a host API will strcmp what it",
            "            // is handed. A fuzzer found this in vkCreateInstance",
            "            // (feature 042).",
            "            if (n > r.remaining()) { return false; }",
            "            char* s = arena.allocate_chars(static_cast<size_t>(n) + 1u);",
            "            if (!r.read(s, static_cast<size_t>(n))) { return false; }",
            "            s[n] = '\\0';",
            f"            out->{m.name} = s;",
            "        }",
            "    }",
        ]
    if kind == "optional_struct_ptr":
        return [
            "    {",
            "        uint8_t present = 0;",
            "        if (!r.read_pod(present)) { return false; }",
            "        if (present == 0) {",
            *_absent_struct(m),
            "        } else {",
            f"            auto* p = arena.allocate<{m.type.base}>();",
            f"            if (!{deserialize_call(reg, m.type.base, 'r', 'p', 'arena')}) {{ return false; }}",
            f"            out->{m.name} = p;",
            "        }",
            "    }",
        ]
    if kind == "struct_array":
        count = _len_components(m)[0]
        return [
            "    {",
            "        uint8_t present = 0;",
            "        if (!r.read_pod(present)) { return false; }",
            *_refuse_absent(m, count),
            f"        if (!present || {_expr_to_cpp(count, "out->")} == 0) {{",
            f"            out->{m.name} = nullptr;",
            "        } else {",
            *_refuse_unsent(count),
            f"            auto* arr = arena.allocate<{m.type.base}>(static_cast<size_t>({_expr_to_cpp(count, "out->")}));",
            f"            for (uint32_t i = 0; i < static_cast<uint32_t>({_expr_to_cpp(count, "out->")}); ++i) {{",
            f"                if (!{deserialize_call(reg, m.type.base, 'r', '&arr[i]', 'arena')}) {{ return false; }}",
            "            }",
            f"            out->{m.name} = arr;",
            "        }",
            *_zero_absent(m, count, m.type.base),
            "    }",
        ]
    if kind == "template_blob":
        template = _template_sibling(reg, m)
        return [
            "    {",
            "        uint64_t av_blob = 0;",
            "        if (!r.read_varint(av_blob)) { return false; }",
            f"        if (av_blob != handles.template_bytes(out->{template})) {{ return false; }}",
            "        if (av_blob == 0) {",
            f"            out->{m.name} = nullptr;",
            "        } else {",
            "            if (av_blob > r.remaining()) { return false; }",
            "            char* blob = arena.allocate_chars(static_cast<size_t>(av_blob));",
            "            if (blob == nullptr || !r.read(blob, static_cast<size_t>(av_blob))) { return false; }",
            f"            out->{m.name} = blob;",
            "        }",
            "    }",
        ]
    if kind == "void_blob":
        size = _len_components(m)[0]
        return [
            "    {",
            "        uint8_t present = 0;",
            "        if (!r.read_pod(present)) { return false; }",
            *_refuse_absent(m, size),
            f"        if (!present || {_expr_to_cpp(size, "out->")} == 0) {{",
            f"            out->{m.name} = nullptr;",
            "        } else {",
            *_refuse_unsent(size),
            f"            char* blob = arena.allocate_chars(static_cast<size_t>({_expr_to_cpp(size, "out->")}));",
            f"            if (!r.read(blob, static_cast<size_t>({_expr_to_cpp(size, "out->")}))) {{ return false; }}",
            f"            out->{m.name} = blob;",
            "        }",
            *_zero_absent(m, size, "char"),
            "    }",
        ]
    if kind == "pod_array":
        count = _len_components(m)[0]
        elem = m.type.base
        return [
            "    {",
            "        uint8_t present = 0;",
            "        if (!r.read_pod(present)) { return false; }",
            *_refuse_absent(m, count),
            f"        if (!present || {_expr_to_cpp(count, "out->")} == 0) {{",
            f"            out->{m.name} = nullptr;",
            "        } else {",
            *_refuse_unsent(count),
            f"            auto* arr = arena.allocate<{elem}>(static_cast<size_t>({_expr_to_cpp(count, "out->")}));",
            f"            for (uint32_t i = 0; i < static_cast<uint32_t>({_expr_to_cpp(count, "out->")}); ++i) {{",
            "                if (!r.read_pod(arr[i])) { return false; }",
            "            }",
            f"            out->{m.name} = arr;",
            "        }",
            *_zero_absent(m, count, elem),
            "    }",
        ]
    if kind == "handle_array":
        count = _len_components(m)[0]
        elem = m.type.base
        return [
            "    {",
            "        uint8_t present = 0;",
            "        if (!r.read_pod(present)) { return false; }",
            *_refuse_absent(m, count),
            f"        if (!present || {_expr_to_cpp(count, "out->")} == 0) {{",
            f"            out->{m.name} = nullptr;",
            "        } else {",
            *_refuse_unsent(count),
            f"            auto* arr = arena.allocate<{elem}>(static_cast<size_t>({_expr_to_cpp(count, "out->")}));",
            f"            for (uint32_t i = 0; i < static_cast<uint32_t>({_expr_to_cpp(count, "out->")}); ++i) {{",
            f"                if (!{deserialize_call(reg, elem, 'r', 'arr[i]', 'arena')}) {{ return false; }}",
            "            }",
            f"            out->{m.name} = arr;",
            "        }",
            *_zero_absent(m, count, elem),
            "    }",
        ]
    if kind == "string_array":
        count = _len_components(m)[0]
        return [
            "    {",
            "        uint8_t present = 0;",
            "        if (!r.read_pod(present)) { return false; }",
            *_refuse_absent(m, count),
            f"        if (!present || {_expr_to_cpp(count, "out->")} == 0) {{",
            f"            out->{m.name} = nullptr;",
            "        } else {",
            *_refuse_unsent(count),
            f"            auto** arr = arena.allocate<const char*>(static_cast<size_t>({_expr_to_cpp(count, "out->")}));",
            f"            for (uint32_t i = 0; i < static_cast<uint32_t>({_expr_to_cpp(count, "out->")}); ++i) {{",
            "                uint64_t n = 0;",
            "                if (!r.read_varint(n)) { return false; }",
            "                if (n == 0) {",
            "                    // An empty name, not a null one: an element of a",
            "                    // string array is a string the API will read, and a",
            "                    // null in it is a crash rather than an error. Found",
            "                    // by the fuzz target in vkCreateInstance's extension",
            "                    // list (feature 042).",
            "                    char* empty = arena.allocate_chars(1u);",
            "                    if (empty == nullptr) { return false; }",
            "                    empty[0] = '\\0';",
            "                    arr[i] = empty;",
            "                } else {",
            "                    if (n > r.remaining()) { return false; }",
            "                    char* s = arena.allocate_chars(static_cast<size_t>(n) + 1u);",
            "                    if (!r.read(s, static_cast<size_t>(n))) { return false; }",
            "                    s[n] = '\\0';",
            "                    arr[i] = s;",
            "                }",
            "            }",
            f"            out->{m.name} = arr;",
            "        }",
            "    }",
        ]
    return [
        f"    // TODO: unhandled member shape {kind!r} for {m.name!r} ({m.type.cpp()})",
        f"    (void)out->{m.name};",
    ]


_CHAIN_NODES: dict[int, tuple[Registry, list[Struct]]] = {}


def _chain_nodes(reg: Registry) -> list[Struct]:
    key = id(reg)
    if key in _CHAIN_NODES and _CHAIN_NODES[key][0] is reg:
        return _CHAIN_NODES[key][1]
    out: list[Struct] = []
    for name in reg.struct_order:
        s = reg.structs[name]
        if not s.extends or s.is_union:
            continue
        if not s.members or s.members[0].name != "sType":
            continue
        stype = next((v for v in s.members[0].values if v.startswith("VK_STRUCTURE_TYPE")), None)
        if stype is None:
            continue
        if any(_classify_member(reg, m) == "unknown_ptr" for m in s.members):
            continue
        if reg.declared_names and stype not in reg.declared_names:
            continue
        out.append(s)
    _CHAIN_NODES[key] = (reg, out)
    return out


def _stype_of(s: Struct) -> str:
    return next(v for v in s.members[0].values if v.startswith("VK_STRUCTURE_TYPE"))


def stype_of(s: Struct) -> str:
    return _stype_of(s)


def object_type_param(cmd, p) -> str:
    names = [param.name for param in cmd.params]
    sibling = next((param for param in cmd.params if param.name == p.object_type), None)
    if sibling is None or sibling.type.base != "VkObjectType" or sibling.type.pointer_depth != 0 \
            or names.index(sibling.name) > names.index(p.name):
        raise SystemExit(f"{cmd.name}({p.name}) names its handle's type in {p.object_type!r}, which is not "
                         "a VkObjectType sent before it: the handle cannot be translated")
    return sibling.name


def chain_acceptance(reg: Registry) -> dict[str, list[str]]:
    """The chain structs each structure's pNext chain may hold: those Vulkan
    says extend it, and what extends them in turn (a pipeline create info's
    own extensions follow it in VkPipelineCreateInfoKHR's chain)."""
    nodes = _chain_nodes(reg)
    extenders: dict[str, list[str]] = {}
    for node in nodes:
        for root in node.extends:
            extenders.setdefault(root, []).append(node.name)
    accepted: dict[str, list[str]] = {}
    for root in reg.structs:
        if not any(m.name == "pNext" for m in reg.structs[root].members):
            continue
        reached: list[str] = []
        queue = list(extenders.get(root, ()))
        while queue:
            name = queue.pop(0)
            if name in reached:
                continue
            reached.append(name)
            queue.extend(extenders.get(name, ()))
        accepted[root] = reached
    return accepted


def _limited_target(reg: Registry, held: str) -> tuple[str, StructMember]:
    owner, _, member = held.partition(".")
    m = next(m for m in reg.structs[owner].members if m.name == member)
    return owner, m


def limited_member(reg: Registry, owner: Struct, m: StructMember) -> str | None:
    held = f"{owner.name}.{m.name}"
    return f"{owner.name}_{m.name}" if held in reg.limited_chains else None


def limited_targets(reg: Registry) -> set[str]:
    return {_limited_target(reg, held)[1].type.base for held in reg.limited_chains}


def _decode_edges(reg: Registry, accepted: dict[str, list[str]]) -> dict[str, list[str]]:
    edges: dict[str, list[str]] = {}
    for s in reg.structs.values():
        out: list[str] = []
        for m in s.members:
            if m.name == "pNext" or m.type.base not in reg.structs:
                continue
            context = limited_member(reg, s, m)
            out.append(f"{m.type.base}@{context}" if context else m.type.base)
        edges[s.name] = out + accepted.get(s.name, [])
    for held in reg.limited_chains:
        owner, m = _limited_target(reg, held)
        target = reg.structs[m.type.base]
        context = f"{owner}_{m.name}"
        edges[f"{target.name}@{context}"] = [
            t for t in edges[target.name] if t not in accepted.get(target.name, [])
        ] + accepted.get(context, [])
    return edges


def chain_contexts(reg: Registry) -> dict[str, list[str]]:
    """The chain structs each chain may hold, by the chain's root: a
    structure's own name, or Owner_member for a structure held inside
    another whose chain is limited (the profile's limited_chains)."""
    accepted = chain_acceptance(reg)
    edges = _decode_edges(reg, accepted)

    def reaches(start: str, goal: str) -> bool:
        seen: set[str] = set()
        queue = [start]
        while queue:
            name = queue.pop()
            if name == goal:
                return True
            if name in seen:
                continue
            seen.add(name)
            queue.extend(edges.get(name, ()))
        return False

    contexts = dict(accepted)
    for held in sorted(reg.limited_chains):
        owner, m = _limited_target(reg, held)
        if m.type.base not in accepted or m.type.pointer_depth != 0 or m.type.is_fixed_array:
            raise SystemExit(f"{held}: only a structure with a chain, held by value, can have its chain limited")
        contexts[f"{owner}_{m.name}"] = [n for n in accepted[m.type.base] if not reaches(n, owner)]
    return contexts


def check_bounded_recursion(reg: Registry) -> None:
    """A decode recurses only through what a structure holds and what its own
    chain may hold, so it is bounded by the registry, never by the guest - as
    long as no structure can be reached again from itself."""
    edges = _decode_edges(reg, chain_contexts(reg))
    state: dict[str, int] = {}
    path: list[str] = []

    def visit(name: str) -> None:
        state[name] = 1
        path.append(name)
        for target in edges.get(name, ()):
            if state.get(target) == 1:
                cycle = path[path.index(target):] + [target]
                raise SystemExit("a decode could recurse without bound through " + " -> ".join(cycle)
                                 + ": limit one of the chains on it (limited_chains in the profile)")
            if target not in state:
                visit(target)
        path.pop()
        state[name] = 2

    for name in sorted(edges):
        if name not in state:
            visit(name)


def chain_root(name: str) -> str:
    return f"ChainRoot::{name}"


def _fields_head(name: str, decode: bool) -> str:
    if decode:
        return ("[[nodiscard]] inline bool "
                f"deserialize_{name}_fields(::av::WireReader& r, const HandleTranslation& handles, "
                f"{name}* out, ::av::WireArena& arena)")
    return f"inline void serialize_{name}_fields(::av::WireWriter& buf, HandleTranslation& handles, const {name}& v)"


def _chain_root_enum(reg: Registry) -> list[str]:
    return [
        "// What a pNext chain extends: a structure, or one structure as another",
        "// holds it when its chain there is limited (Owner_member).",
        "enum class ChainRoot : uint16_t {",
        *(f"    {name}," for name in sorted(chain_contexts(reg))),
        "};",
        "",
    ]


def _emit_pnext_codec(reg: Registry) -> list[str]:
    nodes = _chain_nodes(reg)
    slot = {s.name: index for index, s in enumerate(nodes)}
    roots: dict[str, list[str]] = {s.name: [] for s in nodes}
    for root, accepted in sorted(chain_contexts(reg).items()):
        for name in accepted:
            roots[name].append(chain_root(root))
    lines: list[str] = [
        "// ---- pNext chain codec ----------------------------------------------",
        "//",
        "// A chain crosses the wire flat, each structure as its type and its",
        "// fields, ended by a zero: decoding it is a loop, never a recursion a",
        "// guest can make as deep as it likes. A structure Vulkan does not let",
        "// extend the chain's root, or one the root already holds and may hold",
        "// only once, is not sent, and is refused if it arrives.",
        "",
        f"// {len(nodes)} chain-extension structs are encodable in this build.",
        f"inline constexpr uint32_t kChainNodes = {len(nodes)}u;",
        "",
        "// Where `node` sits among the encodable chain structs when Vulkan lets it",
        "// extend `root`; kChainNodes when it may not.",
        "[[nodiscard]] inline uint32_t pnext_slot(ChainRoot root, uint64_t node) {",
        "    switch (node) {",
    ]
    for s in nodes:
        allowed = roots[s.name]
        lines.append(f"    case {_stype_of(s)}:")
        if not allowed:
            lines.append("        return kChainNodes;")
            continue
        tests = " || ".join(f"root == {r}" for r in allowed)
        lines.append(f"        return ({tests}) ? {slot[s.name]}u : kChainNodes;")
    lines.extend([
        "    default:",
        "        return kChainNodes;",
        "    }",
        "}",
        "",
        "// Whether Vulkan lets the structure at `slot` appear in one chain more",
        "// than once.",
        "[[nodiscard]] inline bool pnext_repeats(uint32_t slot) {",
    ])
    repeating = [s for s in nodes if s.allow_duplicate]
    if repeating:
        lines.append("    switch (slot) {")
        lines.extend(f"    case {slot[s.name]}u:" for s in repeating)
        lines.extend(["        return true;", "    default:", "        return false;", "    }"])
    else:
        lines.extend(["    (void)slot;", "    return false;"])
    lines.extend([
        "}",
        "",
        "// Whether a structure at `slot` may join a chain that has `held` already,",
        "// noting it there when it may.",
        "[[nodiscard]] inline bool pnext_admits(uint8_t (&held)[(kChainNodes + 7u) / 8u], uint32_t slot) {",
        "    if (slot >= kChainNodes) { return false; }",
        "    const uint8_t bit = static_cast<uint8_t>(1u << (slot % 8u));",
        "    if ((held[slot / 8u] & bit) != 0 && !pnext_repeats(slot)) { return false; }",
        "    held[slot / 8u] = static_cast<uint8_t>(held[slot / 8u] | bit);",
        "    return true;",
        "}",
        "",
        "inline void serialize_pnext_node(::av::WireWriter& buf, HandleTranslation& handles, "
        "const VkBaseInStructure* p) {",
        "    switch (as_number(p->sType)) {",
    ])
    for s in nodes:
        lines.append(f"    case {_stype_of(s)}:")
        lines.append(f"        serialize_{s.name}_fields(buf, handles, *reinterpret_cast<const {s.name}*>(p));")
        lines.append("        return;")
    lines.extend([
        "    default:",
        "        return;",
        "    }",
        "}",
        "",
        "inline void serialize_pnext_chain(::av::WireWriter& buf, HandleTranslation& handles, const void* pNext, "
        "ChainRoot root) {",
        "    uint8_t held[(kChainNodes + 7u) / 8u] = {};",
        "    uint32_t sent = 0;",
        "    for (const auto* p = static_cast<const VkBaseInStructure*>(pNext); p != nullptr && sent < kChainNodes; "
        "p = p->pNext) {",
        "        if (!pnext_admits(held, pnext_slot(root, as_number(p->sType)))) { continue; }",
        "        ++sent;",
        "        buf.write_varint(1);",
        "        buf.write_pod(static_cast<uint32_t>(as_number(p->sType)));",
        "        serialize_pnext_node(buf, handles, p);",
        "    }",
        "    buf.write_varint(0);",
        "}",
        "",
        "// `type`'s fields into the caller's own structure of that type when it",
        "// has one (`dst`), or else into a new one from the arena.",
        "[[nodiscard]] inline bool deserialize_pnext_node(::av::WireReader& r, const HandleTranslation& handles, "
        "uint32_t type, VkBaseOutStructure* dst, VkBaseOutStructure*& node, ::av::WireArena& arena) {",
        "    switch (type) {",
    ])
    for s in nodes:
        lines.extend([
            f"    case {_stype_of(s)}: {{",
            f"        auto* typed = (dst != nullptr) ? reinterpret_cast<{s.name}*>(dst)",
            f"                                       : arena.allocate<{s.name}>();",
            "        if (typed == nullptr) { return false; }",
            f"        typed->sType = {_stype_of(s)};",
            f"        if (!deserialize_{s.name}_fields(r, handles, typed, arena)) {{ return false; }}",
            "        node = reinterpret_cast<VkBaseOutStructure*>(typed);",
            "        return true;",
            "    }",
        ])
    lines.extend([
        "    default:",
        "        return false;",
        "    }",
        "}",
        "",
        "[[nodiscard]] inline bool deserialize_pnext_chain("
        "::av::WireReader& r, const HandleTranslation& handles, VkBaseOutStructure* out, "
        "::av::WireArena& arena, ChainRoot root) {",
        "    // Only adopt freshly allocated nodes when the caller had no",
        "    // chain at all (the server side). Splicing one into an",
        "    // application's chain would hand it a struct it never asked",
        "    // for and never frees.",
        "    const bool adopt = out->pNext == nullptr;",
        "    VkBaseOutStructure* tail = out;",
        "    uint8_t held[(kChainNodes + 7u) / 8u] = {};",
        "    for (uint32_t taken = 0;; ++taken) {",
        "        uint64_t present = 0;",
        "        if (!r.read_varint(present)) { return false; }",
        "        if (present == 0) { return true; }",
        "        if (present != 1 || taken == kChainNodes) { return false; }",
        "        // Compared as the number it is. Loading an attacker's u32 as a",
        "        // VkStructureType is undefined for every value the enum does not",
        "        // have, and a fuzzer found one (feature 042).",
        "        uint32_t raw = 0;",
        "        if (!r.read_pod(raw)) { return false; }",
        "        if (!pnext_admits(held, pnext_slot(root, raw))) { return false; }",
        "        VkBaseOutStructure* dst = nullptr;",
        "        for (VkBaseOutStructure* n = adopt ? nullptr : out->pNext; n != nullptr; n = n->pNext) {",
        "            if (as_number(n->sType) == raw) { dst = n; break; }",
        "        }",
        "        VkBaseOutStructure* node = nullptr;",
        "        if (!deserialize_pnext_node(r, handles, raw, dst, node, arena)) { return false; }",
        "        if (adopt) {",
        "            tail->pNext = node;",
        "            tail = node;",
        "        }",
        "    }",
        "}",
        "",
    ])
    return lines


BESPOKE_STRUCT_BODIES: dict[str, tuple[list[str], list[str]]] = {
    "VkAccelerationStructureBuildGeometryInfoKHR": (
        [
            "    buf.write_pod(v.sType);",
            "    serialize_pnext_chain(buf, handles, v.pNext);",
            "    buf.write_pod(v.type);",
            "    buf.write_pod(v.flags);",
            "    buf.write_pod(v.mode);",
            "    serialize_VkAccelerationStructureKHR(buf, handles, v.srcAccelerationStructure);",
            "    serialize_VkAccelerationStructureKHR(buf, handles, v.dstAccelerationStructure);",
            "    buf.write_pod(v.geometryCount);",
            "    const uint8_t present = (v.pGeometries != nullptr || v.ppGeometries != nullptr) ? 1 : 0;",
            "    buf.write_pod(present);",
            "    if (present) {",
            "        for (uint32_t i = 0; i < v.geometryCount; ++i) {",
            "            serialize_VkAccelerationStructureGeometryKHR(buf, handles, "
            "v.pGeometries != nullptr ? v.pGeometries[i] : *v.ppGeometries[i]);",
            "        }",
            "    }",
            "    serialize_VkDeviceOrHostAddressKHR(buf, v.scratchData);",
        ],
        [
            "    constexpr uint32_t most_geometries = 1u << 16;",
            "    if (!r.read_pod(out->sType)) { return false; }",
            "    out->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;",
            "    if (!deserialize_pnext_chain(r, handles, reinterpret_cast<VkBaseOutStructure*>(out), arena)) { return false; }",
            "    if (!r.read_pod(out->type)) { return false; }",
            "    if (!r.read_pod(out->flags)) { return false; }",
            "    if (!r.read_pod(out->mode)) { return false; }",
            "    if (!deserialize_VkAccelerationStructureKHR(r, handles, out->srcAccelerationStructure)) { return false; }",
            "    if (!deserialize_VkAccelerationStructureKHR(r, handles, out->dstAccelerationStructure)) { return false; }",
            "    if (!r.read_pod(out->geometryCount)) { return false; }",
            "    uint8_t present = 0;",
            "    if (!r.read_pod(present)) { return false; }",
            "    if (out->geometryCount > most_geometries) { return false; }",
            "    if (out->geometryCount != 0 && !present) { return false; }",
            "    if (out->type != VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR && "
            "out->type != VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR && "
            "out->type != VK_ACCELERATION_STRUCTURE_TYPE_GENERIC_KHR) { return false; }",
            "    if (present && out->geometryCount != 0) {",
            "        auto* arr = arena.allocate<VkAccelerationStructureGeometryKHR>(out->geometryCount);",
            "        if (arr == nullptr) { return false; }",
            "        for (uint32_t i = 0; i < out->geometryCount; ++i) {",
            "            if (!deserialize_VkAccelerationStructureGeometryKHR(r, handles, &arr[i], arena)) { return false; }",
            "            const bool instances = arr[i].geometryType == VK_GEOMETRY_TYPE_INSTANCES_KHR;",
            "            if (out->type == VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR && !instances) { return false; }",
            "            if (out->type == VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR && instances) { return false; }",
            "        }",
            "        if (out->type == VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR && out->geometryCount != 1) { return false; }",
            "        out->pGeometries = arr;",
            "    }",
            "    return deserialize_VkDeviceOrHostAddressKHR(r, &out->scratchData, arena);",
        ],
    ),
    "VkAccelerationStructureGeometryKHR": (
        [
            "    buf.write_pod(v.sType);",
            "    serialize_pnext_chain(buf, handles, v.pNext);",
            "    buf.write_pod(v.geometryType);",
            "    switch (v.geometryType) {",
            "    case VK_GEOMETRY_TYPE_TRIANGLES_KHR:",
            "        serialize_VkAccelerationStructureGeometryTrianglesDataKHR(buf, handles, v.geometry.triangles);",
            "        break;",
            "    case VK_GEOMETRY_TYPE_AABBS_KHR:",
            "        serialize_VkAccelerationStructureGeometryAabbsDataKHR(buf, handles, v.geometry.aabbs);",
            "        break;",
            "    case VK_GEOMETRY_TYPE_INSTANCES_KHR:",
            "        serialize_VkAccelerationStructureGeometryInstancesDataKHR(buf, handles, v.geometry.instances);",
            "        break;",
            "    default:",
            "        break;",
            "    }",
            "    buf.write_pod(v.flags);",
        ],
        [
            "    if (!r.read_pod(out->sType)) { return false; }",
            "    out->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;",
            "    if (!deserialize_pnext_chain(r, handles, "
            "reinterpret_cast<VkBaseOutStructure*>(out), arena)) { return false; }",
            "    if (!r.read_pod(out->geometryType)) { return false; }",
            "    switch (out->geometryType) {",
            "    case VK_GEOMETRY_TYPE_TRIANGLES_KHR:",
            "        if (!deserialize_VkAccelerationStructureGeometryTrianglesDataKHR("
            "r, handles, &out->geometry.triangles, arena)) { return false; }",
            "        out->geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;",
            "        break;",
            "    case VK_GEOMETRY_TYPE_AABBS_KHR:",
            "        if (!deserialize_VkAccelerationStructureGeometryAabbsDataKHR("
            "r, handles, &out->geometry.aabbs, arena)) { return false; }",
            "        out->geometry.aabbs.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;",
            "        break;",
            "    case VK_GEOMETRY_TYPE_INSTANCES_KHR:",
            "        if (!deserialize_VkAccelerationStructureGeometryInstancesDataKHR("
            "r, handles, &out->geometry.instances, arena)) { return false; }",
            "        out->geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;",
            "        break;",
            "    default:",
            "        return false;",
            "    }",
            "    return r.read_pod(out->flags);",
        ],
    ),
    "VkCopyMemoryToImageInfo": (
        [
            "    buf.write_pod(v.sType);",
            "    serialize_pnext_chain(buf, handles, v.pNext);",
            "    buf.write_pod(v.flags);",
            "    serialize_VkImage(buf, handles, v.dstImage);",
            "    buf.write_pod(v.dstImageLayout);",
            "    buf.write_pod(v.regionCount);",
            "    for (uint32_t i = 0; i < v.regionCount; ++i) {",
            "        const VkMemoryToImageCopy& region = v.pRegions[i];",
            "        serialize_VkMemoryToImageCopy(buf, handles, region);",
            "        uint64_t n = 0;",
            "        if (!handles.image_copy_bytes(v.dstImage, region.imageSubresource, region.imageExtent, "
            "region.memoryRowLength, region.memoryImageHeight, n) || region.pHostPointer == nullptr) { n = 0; }",
            "        buf.write_varint(n);",
            "        if (n != 0) { buf.write(region.pHostPointer, static_cast<size_t>(n)); }",
            "    }",
        ],
        [
            "    if (!r.read_pod(out->sType)) { return false; }",
            "    if (!deserialize_pnext_chain(r, handles, "
            "reinterpret_cast<VkBaseOutStructure*>(out), arena)) { return false; }",
            "    if (!r.read_pod(out->flags)) { return false; }",
            "    if (!deserialize_VkImage(r, handles, out->dstImage)) { return false; }",
            "    if (!r.read_pod(out->dstImageLayout)) { return false; }",
            "    if (!r.read_pod(out->regionCount)) { return false; }",
            "    if (out->regionCount > r.remaining()) { return false; }",
            "    auto* regions = arena.allocate<VkMemoryToImageCopy>(out->regionCount);",
            "    for (uint32_t i = 0; i < out->regionCount; ++i) {",
            "        if (!deserialize_VkMemoryToImageCopy(r, handles, &regions[i], arena)) { return false; }",
            "        uint64_t n = 0;",
            "        if (!r.read_varint(n)) { return false; }",
            "        uint64_t expected = 0;",
            "        if (!handles.image_copy_bytes(out->dstImage, regions[i].imageSubresource, "
            "regions[i].imageExtent, regions[i].memoryRowLength, regions[i].memoryImageHeight, expected) "
            "|| n != expected) { return false; }",
            "        regions[i].pHostPointer = nullptr;",
            "        if (n == 0) { continue; }",
            "        if (n > r.remaining()) { return false; }",
            "        char* blob = arena.allocate_chars(static_cast<size_t>(n));",
            "        if (blob == nullptr) { return false; }",
            "        if (!r.read(blob, static_cast<size_t>(n))) { return false; }",
            "        regions[i].pHostPointer = blob;",
            "    }",
            "    out->pRegions = regions;",
            "    return true;",
        ],
    ),
    "VkCopyImageToMemoryInfo": (
        [
            "    buf.write_pod(v.sType);",
            "    serialize_pnext_chain(buf, handles, v.pNext);",
            "    buf.write_pod(v.flags);",
            "    serialize_VkImage(buf, handles, v.srcImage);",
            "    buf.write_pod(v.srcImageLayout);",
            "    buf.write_pod(v.regionCount);",
            "    for (uint32_t i = 0; i < v.regionCount; ++i) {",
            "        serialize_VkImageToMemoryCopy(buf, handles, v.pRegions[i]);",
            "    }",
        ],
        [
            "    if (!r.read_pod(out->sType)) { return false; }",
            "    if (!deserialize_pnext_chain(r, handles, "
            "reinterpret_cast<VkBaseOutStructure*>(out), arena)) { return false; }",
            "    if (!r.read_pod(out->flags)) { return false; }",
            "    if (!deserialize_VkImage(r, handles, out->srcImage)) { return false; }",
            "    if (!r.read_pod(out->srcImageLayout)) { return false; }",
            "    if (!r.read_pod(out->regionCount)) { return false; }",
            "    if (out->regionCount > r.remaining()) { return false; }",
            "    auto* regions = arena.allocate<VkImageToMemoryCopy>(out->regionCount);",
            "    for (uint32_t i = 0; i < out->regionCount; ++i) {",
            "        if (!deserialize_VkImageToMemoryCopy(r, handles, &regions[i], arena)) { return false; }",
            "        uint64_t n = 0;",
            "        if (!handles.image_copy_bytes(out->srcImage, regions[i].imageSubresource, "
            "regions[i].imageExtent, regions[i].memoryRowLength, regions[i].memoryImageHeight, n)) "
            "{ return false; }",
            "        regions[i].pHostPointer = nullptr;",
            "        if (n == 0) { continue; }",
            "        char* blob = arena.allocate_chars(static_cast<size_t>(n));",
            "        if (blob == nullptr) { return false; }",
            "        __builtin_memset(blob, 0, static_cast<size_t>(n));",
            "        regions[i].pHostPointer = blob;",
            "    }",
            "    out->pRegions = regions;",
            "    return true;",
        ],
    ),
    "VkIndirectCommandsLayoutTokenEXT": (
        [
            "    buf.write_pod(v.sType);",
            "    serialize_pnext_chain(buf, handles, v.pNext);",
            "    buf.write_pod(v.type);",
            "    buf.write_pod(v.offset);",
            "    switch (v.type) {",
            "    case VK_INDIRECT_COMMANDS_TOKEN_TYPE_PUSH_CONSTANT_EXT:",
            "    case VK_INDIRECT_COMMANDS_TOKEN_TYPE_SEQUENCE_INDEX_EXT:",
            "        buf.write_pod(*v.data.pPushConstant);",
            "        break;",
            "    case VK_INDIRECT_COMMANDS_TOKEN_TYPE_VERTEX_BUFFER_EXT:",
            "        buf.write_pod(*v.data.pVertexBuffer);",
            "        break;",
            "    case VK_INDIRECT_COMMANDS_TOKEN_TYPE_INDEX_BUFFER_EXT:",
            "        buf.write_pod(*v.data.pIndexBuffer);",
            "        break;",
            "    case VK_INDIRECT_COMMANDS_TOKEN_TYPE_EXECUTION_SET_EXT:",
            "        buf.write_pod(*v.data.pExecutionSet);",
            "        break;",
            "    default:",
            "        break;",
            "    }",
        ],
        [
            "    if (!r.read_pod(out->sType)) { return false; }",
            "    if (!deserialize_pnext_chain(r, handles, "
            "reinterpret_cast<VkBaseOutStructure*>(out), arena)) { return false; }",
            "    if (!r.read_pod(out->type)) { return false; }",
            "    if (!r.read_pod(out->offset)) { return false; }",
            "    out->data = VkIndirectCommandsTokenDataEXT{};",
            "    switch (out->type) {",
            "    case VK_INDIRECT_COMMANDS_TOKEN_TYPE_PUSH_CONSTANT_EXT:",
            "    case VK_INDIRECT_COMMANDS_TOKEN_TYPE_SEQUENCE_INDEX_EXT: {",
            "        auto* token = arena.allocate<VkIndirectCommandsPushConstantTokenEXT>(1);",
            "        if (token == nullptr || !r.read_pod(*token)) { return false; }",
            "        out->data.pPushConstant = token;",
            "        return true;",
            "    }",
            "    case VK_INDIRECT_COMMANDS_TOKEN_TYPE_VERTEX_BUFFER_EXT: {",
            "        auto* token = arena.allocate<VkIndirectCommandsVertexBufferTokenEXT>(1);",
            "        if (token == nullptr || !r.read_pod(*token)) { return false; }",
            "        out->data.pVertexBuffer = token;",
            "        return true;",
            "    }",
            "    case VK_INDIRECT_COMMANDS_TOKEN_TYPE_INDEX_BUFFER_EXT: {",
            "        auto* token = arena.allocate<VkIndirectCommandsIndexBufferTokenEXT>(1);",
            "        if (token == nullptr || !r.read_pod(*token)) { return false; }",
            "        out->data.pIndexBuffer = token;",
            "        return true;",
            "    }",
            "    case VK_INDIRECT_COMMANDS_TOKEN_TYPE_EXECUTION_SET_EXT: {",
            "        auto* token = arena.allocate<VkIndirectCommandsExecutionSetTokenEXT>(1);",
            "        if (token == nullptr || !r.read_pod(*token)) { return false; }",
            "        out->data.pExecutionSet = token;",
            "        return true;",
            "    }",
            "    default:",
            "        return true;",
            "    }",
        ],
    ),
    "VkIndirectExecutionSetCreateInfoEXT": (
        [
            "    buf.write_pod(v.sType);",
            "    serialize_pnext_chain(buf, handles, v.pNext);",
            "    buf.write_pod(v.type);",
            "    switch (v.type) {",
            "    case VK_INDIRECT_EXECUTION_SET_INFO_TYPE_PIPELINES_EXT:",
            "        serialize_VkIndirectExecutionSetPipelineInfoEXT(buf, handles, *v.info.pPipelineInfo);",
            "        break;",
            "    case VK_INDIRECT_EXECUTION_SET_INFO_TYPE_SHADER_OBJECTS_EXT:",
            "        serialize_VkIndirectExecutionSetShaderInfoEXT(buf, handles, *v.info.pShaderInfo);",
            "        break;",
            "    default:",
            "        break;",
            "    }",
        ],
        [
            "    if (!r.read_pod(out->sType)) { return false; }",
            "    if (!deserialize_pnext_chain(r, handles, "
            "reinterpret_cast<VkBaseOutStructure*>(out), arena)) { return false; }",
            "    if (!r.read_pod(out->type)) { return false; }",
            "    out->info = VkIndirectExecutionSetInfoEXT{};",
            "    switch (out->type) {",
            "    case VK_INDIRECT_EXECUTION_SET_INFO_TYPE_PIPELINES_EXT: {",
            "        auto* info = arena.allocate<VkIndirectExecutionSetPipelineInfoEXT>(1);",
            "        if (info == nullptr || !deserialize_VkIndirectExecutionSetPipelineInfoEXT(r, handles, info, arena)) { return false; }",
            "        out->info.pPipelineInfo = info;",
            "        return true;",
            "    }",
            "    case VK_INDIRECT_EXECUTION_SET_INFO_TYPE_SHADER_OBJECTS_EXT: {",
            "        auto* info = arena.allocate<VkIndirectExecutionSetShaderInfoEXT>(1);",
            "        if (info == nullptr || !deserialize_VkIndirectExecutionSetShaderInfoEXT(r, handles, info, arena)) { return false; }",
            "        out->info.pShaderInfo = info;",
            "        return true;",
            "    }",
            "    default:",
            "        return true;",
            "    }",
        ],
    ),
    "VkDescriptorGetInfoEXT": (
        [
            "    buf.write_pod(v.sType);",
            "    serialize_pnext_chain(buf, handles, v.pNext);",
            "    buf.write_pod(v.type);",
            "    switch (v.type) {",
            "    case VK_DESCRIPTOR_TYPE_SAMPLER:",
            "        serialize_optional_sampler(buf, handles, v.data.pSampler);",
            "        break;",
            "    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:",
            "        serialize_optional_image_info(buf, handles, v.data.pCombinedImageSampler);",
            "        break;",
            "    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:",
            "        serialize_optional_image_info(buf, handles, v.data.pSampledImage);",
            "        break;",
            "    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:",
            "        serialize_optional_image_info(buf, handles, v.data.pStorageImage);",
            "        break;",
            "    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:",
            "        serialize_optional_image_info(buf, handles, v.data.pInputAttachmentImage);",
            "        break;",
            "    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:",
            "        serialize_optional_addr_info(buf, handles, v.data.pUniformTexelBuffer);",
            "        break;",
            "    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:",
            "        serialize_optional_addr_info(buf, handles, v.data.pStorageTexelBuffer);",
            "        break;",
            "    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:",
            "        serialize_optional_addr_info(buf, handles, v.data.pUniformBuffer);",
            "        break;",
            "    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:",
            "        serialize_optional_addr_info(buf, handles, v.data.pStorageBuffer);",
            "        break;",
            "    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:",
            "        buf.write_pod(v.data.accelerationStructure);",
            "        break;",
            "    default:",
            "        // No arm to encode; the descriptor type carries its",
            "        // own data elsewhere or is not one we support.",
            "        break;",
            "    }",
        ],
        [
            "    if (!r.read_pod(out->sType)) { return false; }",
            "    if (!deserialize_pnext_chain(r, handles, "
            "reinterpret_cast<VkBaseOutStructure*>(out), arena)) { return false; }",
            "    if (!r.read_pod(out->type)) { return false; }",
            "    switch (out->type) {",
            "    case VK_DESCRIPTOR_TYPE_SAMPLER:",
            "        return deserialize_optional_sampler(r, handles, &out->data.pSampler, arena);",
            "    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:",
            "        return deserialize_optional_image_info(r, handles, &out->data.pCombinedImageSampler, arena);",
            "    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:",
            "        return deserialize_optional_image_info(r, handles, &out->data.pSampledImage, arena);",
            "    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:",
            "        return deserialize_optional_image_info(r, handles, &out->data.pStorageImage, arena);",
            "    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:",
            "        return deserialize_optional_image_info(r, handles, &out->data.pInputAttachmentImage, arena);",
            "    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:",
            "        return deserialize_optional_addr_info(r, handles, &out->data.pUniformTexelBuffer, arena);",
            "    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:",
            "        return deserialize_optional_addr_info(r, handles, &out->data.pStorageTexelBuffer, arena);",
            "    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:",
            "        return deserialize_optional_addr_info(r, handles, &out->data.pUniformBuffer, arena);",
            "    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:",
            "        return deserialize_optional_addr_info(r, handles, &out->data.pStorageBuffer, arena);",
            "    case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:",
            "        return r.read_pod(out->data.accelerationStructure);",
            "    default:",
            "        return true;",
            "    }",
        ],
    ),
}


DISCRIMINATED_UNIONS = frozenset({"VkAccelerationStructureGeometryDataKHR", "VkDescriptorDataEXT",
                                  "VkIndirectCommandsTokenDataEXT", "VkIndirectExecutionSetInfoEXT"})


def _chain_bearing_union(reg: Registry, s: Struct) -> bool:
    return s.is_union and any(
        m.type.base in reg.structs and reg.structs[m.type.base].members
        and reg.structs[m.type.base].members[0].name == "sType"
        for m in s.members)


def _is_address_union(s: Struct) -> bool:
   return s.is_union and {m.name for m in s.members} == {"deviceAddress", "hostAddress"}


def _serializer_head(reg: Registry, name: str) -> str:
    handles = "HandleTranslation& handles, " if name in carriers(reg) else ""
    return f"inline void serialize_{name}(::av::WireWriter& buf, {handles}const {name}& v) {{"


def _deserializer_head(reg: Registry, name: str) -> str:
    handles = "const HandleTranslation& handles, " if name in carriers(reg) else ""
    return ("[[nodiscard]] inline bool "
            f"deserialize_{name}(::av::WireReader& r, {handles}{name}* out, ::av::WireArena& arena) {{")


def _unread_translation(reg: Registry, name: str, body: list[str]) -> list[str]:
    if name in carriers(reg) and not any("handles" in line for line in body):
        return ["    (void)handles;"]
    return []


def _emit_struct_helpers(reg: Registry, s: Struct, outputs: set[str]) -> list[str]:
    bespoke = BESPOKE_STRUCT_BODIES.get(s.name)
    if bespoke is not None:
        if s.name in limited_targets(reg):
            raise SystemExit(f"{s.name} has a bespoke body and a limited chain: write its _within codec")
        root = chain_root(s.name)
        ser_body = [line.replace("v.pNext);", f"v.pNext, {root});") for line in bespoke[0]]
        de_body = [line.replace("(out), arena)) {", f"(out), arena, {root})) {{") for line in bespoke[1]]
        return [
            _serializer_head(reg, s.name),
            *ser_body,
            "}",
            "",
            _deserializer_head(reg, s.name),
            *de_body,
            "}",
            "",
        ]
    if s.name in DISCRIMINATED_UNIONS:
        return []
    if _chain_bearing_union(reg, s):
        raise SystemExit(f"union {s.name} holds structures with sType and pNext: "
                         "it needs a discriminated serializer (DISCRIMINATED_UNIONS)")
    if _is_address_union(s):
        return [
            _serializer_head(reg, s.name),
            "    buf.write_pod(v.deviceAddress);",
            "}",
            "",
            _deserializer_head(reg, s.name),
            "    (void)arena;",
            "    return r.read_pod(out->deviceAddress);",
            "}",
            "",
        ]
    if s.is_union:
        if not all(m.type.pointer_depth == 0 and _raw_copyable(reg, m.type.base) for m in s.members):
            raise SystemExit(f"union {s.name} holds a member whose width or meaning differs between "
                             "guest and host: it needs a discriminated serializer")
        return [
            _serializer_head(reg, s.name),
            "    buf.write(&v, sizeof(v));",
            "}",
            "",
            _deserializer_head(reg, s.name),
            "    (void)arena;",
            "    return r.read(out, sizeof(*out));",
            "}",
            "",
        ]
    if s.name in {node.name for node in _chain_nodes(reg)}:
        return _emit_chain_node_helpers(reg, s, outputs)
    if s.name in limited_targets(reg):
        return _emit_within_helpers(reg, s, outputs)
    encoded = [line for m in s.members for line in _serialize_member(reg, m, s)]
    decoded = _decoded_members(reg, s, s.members, outputs)
    out: list[str] = [_serializer_head(reg, s.name)]
    out.extend(_unread_translation(reg, s.name, encoded))
    out.extend(encoded)
    out.extend(["}", ""])
    head = _deserializer_head(reg, s.name)
    if answered_handles(reg, s) is not None:
        out.extend([head, f"    return deserialize_{s.name}(r, handles, out, arena, nullptr);", "}", ""])
        head = head.replace("::av::WireArena& arena) {", "::av::WireArena& arena, uint64_t* answered) {")
    out.append(head)
    out.append("    (void)arena;")
    out.extend(_unread_translation(reg, s.name, decoded))
    out.extend(decoded)
    out.extend(["    return true;", "}", ""])
    return out


def _within_head(name: str, decode: bool) -> str:
    if decode:
        return ("[[nodiscard]] inline bool "
                f"deserialize_{name}_within(::av::WireReader& r, const HandleTranslation& handles, "
                f"{name}* out, ::av::WireArena& arena, ChainRoot root)")
    return (f"inline void serialize_{name}_within(::av::WireWriter& buf, HandleTranslation& handles, "
            f"const {name}& v, ChainRoot root)")


def _emit_within_helpers(reg: Registry, s: Struct, outputs: set[str]) -> list[str]:
    """A structure whose chain is limited where another holds it: its codec
    takes the chain's root, and the plain one passes its own."""
    if s.name in {node.name for node in _chain_nodes(reg)} or answered_handles(reg, s) is not None:
        raise SystemExit(f"{s.name}: a limited chain on a chain struct or one answering handles is not supported")
    encoded = [line for m in s.members for line in _serialize_member(reg, m, s, "root")]
    decoded = _decoded_members(reg, s, s.members, outputs, "root")
    return [
        _serializer_head(reg, s.name),
        f"    serialize_{s.name}_within(buf, handles, v, {chain_root(s.name)});",
        "}",
        "",
        _deserializer_head(reg, s.name),
        f"    return deserialize_{s.name}_within(r, handles, out, arena, {chain_root(s.name)});",
        "}",
        "",
        _within_head(s.name, False) + " {",
        *encoded,
        "}",
        "",
        _within_head(s.name, True) + " {",
        "    (void)arena;",
        *decoded,
        "    return true;",
        "}",
        "",
    ]


def _decoded_members(reg: Registry, s: Struct, members: list[StructMember], outputs: set[str],
                     root: str | None = None) -> list[str]:
    decoded: list[str] = []
    arrays = {m.name: count for m, count in caller_arrays(reg, s)} if s.name in outputs else {}
    counts = {count.name for count in arrays.values()}
    bounds = _fixed_array_bounds(s)
    for m in members:
        if m.name in counts:
            decoded.append(f"    decltype(out->{m.name}) {m.name}_answered{{}};")
            decoded.append(f"    if (!r.read_pod({m.name}_answered)) {{ return false; }}")
        elif m.name in arrays:
            decoded.extend(_deserialize_caller_array(reg, m, arrays[m.name]))
        elif m.name in bounds:
            decoded.extend(_deserialize_bounded_count(m, bounds[m.name]))
        else:
            decoded.extend(_deserialize_member(reg, m, s, root))
        if m.type.is_fixed_array and m.type.base == "char" and _len_components(m) == ["null-terminated"]:
            decoded.append(f"    out->{m.name}[sizeof(out->{m.name}) - 1u] = '\\0';")
    return decoded


def _emit_chain_node_helpers(reg: Registry, s: Struct, outputs: set[str]) -> list[str]:
    if answered_handles(reg, s) is not None:
        raise SystemExit(f"{s.name} extends a chain and answers dispatchable handles: "
                         "the chain codec has nowhere to put them")
    stype = chain_root(s.name)
    fields = s.members[2:]
    encoded = [line for m in fields for line in _serialize_member(reg, m, s)]
    decoded = _decoded_members(reg, s, fields, outputs)
    return [
        _serializer_head(reg, s.name),
        "    buf.write_pod(v.sType);",
        f"    serialize_pnext_chain(buf, handles, v.pNext, {stype});",
        f"    serialize_{s.name}_fields(buf, handles, v);",
        "}",
        "",
        _deserializer_head(reg, s.name),
        "    if (!r.read_pod(out->sType)) { return false; }",
        f"    out->sType = {_stype_of(s)};",
        "    if (!deserialize_pnext_chain(r, handles, "
        f"reinterpret_cast<VkBaseOutStructure*>(out), arena, {stype})) {{ return false; }}",
        f"    return deserialize_{s.name}_fields(r, handles, out, arena);",
        "}",
        "",
        _fields_head(s.name, False) + " {",
        *([] if any("handles" in line for line in encoded) else ["    (void)handles;"]),
        *(encoded or ["    (void)buf;", "    (void)v;"]),
        "}",
        "",
        _fields_head(s.name, True) + " {",
        "    (void)arena;",
        *([] if any("handles" in line for line in decoded) else ["    (void)handles;"]),
        *(decoded or ["    (void)r;", "    (void)out;"]),
        "    return true;",
        "}",
        "",
    ]


def _translation_declarations(reg: Registry) -> list[str]:
    lines = [
        "// The kinds of handle that cross the wire: one per handle type the",
        "// profile carries.",
        "enum class HandleKind : uint8_t {",
    ]
    lines += [f"    {handle_kind(h)}," for h in _referenced_handle_names(reg)]
    lines += [
        "};",
        "",
        "// What a handle is on the other side of the wire, and the one length a",
        "// call leaves for its own side to know. Every encoder and decoder below",
        "// that can meet a handle is handed one: on the host it is the",
        "// ServerDispatch the frame is for, which answers only for the handles it",
        "// made and refuses every other number a guest names (feature 042); in the",
        "// guest ICD it unwraps the handles the loader dispatches on into the",
        "// host's own; HandleIdentity is a caller's whose handles are already the",
        "// host's numbers. The same shape as OpenCL's ServerDispatch::handle_for.",
        "class HandleTranslation {",
        "public:",
        "    // The number `handle`, a `kind`, crosses the wire as.",
        "    [[nodiscard]] virtual uint64_t wire_for(HandleKind kind, uint64_t handle) = 0;",
        "    // The `kind` the number `wire` names, into `handle`: false for a",
        "    // number that names none, and the frame is refused. Null is a value",
        "    // Vulkan gives most handles and never a dispatchable one, so it is",
        "    // judged here too rather than passed.",
        "    [[nodiscard]] virtual bool handle_for(HandleKind kind, uint64_t wire, uint64_t& handle) const = 0;",
        "    // How many bytes one update through `made` reads. The length of a",
        "    // descriptor blob is the template's, from the entries it was created",
        "    // with, and nothing in the call carries it: each side answers from its",
        "    // own table of templates, 0 for one it never made (feature 047).",
        "    [[nodiscard]] virtual uint64_t template_bytes(VkDescriptorUpdateTemplate made) const = 0;",
        "    [[nodiscard]] virtual bool image_copy_bytes(VkImage image, const VkImageSubresourceLayers& layers,",
        "                                                VkExtent3D extent, uint32_t row_length,",
        "                                                uint32_t image_height, uint64_t& bytes) const {",
        "        (void)image; (void)layers; (void)extent; (void)row_length; (void)image_height;",
        "        bytes = 0;",
        "        return false;",
        "    }",
        "",
        "protected:",
        "    HandleTranslation() = default;",
        "    ~HandleTranslation() = default;",
        "};",
        "",
        "// The numbers are the caller's own, and it made no templates: the",
        "// guest's test programs, which speak to the executor in the host's",
        "// handles directly.",
        "class HandleIdentity final : public HandleTranslation {",
        "public:",
        "    [[nodiscard]] uint64_t wire_for(HandleKind kind, uint64_t handle) override;",
        "    [[nodiscard]] bool handle_for(HandleKind kind, uint64_t wire, uint64_t& handle) const override;",
        "    [[nodiscard]] uint64_t template_bytes(VkDescriptorUpdateTemplate made) const override;",
        "};",
        "",
    ]
    return lines


def _object_handle_helpers(reg: Registry) -> list[str]:
    named = [h for h in _referenced_handle_names(reg)
             if reg.handles[h].object_type is not None
             and (not reg.declared_names or reg.handles[h].object_type in reg.declared_names)]
    lines = [
        "// A handle Vulkan passes as a number beside the VkObjectType it is",
        "// (private data, object names): translated as that kind of handle like",
        "// any other, so the host never takes a guest's own pointer or a number",
        "// no object of its has. A type with no handle here names nothing the",
        "// host could act on, and the frame is refused.",
        "[[nodiscard]] inline bool handle_kind_of(uint64_t type, HandleKind& kind) noexcept {",
        "    switch (type) {",
    ]
    for h in named:
        lines.append(f"    case {reg.handles[h].object_type}: kind = HandleKind::{handle_kind(h)}; return true;")
    lines += [
        "    default:",
        "        return false;",
        "    }",
        "}",
        "",
        "inline void serialize_object_handle(::av::WireWriter& buf, HandleTranslation& handles, VkObjectType type, "
        "uint64_t handle) {",
        "    HandleKind kind{};",
        "    buf.write_pod(handle_kind_of(as_number(type), kind) ? handles.wire_for(kind, handle) : uint64_t{0});",
        "}",
        "",
        "[[nodiscard]] inline bool deserialize_object_handle(::av::WireReader& r, const HandleTranslation& handles, "
        "VkObjectType type, uint64_t& out) {",
        "    uint64_t raw = 0;",
        "    if (!r.read_pod(raw)) { return false; }",
        "    HandleKind kind{};",
        "    if (!handle_kind_of(as_number(type), kind)) { return false; }",
        "    return handles.handle_for(kind, raw, out);",
        "}",
        "",
    ]
    return lines


def _uses_object_handles(reg: Registry) -> bool:
    return any(p.object_type is not None for c in reg.commands.values() for p in c.params) or any(
        m.object_type is not None for st in reg.structs.values() for m in st.members)


def _optional_helpers(reg: Registry) -> list[str]:
    lines = [
        "// Optional pointer helpers (used by hand-written struct bodies).",
        "inline void serialize_optional_sampler(::av::WireWriter& buf, HandleTranslation& handles, "
        "const VkSampler* p) {",
        "    const uint8_t present = p != nullptr ? 1 : 0;",
        "    buf.write_pod(present);",
        "    if (present) { serialize_VkSampler(buf, handles, *p); }",
        "}",
        "",
        "[[nodiscard]] inline bool deserialize_optional_sampler("
        "::av::WireReader& r, const HandleTranslation& handles, const VkSampler** out, "
        "::av::WireArena& arena) {",
        "    uint8_t present = 0;",
        "    if (!r.read_pod(present)) { return false; }",
        "    if (!present) { *out = nullptr; return true; }",
        "    auto* v = arena.allocate<VkSampler>();",
        "    if (!deserialize_VkSampler(r, handles, *v)) { return false; }",
        "    *out = v;",
        "    return true;",
        "}",
        "",
        "inline void serialize_optional_image_info(::av::WireWriter& buf, HandleTranslation& handles, "
        "const VkDescriptorImageInfo* p) {",
        "    const uint8_t present = p != nullptr ? 1 : 0;",
        "    buf.write_pod(present);",
        f"    if (present) {{ {serialize_call(reg, 'VkDescriptorImageInfo', 'buf', '*p')}; }}",
        "}",
        "",
        "[[nodiscard]] inline bool deserialize_optional_image_info("
        "::av::WireReader& r, const HandleTranslation& handles, const VkDescriptorImageInfo** out, "
        "::av::WireArena& arena) {",
        "    uint8_t present = 0;",
        "    if (!r.read_pod(present)) { return false; }",
        "    if (!present) { *out = nullptr; return true; }",
        "    auto* v = arena.allocate<VkDescriptorImageInfo>();",
        f"    if (!{deserialize_call(reg, 'VkDescriptorImageInfo', 'r', 'v', 'arena')}) {{ return false; }}",
        "    *out = v;",
        "    return true;",
        "}",
        "",
    ]
    if "VkDescriptorAddressInfoEXT" in reg.structs:
        lines += [
            "inline void serialize_optional_addr_info(::av::WireWriter& buf, HandleTranslation& handles, "
            "const VkDescriptorAddressInfoEXT* p) {",
            "    const uint8_t present = p != nullptr ? 1 : 0;",
            "    buf.write_pod(present);",
            f"    if (present) {{ {serialize_call(reg, 'VkDescriptorAddressInfoEXT', 'buf', '*p')}; }}",
            "}",
            "",
            "[[nodiscard]] inline bool deserialize_optional_addr_info("
            "::av::WireReader& r, const HandleTranslation& handles, const VkDescriptorAddressInfoEXT** out, "
            "::av::WireArena& arena) {",
            "    uint8_t present = 0;",
            "    if (!r.read_pod(present)) { return false; }",
            "    if (!present) { *out = nullptr; return true; }",
            "    auto* v = arena.allocate<VkDescriptorAddressInfoEXT>();",
            f"    if (!{deserialize_call(reg, 'VkDescriptorAddressInfoEXT', 'r', 'v', 'arena')}) {{ return false; }}",
            "    *out = v;",
            "    return true;",
            "}",
            "",
        ]
    return lines


def _emit_identity(reg: Registry) -> str:
    return "\n".join([
        GENERATED_BANNER,
        "",
        '#include "vk_handle_translation.h"',
        "",
        "#include <stdint.h>",
        "",
        "namespace av::vkproto {",
        "",
        "uint64_t HandleIdentity::wire_for(HandleKind, uint64_t handle) {",
        "    return handle;",
        "}",
        "",
        "bool HandleIdentity::handle_for(HandleKind, uint64_t wire, uint64_t& handle) const {",
        "    handle = wire;",
        "    return true;",
        "}",
        "",
        "uint64_t HandleIdentity::template_bytes(VkDescriptorUpdateTemplate) const {",
        "    return 0;",
        "}",
        "",
        "}  // namespace av::vkproto",
        "",
    ])


def emit(reg: Registry, out_dir: Path) -> None:
    header = [
        GENERATED_BANNER,
        "",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
        "#include <vulkan/vulkan_core.h>",
        "",
        '#include "proto/wire/wire_arena.hpp"',
        '#include "proto/wire/wire_writer.hpp"',
        '#include "proto/wire/wire_reader.hpp"',
        '#include "vk_handle_translation.h"',
        "",
        "namespace av::vkproto {",
        "",
        "// All Vulkan handles cross the wire as 64-bit values. See docs/protocol.md.",
        "// That is the wire's width, not the host's: a 32-bit guest is a real",
        "// case — DXVK translating an old Direct3D game is a 32-bit process,",
        "// and everything it loads must be too — and its dispatchable handles",
        "// are 4-byte pointers. They are widened on the way out and narrowed",
        "// on the way back, so both ends see the same bytes either way.",
        'static_assert(sizeof(void*) == 8 || sizeof(void*) == 4,',
        '              "AV assumes 32- or 64-bit pointers");',
        "",
        "// Any field, as the number it holds. A value off the wire is a value",
        "// its own type may not have - an enum with an unlisted value, most of",
        "// all - and loading one as that type is undefined. Everything that",
        "// reads a decoded field for its value rather than to pass it on goes",
        "// through here (feature 042).",
        "template <typename T>",
        "[[nodiscard]] inline uint64_t as_number(const T& value) noexcept {",
        "    uint64_t raw = 0;",
        "    static_assert(sizeof(T) <= sizeof(raw));",
        "    __builtin_memcpy(&raw, &value, sizeof(T));",
        "    return raw;",
        "}",
        "",
        "// The other way: a number as a handle of type H, in whichever shape the",
        "// build gives H - a pointer, or on x86 a 4-byte pointer for a",
        "// dispatchable handle and a NonDispatchableHandle for the rest.",
        "template <typename H>",
        "[[nodiscard]] inline H as_handle(uint64_t raw) noexcept {",
        "    H handle{};",
        "    static_assert(sizeof(H) <= sizeof(raw));",
        "    __builtin_memcpy(&handle, &raw, sizeof(H));",
        "    return handle;",
        "}",
        "",
    ]

    for h in _referenced_handle_names(reg):
        header.extend(_emit_handle_helpers(h))
    if _uses_object_handles(reg):
        header.extend(_object_handle_helpers(reg))

    if reg.struct_order:
        check_bounded_recursion(reg)
        chained = {node.name for node in _chain_nodes(reg)}
        within = limited_targets(reg)
        header.extend(_chain_root_enum(reg))
        header.append("// Forward declarations.")
        header.append(
            "inline void serialize_pnext_chain(::av::WireWriter&, HandleTranslation&, const void*, ChainRoot);"
        )
        header.append(
            "[[nodiscard]] inline bool deserialize_pnext_chain("
            "::av::WireReader&, const HandleTranslation&, VkBaseOutStructure*, "
            "::av::WireArena&, ChainRoot);"
        )
        for n in reg.struct_order:
            if n in DISCRIMINATED_UNIONS:
                continue
            carried = n in carriers(reg)
            header.append(
                f"inline void serialize_{n}(::av::WireWriter&, "
                f"{'HandleTranslation&, ' if carried else ''}const {n}&);"
            )
            header.append(
                "[[nodiscard]] inline bool "
                f"deserialize_{n}(::av::WireReader&, "
                f"{'const HandleTranslation&, ' if carried else ''}{n}*, ::av::WireArena&);"
            )
            if n in chained:
                header.append(_fields_head(n, False) + ";")
                header.append(_fields_head(n, True) + ";")
            if n in within:
                header.append(_within_head(n, False) + ";")
                header.append(_within_head(n, True) + ";")
            if answered_handles(reg, reg.structs[n]) is not None:
                header.append(
                    "[[nodiscard]] inline bool "
                    f"deserialize_{n}(::av::WireReader&, const HandleTranslation&, {n}*, ::av::WireArena&, "
                    "uint64_t* answered);"
                )
        header.append("")
        header.extend(_optional_helpers(reg))

    outputs = _output_structs(reg)
    for n in reg.struct_order:
        header.extend(_emit_struct_helpers(reg, reg.structs[n], outputs))

    if reg.struct_order:
        header.extend(_emit_pnext_codec(reg))

    header.append("}  // namespace av::vkproto")
    header.append("")

    write(out_dir / "vk_serialize.h", header_guard("\n".join(header[1:])))
    translation = [
        "",
        "#include <stdint.h>",
        "",
        "#include <vulkan/vulkan_core.h>",
        "",
        "namespace av::vkproto {",
        "",
        *_translation_declarations(reg),
        "}  // namespace av::vkproto",
        "",
    ]
    write(out_dir / "vk_handle_translation.h", header_guard("\n".join(translation)))
    write(out_dir / "vk_handle_identity.cpp", _emit_identity(reg))
