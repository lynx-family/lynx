#!/usr/bin/env python3
# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

"""Audit Lynx CSS property definitions against C++ engine sources and metadata rules."""

import argparse
import json
import re
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
LYNX_ROOT = SCRIPT_DIR.parents[1]

GENERATED_TYPES = frozenset({
    "color", "length", "time", "number", "non-negative-number", "enum",
    "string", "bool", "border-width", "border-style", "timing-function",
    "animation-property",
})
LEGACY_COMPAT_KEY_RE = re.compile(r"^(?:nested_value_\d+|unsupported_value_\d*)$")
VALUE_REF_RE = re.compile(r"<([\w-]+(?:\(\))?)(?:\s*\[[^\]]*\])?>")
CPP_COMMENT_RE = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)

# C++ engine default constants with a direct CSS value representation.
# Constants starting with SL_ live in default_layout_style.h; others in default_computed_style.h.
CPP_DEFAULTS = {
    "opacity": "DEFAULT_OPACITY", "overflow": "DEFAULT_OVERFLOW",
    "overflow-x": "DEFAULT_OVERFLOW", "overflow-y": "DEFAULT_OVERFLOW",
    "text-align": "DEFAULT_TEXT_ALIGN", "text-overflow": "DEFAULT_TEXT_OVERFLOW",
    "font-weight": "DEFAULT_FONT_WEIGHT", "font-style": "DEFAULT_FONT_STYLE",
    "white-space": "DEFAULT_WHITE_SPACE", "word-break": "DEFAULT_WORD_BREAK",
    "outline-style": "DEFAULT_OUTLINE_STYLE", "visibility": "DEFAULT_VISIBILITY",
    "vertical-align": "DEFAULT_VERTICAL_ALIGN", "hyphens": "DEFAULT_HYPHENS",
    "text-spacing-trim": "DEFAULT_TEXT_SPACING_TRIM",
    "font-optical-sizing": "DEFAULT_FONT_OPTICAL_SIZING",
    "-x-animation-color-interpolation": "DEFAULT_INTERPOLATION_TYPE",
    "-x-auto-font-size": "DEFAULT_AUTO_FONT_SIZE",
    "offset-distance": "DEFAULT_OFFSET_DISTANCE",
    "flex-grow": "SL_DEFAULT_FLEX_GROW", "flex-shrink": "SL_DEFAULT_FLEX_SHRINK",
    "order": "SL_DEFAULT_ORDER", "linear-weight": "SL_DEFAULT_LINEAR_WEIGHT",
    "linear-weight-sum": "SL_DEFAULT_LINEAR_WEIGHT_SUM",
    "flex-direction": "SL_DEFAULT_FLEX_DIRECTION", "flex-wrap": "SL_DEFAULT_FLEX_WRAP",
    "justify-content": "SL_DEFAULT_JUSTIFY_CONTENT", "align-items": "SL_DEFAULT_ALIGN_ITEMS",
    "align-self": "SL_DEFAULT_ALIGN_SELF", "align-content": "SL_DEFAULT_ALIGN_CONTENT",
    "display": "SL_DEFAULT_DISPLAY", "position": "SL_DEFAULT_POSITION",
    "direction": "SL_DEFAULT_DIRECTION", "linear-orientation": "SL_DEFAULT_LINEAR_ORIENTATION",
    "linear-layout-gravity": "SL_DEFAULT_LINEAR_LAYOUT_GRAVITY",
    "linear-gravity": "SL_DEFAULT_LINEAR_GRAVITY",
    "linear-cross-gravity": "SL_DEFAULT_LINEAR_CROSS_GRAVITY",
    "relative-center": "SL_DEFAULT_RELATIVE_CENTER",
    "border-left-style": "SL_DEFAULT_BORDER_STYLE",
    "border-right-style": "SL_DEFAULT_BORDER_STYLE",
    "border-top-style": "SL_DEFAULT_BORDER_STYLE",
    "border-bottom-style": "SL_DEFAULT_BORDER_STYLE",
    "box-sizing": "SL_DEFAULT_BOX_SIZING", "justify-self": "SL_DEFAULT_JUSTIFY_SELF",
    "justify-items": "SL_DEFAULT_JUSTIFY_ITEMS", "grid-auto-flow": "SL_DEFAULT_GRID_AUTO_FLOW",
    "relative-layout-once": "SL_DEFAULT_RELATIVE_LAYOUT_ONCE",
    "-x-box-propagate-min-constraints": "SL_DEFAULT_X_BOX_PROPAGATE_MIN_CONSTRAINTS",
    "-x-box-match-parent-size": "SL_DEFAULT_X_BOX_MATCH_PARENT_SIZE",
}

