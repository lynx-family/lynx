# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.
# cspell:words outputdir

"""Read Fiber operations with the same WebIDL frontend as other bindings."""

import difflib
import re
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
API = ROOT / "core/runtime/element_api"
FRONTEND = ROOT / "third_party/binding/idl-codegen"
sys.path[:0] = [
    str(FRONTEND / part) for part in ("scripts", "scripts/base", "third_party")
]
from blink_idl_parser import BlinkIDLParser, parse_file
from idl_definitions import IdlDefinitions

REQUIRED = {"Slot", "JsName", "Runtime", "Exposure"}
OPTIONAL = {"Constant", "IndexSpace", "TsCompat"}


def check(valid, message):
    if not valid:
        raise ValueError(message)


def type_name(item):
    return str(item.idl_type) + ("?" if item.idl_type.is_nullable else "")


def signature(op):
    params = ", ".join(
        ("optional " if a.is_optional else "") + type_name(a) + " " + a.name
        for a in op.arguments
    )
    return f"{type_name(op)} {op.name}({params})"


def comment(lines, node):
    # The lexer discards line comments. Only consecutive /// lines immediately
    # before the operation's extended attributes document this overload.
    _, line = node.GetOneOf("ExtAttributes").GetFileAndLine()
    doc = []
    for text in reversed(lines[: line - 1]):
        if not text.lstrip().startswith("///"):
            break
        doc.append(text.lstrip()[3:].strip())
    return list(reversed(doc))


def read_file(parser, file):
    tree = parse_file(parser, str(file))
    check(not parser.GetErrors(), f"{file}: invalid WebIDL")
    nodes = tree.GetChildren()
    check(
        len(nodes) == 1 and nodes[0].IsA("Interface"), f"{file}: expected one interface"
    )
    members = nodes[0].GetChildren()
    interface = IdlDefinitions(tree).interfaces[nodes[0].GetName()]
    check(
        len(members) == len(interface.operations) > 0,
        f"{file}: expected operations only",
    )
    lines = file.read_text(encoding="utf-8").splitlines()
    for node, op in zip(members, interface.operations):
        a = op.extended_attributes
        where = f"{file.name}: {op.name}"
        check(
            not op.is_static and not op.specials and not op.is_constructor,
            f"{where}: unsupported operation kind",
        )
        check(
            REQUIRED <= a.keys() <= REQUIRED | OPTIONAL,
            f"{where}: missing or unknown attributes {a}",
        )
        check(
            re.fullmatch(r"[A-Za-z_]\w*", a["JsName"])
            and re.fullmatch(r"[A-Za-z_]\w*", op.name),
            f"{where}: invalid name",
        )
        check(
            isinstance(a["Slot"], str) and re.fullmatch(r"[1-9]\d*", a["Slot"]),
            f"{where}: invalid slot",
        )
        check(
            a["Runtime"] in ("lepus,lepusng", "lepusng")
            and a["Exposure"] in ("TypeScript", "Runtime"),
            f"{where}: invalid target",
        )
        check(
            a.get("Constant", "Literal") == "Literal"
            or re.fullmatch(r"k[A-Za-z]\w+", a["Constant"]),
            f"{where}: invalid constant",
        )
        check(
            "IndexSpace" not in a
            or (a["IndexSpace"] == "Before" and op.name == "FiberMoveElements"),
            f"{where}: unsupported index convention",
        )
        check(
            "TsCompat" not in a
            or (a["TsCompat"] == "Undefined" and op.idl_type.is_nullable),
            f"{where}: invalid compatibility attribute",
        )
        check(
            len({p.name for p in op.arguments}) == len(op.arguments),
            f"{where}: duplicate parameter",
        )
        for i, p in enumerate(op.arguments):
            check(
                not p.is_variadic
                and not p.extended_attributes
                and p.default_value is None
                and (p.is_optional or not i or not op.arguments[i - 1].is_optional),
                f"{where}: unsupported argument {p.name}",
            )
        op.doc = comment(lines, node)
        op.source = file.name
        yield op


def group(operations):
    """Group overloads, preserving their source order and the old VM order."""
    slots = {}
    for op in operations:
        a = op.extended_attributes
        slot = int(a["Slot"])
        overloads = slots.setdefault(slot, [])
        for old in overloads:
            check(
                old.source == op.source
                and old.name == op.name
                and old.extended_attributes == a,
                f"slot {slot}: conflicting bindings {old.name} / {op.name}",
            )
            check(
                [(type_name(p), p.is_optional) for p in old.arguments]
                != [(type_name(p), p.is_optional) for p in op.arguments],
                f"slot {slot}: duplicate overload of {op.name}",
            )
        overloads.append(op)
    ordered = {}
    for expected, slot in enumerate(sorted(slots), 1):
        op = slots[slot][0]
        name = op.extended_attributes["JsName"]
        check(slot == expected, f"{name}: expected slot {expected}, got {slot}")
        check(name not in ordered, f"{name}: multiple registrations")
        ordered[name] = slots[slot]
    check(ordered, "empty Fiber registry")
    return ordered


def load(directory=API / "idl"):
    with tempfile.TemporaryDirectory() as scratch:
        parser = BlinkIDLParser(outputdir=scratch)
        return group(
            op
            for file in sorted(directory.glob("*.idl"))
            for op in read_file(parser, file)
        )


def sync(files, action):
    """Validate every target before writing. The check command never writes."""
    drift = []
    for path, expected in files.items():
        if not path.is_file() or path.read_bytes() != expected.encode("utf-8"):
            drift.append(path)
    if action == "check":
        if drift:
            details = []
            for path in drift:
                actual = path.read_text(encoding="utf-8") if path.is_file() else ""
                diff = difflib.unified_diff(
                    actual.splitlines(),
                    files[path].splitlines(),
                    fromfile=str(path),
                    tofile="expected",
                    lineterm="",
                    n=1,
                )
                details.append(str(path) + "\n" + "\n".join(list(diff)[:14]))
            raise ValueError("stale generated files:\n" + "\n".join(details))
    elif action == "generate":
        for path in drift:
            path.write_bytes(files[path].encode("utf-8"))
    else:
        raise ValueError("expected 'check' or 'generate'")
