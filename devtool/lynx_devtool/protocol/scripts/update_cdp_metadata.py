#!/usr/bin/env python3
# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

"""Checks or updates Lynx DevTool CDP metadata.

    update_cdp_metadata.py --check   run every check item
    update_cdp_metadata.py --write   rewrite the manifest

The usual entry point is `cdp_contract.py check` / `cdp_contract.py write`.

The manifest is committed because `since` cannot be derived from code. Like a
lockfile it is maintained by the tool, not edited by hand, and its changes are
reviewed together with the code. Its inventory:

- Natively handled methods: every method a domain agent registers.
- Engine methods: exact entries in the PrimJS method map. Native methods in
  the same domain override the domain default.

Domain agents are scanned lexically: sources are split into tokens with
comments removed and string literals kept as single tokens, so that a
registration inside a comment is not counted. Macros are not expanded: a
registration produced indirectly is not recognized.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Tuple

import check_cdp_contract as checks
from load_cdp_contract import (
    ContractError,
    Manifest,
    Paths,
    Upstream,
    build_contract,
    load_manifest,
    load_yaml_module,
)
UPSTREAM_ROOT = "https://chromedevtools.github.io/devtools-protocol/tot"
V8_CDP_ROOT = "https://chromedevtools.github.io/devtools-protocol/1-3"
METHOD_NAME_PATTERN = r"[A-Za-z][A-Za-z0-9]*\.[A-Za-z][A-Za-z0-9_]*"
PRIMJS_FUNCTION_RE = re.compile(
    r"const\s+debug_function_type\s*&\s*GetDebugFunctionMap\s*\(\)\s*\{",
    re.MULTILINE,
)
PRIMJS_METHOD_RE = re.compile(rf'\{{\s*"({METHOD_NAME_PATTERN})"\s*,')
LYNX_VERSION_RE = re.compile(
    r"^#define\s+LYNX_VERSION\s+tasm::V_([0-9]+)_([0-9]+)\b",
    re.MULTILINE,
)
REGISTER_FUNCTION_RE = re.compile(
    r"void\s+LynxDevToolNG::Register(Global|Instance)DomainAgents\s*\([^)]*\)\s*\{",
    re.MULTILINE,
)
REGISTER_AGENT_RE = re.compile(
    r'(?:\bglobal_dispatcher\.)?RegisterAgent\s*\(\s*"([A-Za-z][A-Za-z0-9]*)"'
)


@dataclass(frozen=True)
class InventoryMethod:
    domain: str
    method: str
    source: str
    route: str


def scan_current_lynx_version(paths: Paths) -> str:
    source = paths.lynx_config_source
    if not source.exists():
        raise ContractError(f"missing Lynx version source: {source}")
    found = LYNX_VERSION_RE.search(source.read_text(encoding="utf-8"))
    if not found:
        raise ContractError(f"cannot find LYNX_VERSION in {paths.relative(source)}; expected tasm::V_<major>_<minor>")
    return f"{int(found.group(1))}.{int(found.group(2))}"


# Tokenizer


@dataclass(frozen=True)
class Token:
    kind: str  # 'id', 'str', 'num', 'punct'
    text: str
    line: int


_PUNCT2 = ("::", "->", "==", "!=", "<=", ">=", "&&", "||", "++", "--", "<<", ">>")
_RAW_STRING_RE = re.compile(r'(?:u8|u|U|L)?R"([^ ()\\\t\n]{0,16})\(')


def tokenize(text: str) -> List[Token]:
    tokens: List[Token] = []
    i, n, line = 0, len(text), 1
    while i < n:
        c = text[i]
        if c == "\n":
            line += 1
            i += 1
            continue
        if c in " \t\r\f\v\\":
            i += 1
            continue
        if text.startswith("//", i):
            end = text.find("\n", i)
            i = n if end < 0 else end
            continue
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            line += text.count("\n", i, end)
            i = end
            continue
        if c == "#" and _at_line_start(text, i):
            # Skip preprocessor directives, including continued lines.
            end = i
            while True:
                end = text.find("\n", end)
                if end < 0:
                    end = n
                    break
                if text[end - 1] == "\\":
                    end += 1
                    continue
                break
            line += text.count("\n", i, end)
            i = end
            continue
        raw = _RAW_STRING_RE.match(text, i)
        if raw:
            delimiter = ")" + raw.group(1) + '"'
            end = text.find(delimiter, raw.end())
            end = n if end < 0 else end + len(delimiter)
            tokens.append(Token("str", text[raw.end() : end - len(delimiter)], line))
            line += text.count("\n", i, end)
            i = end
            continue
        if c == '"':
            j = i + 1
            chars = []
            while j < n and text[j] != '"':
                if text[j] == "\\" and j + 1 < n:
                    chars.append(text[j : j + 2])
                    j += 2
                    continue
                if text[j] == "\n":
                    break
                chars.append(text[j])
                j += 1
            tokens.append(Token("str", "".join(chars), line))
            i = j + 1
            continue
        if c == "'":
            j = i + 1
            while j < n and text[j] != "'":
                j += 2 if text[j] == "\\" else 1
            tokens.append(Token("num", text[i : j + 1], line))
            i = j + 1
            continue
        if c.isalpha() or c == "_":
            j = i + 1
            while j < n and (text[j].isalnum() or text[j] == "_"):
                j += 1
            tokens.append(Token("id", text[i:j], line))
            i = j
            continue
        if c.isdigit():
            j = i + 1
            while j < n and (text[j].isalnum() or text[j] in "._'"):
                j += 1
            tokens.append(Token("num", text[i:j], line))
            i = j
            continue
        matched = next((p for p in _PUNCT2 if text.startswith(p, i)), c)
        tokens.append(Token("punct", matched, line))
        i += len(matched)
    return tokens


def _at_line_start(text: str, index: int) -> bool:
    j = index - 1
    while j >= 0 and text[j] in " \t":
        j -= 1
    return j < 0 or text[j] == "\n"


def match(tokens: List[Token], index: int, pattern: Iterable[str]) -> bool:
    """Return whether the token texts at `index` equal `pattern`. '<str>'
    matches any string literal."""

    for offset, expected in enumerate(pattern):
        position = index + offset
        if position >= len(tokens):
            return False
        token = tokens[position]
        if expected == "<str>":
            if token.kind != "str":
                return False
        elif token.kind == "str" or token.text != expected:
            return False
    return True


# Scan results


@dataclass
class Site:
    path: str
    line: int


@dataclass
class ScanResult:
    # 'Domain.method' -> registration sites
    methods: Dict[str, List[Site]] = field(default_factory=dict)
    # Domain -> 'global' / 'instance' / 'global-and-instance'
    scopes: Dict[str, str] = field(default_factory=dict)
    # PrimJS method map
    primjs_methods: List[str] = field(default_factory=list)
    primjs_source: str = ""


_METHOD_NAME_RE = re.compile(r"[A-Z][A-Za-z0-9]*\.[a-z][A-Za-z0-9]*")


def _scan_registrations(tokens: List[Token], rel: str, result: ScanResult) -> None:
    """Record functions_map_["Domain.method"] = ... and method == "Domain.method"
    in a domain agent."""

    for i in range(len(tokens)):
        name = None
        if match(tokens, i, ("functions_map_", "[", "<str>", "]", "=")):
            name = tokens[i + 2].text
        elif match(tokens, i, ("method", "==", "<str>")):
            name = tokens[i + 2].text
        if name and _METHOD_NAME_RE.fullmatch(name):
            result.methods.setdefault(name, []).append(Site(rel, tokens[i].line))


def domain_agent_sources(paths: Paths) -> List[Path]:
    if not paths.domain_agent_dir.exists():
        raise ContractError(f"missing domain agent directory: {paths.domain_agent_dir}")
    return [
        path
        for path in sorted(paths.domain_agent_dir.glob("*.cc"))
        if not path.name.endswith("_unittest.cc")
    ]


def scan_primjs_methods(paths: Paths) -> List[str]:
    source = paths.primjs_protocols_source
    if not source.exists():
        raise ContractError(
            f"missing PrimJS CDP method map: {source}\n"
            "Sync dependencies so third_party/quickjs is populated."
        )
    text = source.read_text(encoding="utf-8")
    found = PRIMJS_FUNCTION_RE.search(text)
    if not found:
        raise ContractError(f"cannot find GetDebugFunctionMap() in {paths.relative(source)}")
    methods = PRIMJS_METHOD_RE.findall(extract_braced_block(text, found.end() - 1))
    if not methods:
        raise ContractError(f"no CDP methods found in {paths.relative(source)}")
    return sorted(set(methods))


def scan(paths: Paths) -> ScanResult:
    result = ScanResult()
    for path in domain_agent_sources(paths):
        tokens = tokenize(path.read_text(encoding="utf-8", errors="replace"))
        _scan_registrations(tokens, paths.relative(path), result)
    result.scopes = scan_domain_scopes(paths.registration_source)
    result.primjs_methods = scan_primjs_methods(paths)
    result.primjs_source = paths.relative(paths.primjs_protocols_source)
    return result


def inventory(scan: ScanResult) -> Tuple[List[InventoryMethod], List[str]]:
    """Return the method inventory and problems.

    Every method a domain agent registers is listed, documented or not;
    find_missing_custom_docs reports a Lynx extension without YAML.
    """

    problems: List[str] = []
    methods: Dict[str, InventoryMethod] = {}
    for name in scan.primjs_methods:
        domain, method = name.split(".", 1)
        methods[name] = InventoryMethod(domain, method, scan.primjs_source, "engine")
    for name, sites in sorted(scan.methods.items()):
        domain, method = name.split(".", 1)
        # Legacy agents can run local hooks before forwarding a command.
        if name in methods:
            continue
        sources = sorted({site.path for site in sites})
        methods[name] = InventoryMethod(domain, method, sources[0], "native")
    return [methods[key] for key in sorted(methods)], problems


def scan_domain_scopes(source_file: Path) -> Dict[str, str]:
    if not source_file.exists():
        raise ContractError(f"missing domain registration source: {source_file}")
    text = source_file.read_text(encoding="utf-8")
    domain_scopes: Dict[str, set] = {}
    for found in REGISTER_FUNCTION_RE.finditer(text):
        scope = "global" if found.group(1) == "Global" else "instance"
        body = extract_braced_block(text, found.end() - 1)
        for domain in REGISTER_AGENT_RE.findall(body):
            domain_scopes.setdefault(domain, set()).add(scope)
    scopes: Dict[str, str] = {}
    for domain, found_scopes in domain_scopes.items():
        if found_scopes == {"global", "instance"}:
            scopes[domain] = "global-and-instance"
        else:
            (scopes[domain],) = tuple(found_scopes)
    return scopes


def extract_braced_block(text: str, open_brace_index: int) -> str:
    depth = 0
    for index in range(open_brace_index, len(text)):
        char = text[index]
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return text[open_brace_index + 1 : index]
    raise ContractError("unterminated function body while scanning domain registration")


def yaml_scalar(value: str) -> str:
    if re.fullmatch(r"[A-Za-z0-9_./:#-]+", value):
        return value
    return json.dumps(value)


def yaml_quoted_string(value: str) -> str:
    return "'" + value.replace("'", "''") + "'"


def build_manifest_text(
    methods: List[InventoryMethod],
    scopes: Dict[str, str],
    upstream: Upstream,
    existing: Manifest,
    current_version: str,
) -> str:
    domains: Dict[str, List[InventoryMethod]] = {}
    for method in methods:
        domains.setdefault(method.domain, []).append(method)

    missing_scope = sorted(domain for domain in domains if domain not in scopes)
    if missing_scope:
        raise ContractError("methods found for unregistered domains: " + ", ".join(missing_scope))

    existing_since: Dict[Tuple[str, str], str] = {}
    for domain in existing.domains:
        for method in domain.methods:
            if not method.since:
                raise ContractError(
                    f"existing manifest entry {domain.name}.{method.name} is missing mandatory `since`"
                )
            existing_since[(domain.name, method.name)] = method.since

    upstream_methods = upstream.method_names()
    lines = [
        "# Copyright 2026 The Lynx Authors. All rights reserved.",
        "# Licensed under the Apache License Version 2.0 that can be found in the",
        "# LICENSE file in the root directory of this source tree.",
        "#",
        "# Generated by devtool/lynx_devtool/protocol/scripts/cdp_contract.py write.",
        "# Do not edit by hand.",
        "",
        "version: 3",
        "generatedFrom:",
        "  chromeDevToolsProtocol: cdp_upstream/protocol.json",
        f"upstreamRoot: {yaml_scalar(UPSTREAM_ROOT)}",
        "externalReferences:",
        "  v8:",
        "    displayName: V8",
        f"    cdpRoot: {yaml_scalar(V8_CDP_ROOT)}",
        "domains:",
    ]
    for domain in sorted(domains):
        entries = domains[domain]
        route = "engine" if any(m.route == "engine" for m in entries) else "native"
        lines.extend(
            [
                f"  - name: {yaml_scalar(domain)}",
                f"    origin: {'standard' if domain in upstream_methods else 'lynx-extension'}",
                f"    scope: {scopes[domain]}",
                f"    route: {route}",
                "    methods:",
            ]
        )
        for method in sorted(entries, key=lambda item: item.method):
            standard = method.method in upstream_methods.get(domain, set())
            since = existing_since.get((domain, method.method), current_version)
            lines.extend(
                [
                    f"      - name: {yaml_scalar(method.method)}",
                    f"        origin: {'standard' if standard else 'lynx-extension'}",
                    f"        since: {yaml_quoted_string(since)}",
                    f"        source: {yaml_scalar(method.source)}",
                ]
            )
            if method.route != route:
                lines.append(f"        route: {method.route}")
    lines.append("")
    return "\n".join(lines)


def expected_manifest(paths: Paths, scan: ScanResult) -> Tuple[str, List[str]]:
    """Return the manifest text the scanned code implies, and problems."""
    upstream = Upstream(paths.upstream_schema)
    methods, problems = inventory(scan)
    text = build_manifest_text(
        methods,
        scan.scopes,
        upstream,
        load_manifest(paths.manifest),
        scan_current_lynx_version(paths),
    )
    return text, problems


# Command line


UPDATE_COMMAND = (
    "  tools/env.sh python3 devtool/lynx_devtool/protocol/scripts/cdp_contract.py write"
)


def _manifest_from_text(text: str) -> Manifest:
    with tempfile.NamedTemporaryFile("w", suffix=".yaml", delete=False, encoding="utf-8") as handle:
        handle.write(text)
        name = handle.name
    try:
        return load_manifest(Path(name))
    finally:
        os.unlink(name)


def collect_findings(paths: Paths) -> Tuple[List[checks.Finding], bool]:
    """Return the findings, and whether the manifest needs to be rewritten."""

    expected, inventory_problems = expected_manifest(paths, scan(paths))
    # Check the docs against the manifest the code implies, so that a stale
    # manifest is reported once instead of again as missing docs.
    manifest = _manifest_from_text(expected)
    contract = build_contract(paths, manifest)

    stale = checks.check_manifest(paths, expected)
    findings: List[checks.Finding] = list(stale)
    findings += [checks.Finding("error", problem) for problem in inventory_problems]
    findings += checks.check_docs(paths, manifest)
    findings += checks.check_yaml_format(paths)
    findings += checks.check_contract(contract)
    findings += checks.check_examples(contract, paths)
    findings += checks.check_non_object_results(contract)
    return findings, bool(stale)


def _plural(n: int, word: str) -> str:
    return f"{n} {word}" + ("" if n == 1 else "s")


def command_check(paths: Paths) -> int:
    findings, stale = collect_findings(paths)
    for finding in findings:
        print(f"{finding.severity}: {finding.message}", file=sys.stderr)

    errors = sum(f.severity == "error" for f in findings)
    warnings = sum(f.severity == "warning" for f in findings)
    print(f"check: {'failed' if errors else 'passed'}; "
          f"{_plural(errors, 'error')}, {_plural(warnings, 'warning')}")
    if stale:
        print("update the manifest with:")
        print(UPDATE_COMMAND)
    return 1 if errors else 0


def command_write(paths: Paths) -> int:
    expected, problems = expected_manifest(paths, scan(paths))
    if problems:
        for problem in problems:
            print(f"error: {problem}", file=sys.stderr)
        return 1
    target = paths.relative(paths.manifest)
    if paths.manifest.exists() and paths.manifest.read_text(encoding="utf-8") == expected:
        print(f"{target} is up to date")
    else:
        paths.manifest.write_text(expected, encoding="utf-8")
        print(f"updated {target}")
    missing = checks.check_docs(paths, load_manifest(paths.manifest))
    for finding in missing:
        print(f"{finding.severity}: {finding.message}", file=sys.stderr)
    return 0


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        prog="update_cdp_metadata.py",
        description="Check or update Lynx DevTool CDP metadata.",
    )
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--write", action="store_true", help="rewrite the manifest")
    mode.add_argument("--check", action="store_true", help="run every check item")
    args = parser.parse_args(argv)

    paths = Paths.default()
    try:
        load_yaml_module()
        if args.write:
            return command_write(paths)
        return command_check(paths)
    except ContractError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