# rule -> (risk, display title); rules starting with missing_ map into missing_metadata.
RULE_META = {
    "shorthand_table_mismatches": ("medium", "Runtime-expanding handlers missing from shorthandCSSProperties"),
    "shorthand_mismatches": ("medium", "Shorthand mismatches vs css_property.cc"),
    "platform_layout_conflicts": ("high", "Layout-only vs FOREACH_PLATFORM_PROPERTY conflicts"),
    "default_value_mismatches": ("high", "Default value mismatches vs C++ headers"),
    "enum_syntax_mismatches": ("medium", "Enum values vs formal_syntax mismatches"),
    "non_enum_with_values": ("medium", "Non-enum properties with values array"),
    "missing_handler_references": ("high", "Complex properties missing registered parser handler"),
    "compat_data_key_mismatches": ("high", "Compat data top-level key mismatches"),
    "invalid_formal_syntax": ("medium", "Invalid formal_syntax value references"),
    "legacy_compat_keys": ("low", "Legacy compat_data placeholder keys"),
    "missing_desc": ("low", None),
    "missing_formal_syntax": ("low", None),
    "missing_compat_data": ("medium", None),
}
AUDIT_RULE_KEYS = tuple(k for k, (_, title) in RULE_META.items() if title)
METADATA_RULE_KEYS = ("desc", "formal_syntax", "compat_data")


def to_hump(name):
    return "".join(p[:1].upper() + p[1:] for p in re.split(r"[-_]", name) if p)


def _strip_cpp_comments(text):
    return CPP_COMMENT_RE.sub("", text)


def _extract_table(path, pattern, item_pattern, label):
    match = re.search(pattern, Path(path).read_text(encoding="utf-8"), re.S)
    if not match:
        raise ValueError(f"Cannot locate {label} in C++ source")
    return set(re.findall(item_pattern, match.group(1)))


def _parse_registered_handlers(unit_handler_cc, parser_dir):
    uh_text = _strip_cpp_comments(Path(unit_handler_cc).read_text(encoding="utf-8"))
    registered_ns = set(re.findall(r"(\w+)::Register\(\s*interceptors_\s*\)", uh_text))
    if not registered_ns:
        raise ValueError(f"Cannot locate handler registrations in {unit_handler_cc}")
    pdir = Path(parser_dir)
    handler_files = [
        p for p in sorted(pdir.glob("*_handler.*"))
        if p.suffix in (".cc", ".h") and "_unittest" not in p.name
    ] if pdir.is_dir() else []
    if not handler_files:
        raise ValueError(f"No parser handler files found in {pdir}")

    registered, expands_only = set(), {}
    for path in handler_files:
        text = _strip_cpp_comments(path.read_text(encoding="utf-8"))
        if not any(ns in registered_ns for ns in re.findall(r"namespace\s+(\w+)\s*\{", text)):
            continue
        reg_match = re.search(r"HANDLER_REGISTER_IMPL\s*\(\s*\)\s*\{([^}]*)\}", text, re.S)
        if not reg_match:
            continue
        ids = re.findall(r"array\s*\[\s*kPropertyID([A-Za-z0-9_]+)\s*\]", reg_match.group(1))
        impl = text[: reg_match.start()] + text[reg_match.end() :]
        writes_key = bool(re.search(r"output\.(?:insert_or_assign|emplace_or_assign)\s*\(\s*key\b|output\s*\[\s*key\s*\]", impl))
        written_ids = set(re.findall(
            r"(?:output\.(?:insert_or_assign|emplace_or_assign)|UnitHandler::Process)\s*\(\s*kPropertyID([A-Za-z0-9_]+)"
            r"|output\s*\[\s*kPropertyID([A-Za-z0-9_]+)\s*\]", impl,
        ))
        targets = {a or b for a, b in written_ids}
        for pid in ids:
            registered.add(pid)
            other = sorted(targets - {pid})
            if other and not writes_key:
                expands_only[pid] = (path.name, other)
    return registered, expands_only


def _find_legacy_compat_keys(obj, prefix="compat_data"):
    found = []
    if not isinstance(obj, dict):
        return found
    for key in sorted(obj):
        value = obj[key]
        if key == "__compat" or not isinstance(value, dict):
            continue
        path = f"{prefix}.{key}"
        if LEGACY_COMPAT_KEY_RE.match(key):
            compat = value.get("__compat")
            desc = compat.get("description", "") if isinstance(compat, dict) else ""
            found.append((path, key, desc if isinstance(desc, str) else ""))
        found.extend(_find_legacy_compat_keys(value, path))
    return found


def audit_css_defines(
    lynx_root=LYNX_ROOT, css_defines_dir=None, css_property_cc=None,
    computed_style_h=None, default_computed_h=None, default_layout_h=None,
    config_h=None, parser_dir=None, unit_handler_cc=None, value_defines_json=None,
):
    root = Path(lynx_root)
    gen_dir = root / "tools/css_generator"
    css_dir = Path(css_defines_dir or gen_dir / "css_defines")
    define_files = sorted(css_dir.glob("*.json")) if css_dir.is_dir() else []
    if not define_files:
        raise ValueError(f"No CSS define JSON files found in {css_dir}")
    val_path = Path(value_defines_json or gen_dir / "value_defines/value_defines.json")
    value_defines = json.loads(val_path.read_text(encoding="utf-8")).get("values", {}) if val_path.exists() else None

    cc_shorthands = _extract_table(
        css_property_cc or root / "core/renderer/css/css_property.cc",
        r"shorthandCSSProperties\{([^}]+)\}", r"kPropertyID([A-Za-z0-9_]+)", "CSS property table",
    )
    platform_props = _extract_table(
        computed_style_h or root / "core/renderer/css/computed_css_style.h",
        r"#define FOREACH_PLATFORM_PROPERTY\(V\)(.*?)\n\n", r"V\(([A-Za-z0-9_]+)\)", "CSS property table",
    )
    registered_handlers, runtime_expands = _parse_registered_handlers(
        unit_handler_cc or root / "core/renderer/css/unit_handler.cc",
        parser_dir or root / "core/renderer/css/parser",
    )
    headers = {
        False: ("core/style/default_computed_style.h",
                Path(default_computed_h or root / "core/style/default_computed_style.h").read_text(encoding="utf-8")),
        True: ("core/renderer/starlight/style/default_layout_style.h",
               Path(default_layout_h or root / "core/renderer/starlight/style/default_layout_style.h").read_text(encoding="utf-8")),
    }
    font_match = re.search(
        r"#define\s+DEFAULT_FONT_SIZE_DP\s+(\d+)",
        Path(config_h or root / "core/renderer/tasm/config.h").read_text(encoding="utf-8"),
    )
    if not font_match:
        raise ValueError("Cannot read DEFAULT_FONT_SIZE_DP from the engine config")
    default_font_size_dp = font_match.group(1)

    defines = [(p.name, json.loads(p.read_text(encoding="utf-8"))) for p in define_files]
    report = {
        "schema_version": 1, "total_properties": len(defines),
        **{rule: [] for rule in AUDIT_RULE_KEYS},
        "missing_metadata": {k: [] for k in METADATA_RULE_KEYS},
        "risk_summary": {"high": 0, "medium": 0, "low": 0}, "findings": [],
    }

    def add(rule, filename, data, key, message=None, evidence=None):
        risk = RULE_META[rule][0]
        target = report["missing_metadata"][rule[8:]] if rule.startswith("missing_") and rule not in AUDIT_RULE_KEYS else report[rule]
        target.append(key)
        report["risk_summary"][risk] += 1
        entry = {
            "rule": rule, "risk": risk, "property": data.get("name", ""),
            "id": data.get("id"), "file": filename, "key": key, "message": message or key,
        }
        if evidence is not None:
            entry["evidence"] = evidence
        report["findings"].append(entry)

    for filename, data in defines:
        name, prop_type = data.get("name", ""), data.get("type", "")
        hump = to_hump(name)
        is_shorthand = data.get("is_shorthand") is True
        in_cc = hump in cc_shorthands

        if hump in runtime_expands and not in_cc:
            handler_file, targets = runtime_expands[hump]
            msg = (
                f"{filename}: {handler_file} expands to {targets} "
                f"(JSON is_shorthand={str(is_shorthand).lower()}), missing from css_property.cc shorthandCSSProperties"
            )
            add("shorthand_table_mismatches", filename, data, msg, evidence={
                "source": f"core/renderer/css/parser/{handler_file}",
                "expands_to": targets, "in_shorthand_table": False, "actual_is_shorthand": is_shorthand,
            })
        elif is_shorthand != in_cc:
            detail = "not in css_property.cc shorthandCSSProperties (handler does not expand)" if is_shorthand else "but present in css_property.cc shorthandCSSProperties"
            msg = f"{filename}: is_shorthand={str(is_shorthand).lower()} in JSON, {detail}"
            add("shorthand_mismatches", filename, data, msg, evidence={
                "source": "core/renderer/css/css_property.cc",
                "symbol": f"shorthandCSSProperties (kPropertyID{hump})",
                "expected_is_shorthand": in_cc, "actual_is_shorthand": is_shorthand,
            })

        if data.get("consumption_status") == "layout-only" and hump in platform_props:
            msg = f"{filename}: consumption_status='layout-only' but listed in FOREACH_PLATFORM_PROPERTY"
            add("platform_layout_conflicts", filename, data, msg, evidence={
                "source": "core/renderer/css/computed_css_style.h",
                "symbol": f"FOREACH_PLATFORM_PROPERTY({hump})", "actual_consumption_status": "layout-only",
            })

        if name in CPP_DEFAULTS:
            const_name = CPP_DEFAULTS[name]
            src_path, text = headers[const_name.startswith("SL_")]
            match = re.search(rf"\b{const_name}\s*=\s*([^;]+);", text)
            if not match:
                raise ValueError(f"Cannot read C++ initializer for {const_name}")
            literal, actual = match.group(1).strip(), data.get("default_value", "")
            enum = re.fullmatch(r"\w+::k(\w+)", literal)
            if enum:
                matches = isinstance(actual, str) and to_hump(actual) == enum.group(1)
            elif literal in ("false", "true"):
                matches = actual == literal
            elif re.fullmatch(r"-?\d+(?:\.\d+)?f?", literal):
                try:
                    matches = float(actual) == float(literal.rstrip("f"))
                except (TypeError, ValueError):
                    matches = False
            else:
                raise ValueError(f"Unsupported C++ initializer for {const_name}: {literal}")
            if not matches:
                msg = f"{filename}: default_value={actual!r}, C++ {const_name}={literal}"
                add("default_value_mismatches", filename, data, msg, evidence={
                    "source": src_path, "symbol": const_name, "expected": literal, "actual": actual,
                })

        if name == "font-size":
            actual_default, expected_px = data.get("default_value", ""), f"{default_font_size_dp}px"
            if actual_default != expected_px:
                msg = f"{filename}: default_value={actual_default!r}, C++ DEFAULT_FONT_SIZE_DP={default_font_size_dp} ({expected_px!r})"
                add("default_value_mismatches", filename, data, msg, evidence={
                    "source": "core/renderer/tasm/config.h", "symbol": "DEFAULT_FONT_SIZE_DP",
                    "expected": expected_px, "actual": actual_default,
                })

        values, syntax = data.get("values"), data.get("formal_syntax")
        formal_syntax = syntax.strip() if isinstance(syntax, str) else ""
        if prop_type == "enum" and values and formal_syntax:
            val_set = {v["value"] for v in values if isinstance(v, dict) and "value" in v}
            syn_set = {p.strip() for p in formal_syntax.split("|") if p.strip()}
            if val_set != syn_set:
                msg = f"{filename}: values={sorted(val_set)} vs formal_syntax={sorted(syn_set)}"
                add("enum_syntax_mismatches", filename, data, msg, evidence={
                    "values": sorted(val_set), "formal_syntax": sorted(syn_set),
                })

        if prop_type != "enum" and values:
            raw_vals = [v.get("value") if isinstance(v, dict) else v for v in values]
            msg = f"{filename}: type={prop_type!r} also defines values={raw_vals}"
            add("non_enum_with_values", filename, data, msg, evidence={"type": prop_type, "values": raw_vals})

        if prop_type not in GENERATED_TYPES and hump not in registered_handlers:
            msg = f"{filename}: type={prop_type!r} has no registered kPropertyID{hump} handler in UnitHandler"
            add("missing_handler_references", filename, data, msg, evidence={
                "source": "core/renderer/css/unit_handler.cc", "symbol": f"kPropertyID{hump}", "type": prop_type,
            })

        if formal_syntax and value_defines is not None:
            unknown = sorted({f"<{r}>" for r in VALUE_REF_RE.findall(formal_syntax) if f"<{r}>" not in value_defines})
            if unknown:
                msg = f"{filename}: unknown value references {unknown}"
                add("invalid_formal_syntax", filename, data, msg, evidence={
                    "formal_syntax": formal_syntax, "unknown_references": unknown,
                })

        if "compat_data" in data:
            compat = data.get("compat_data")
            if not isinstance(compat, dict) or set(compat) != {name}:
                keys = sorted(compat) if isinstance(compat, dict) else type(compat).__name__
                msg = f"{filename}: compat_data keys {keys!r} must match {name!r}"
                add("compat_data_key_mismatches", filename, data, msg, evidence={"expected": name, "actual": keys})
            else:
                for key_path, bad_key, desc_text in _find_legacy_compat_keys(compat):
                    add("legacy_compat_keys", filename, data, f"{filename}: {key_path}",
                        f"{filename}: legacy compat key {bad_key!r} at {key_path}",
                        evidence={"path": key_path, "key": bad_key, "description": desc_text})

        desc = data.get("desc")
        if not isinstance(desc, str) or not desc.strip():
            add("missing_desc", filename, data, filename, f"{filename}: missing or empty desc")
        if not formal_syntax:
            add("missing_formal_syntax", filename, data, filename, f"{filename}: missing or empty formal_syntax")
        if "compat_data" not in data:
            add("missing_compat_data", filename, data, filename, f"{filename}: missing compat_data")

    return report


def extract_rule_findings(report):
    result = {rule: list(report[rule]) for rule in AUDIT_RULE_KEYS}
    result.update({f"missing_{k}": list(report["missing_metadata"][k]) for k in METADATA_RULE_KEYS})
    return result


def filter_report_by_risk(report, risk):
    if not risk:
        return report
    items = [item for item in report["findings"] if item["risk"] == risk]
    out = {
        "schema_version": report["schema_version"], "total_properties": report["total_properties"],
        "risk_filter": risk, **{rule: [] for rule in AUDIT_RULE_KEYS},
        "missing_metadata": {k: [] for k in METADATA_RULE_KEYS},
        "risk_summary": {"high": 0, "medium": 0, "low": 0}, "findings": items,
    }
    for item in items:
        rule = item["rule"]
        target = out[rule] if rule in AUDIT_RULE_KEYS else out["missing_metadata"][rule[8:]]
        target.append(item["key"])
        out["risk_summary"][item["risk"]] += 1
    return out


def format_report(report):
    rs = report["risk_summary"]
    lines = [f"Audited {report['total_properties']} CSS property definitions (high={rs['high']}, medium={rs['medium']}, low={rs['low']}):"]
    for rule in AUDIT_RULE_KEYS:
        risk, title = RULE_META[rule]
        items = report[rule]
        lines.append(f"\n[{risk.upper()}][{title}] ({len(items)})")
        lines.extend(f"  - {item}" for item in items)
    meta = report["missing_metadata"]
    lines.append(
        f"\n[Missing metadata counts] desc={len(meta['desc'])} (low), "
        f"formal_syntax={len(meta['formal_syntax'])} (low), compat_data={len(meta['compat_data'])} (medium)"
    )
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(description="Audit Lynx CSS define JSON files against C++ engine sources.")
    parser.add_argument("--json", action="store_true", help="Output the full audit report as JSON.")
    parser.add_argument("--risk", choices=("high", "medium", "low"), help="Filter findings by risk level.")
    parser.add_argument("--lynx-root", default=str(LYNX_ROOT), help="Override the Lynx repository root.")
    parser.add_argument("--css-defines-dir", help="Override the css_defines directory to audit.")
    args = parser.parse_args(argv)
    try:
        report = audit_css_defines(lynx_root=args.lynx_root, css_defines_dir=args.css_defines_dir)
    except (ValueError, OSError) as err:
        print(f"error: {err}", file=sys.stderr)
        return 1
    if args.risk:
        report = filter_report_by_risk(report, args.risk)
    print(json.dumps(report, indent=2, ensure_ascii=False) if args.json else format_report(report))
    return 0


if __name__ == "__main__":
    sys.exit(main())
