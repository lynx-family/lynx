# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

"""The cdp-metadata check items.

| Function                 | Checks                                                     | On failure |
|--------------------------|------------------------------------------------------------|------------|
| check_manifest           | The manifest matches the registrations in code             | error      |
| check_docs               | Every extension method has YAML; no YAML without a method  | error      |
| check_yaml_format        | YAML format                                                | error      |
| check_contract           | The contract merges: refs resolve, no duplicates, defaults | error      |
| check_examples           | YAML examples match the contract                           | error      |
| check_non_object_results | Historical methods with a non-object result                | warning    |

YAML format: every structural key is enforced by CDP contract tooling;
unsupported keys are errors. What is written only in `description` or `notes`
is not guaranteed.

Field description:

    - name: tapCount
      type: integer           # or a list for unions: [string, integer]
      optional: true
      default: 1
      minimum: 0
      maximum: 200
    - name: frame
      ref: Page.Frame         # an upstream type
    - name: entries
      type: array
      items:
        type: object
        properties:
          - name: key
            type: string

An `object` either declares its fields in `properties` or omits `properties`
to accept any object; a free-form object becomes `Json::Value` in C++. A value
that need not be an object at all is `type: any`. Both are explained in
`description`. A historical method whose result is not an object sets
`returnsRoot: true` and describes the result as the single pseudo field
`name: result` in `returns`.
"""

from __future__ import annotations

import difflib
from dataclasses import dataclass
from pathlib import Path
from typing import Any, List, Tuple

from load_cdp_contract import (
    ALL_TYPES,
    NO_DEFAULT,
    Contract,
    ContractError,
    Manifest,
    Paths,
    Schema,
    read_yaml,
    validate,
    yaml_docs,
)


@dataclass
class Finding:
    severity: str  # 'error' or 'warning'
    message: str


def check_contract(contract: Contract) -> List[Finding]:
    findings = [Finding("error", f"{where}: {message}") for where, message in contract.problems]

    def check_object(schema: Schema, where: str) -> None:
        stack = [(schema, where)]
        visited: set = set()
        while stack:
            current, path = stack.pop()
            if id(current) in visited:
                continue
            visited.add(id(current))
            names = [f.name for f in current.properties or []]
            for name in sorted({n for n in names if names.count(n) > 1}):
                findings.append(Finding("error", f"{path}: duplicate field {name}"))
            if current.enum is not None and len(set(current.enum)) != len(current.enum):
                findings.append(Finding("error", f"{path}: duplicate enum values"))
            for f in current.properties or []:
                if f.default is not NO_DEFAULT:
                    error = validate(f.schema, f.default, f"{path}.{f.name} default")
                    if error:
                        findings.append(Finding("error", error))
                stack.append((f.schema, f"{path}.{f.name}"))
            if current.items is not None:
                stack.append((current.items, f"{path}[]"))

    for method in contract.methods.values():
        check_object(method.params, f"{method.name} params")
        check_object(method.returns, f"{method.name} result")
        for event in method.event_names:
            if event not in contract.events:
                findings.append(
                    Finding("error", f"{method.name} lists event {event}, which is not in the contract")
                )
    for event in contract.events.values():
        check_object(event.params, f"{event.name} params")
    return findings


def check_examples(contract: Contract, paths: Paths) -> List[Finding]:
    findings: List[Finding] = []

    def where(doc, index) -> str:
        return f"{paths.relative(doc)}:examples[{index}]"

    def check_event_message(message: dict, label: str) -> None:
        name = message.get("method")
        event = contract.events.get(name)
        if event is None:
            findings.append(Finding("error", f"{label}: event {name} is not in the contract"))
            return
        error = validate(event.params, message.get("params") or {}, "params")
        if error:
            findings.append(Finding("error", f"{label}: {error}"))

    for method in contract.methods.values():
        for index, example in enumerate(method.examples):
            label = where(method.doc, index)
            request = example.get("request")
            if isinstance(request, dict):
                if request.get("method") != method.name:
                    findings.append(
                        Finding("error", f"{label}: request method must be {method.name}")
                    )
                elif method.route != "engine":
                    error = validate(method.params, request.get("params") or {}, "params")
                    response_error = (example.get("response") or {}).get("error")
                    expected_invalid = isinstance(response_error, dict) and response_error.get("code") == -32602
                    if error and not expected_invalid:
                        findings.append(Finding("error", f"{label}: {error}"))
            response = example.get("response")
            if not isinstance(response, dict):
                continue
            if "method" in response:
                check_event_message(response, label)
            elif "result" in response:
                error = validate(method.returns, response["result"], "result")
                if error:
                    findings.append(Finding("error", f"{label}: {error}"))
    for event in contract.events.values():
        for index, example in enumerate(event.examples):
            message = example.get("response") or example.get("event")
            if isinstance(message, dict):
                check_event_message(message, where(event.doc, index))
    return findings


def check_manifest(paths: Paths, expected: str) -> List[Finding]:
    if not paths.manifest.exists():
        return [Finding("error", "DevTool CDP metadata is missing.")]
    actual = paths.manifest.read_text(encoding="utf-8")
    if actual == expected:
        return []
    diff = "\n".join(
        difflib.unified_diff(
            actual.splitlines(),
            expected.splitlines(),
            fromfile=paths.relative(paths.manifest),
            tofile=f"{paths.relative(paths.manifest)} (expected)",
            lineterm="",
        )
    )
    return [Finding("error", "DevTool CDP metadata is stale.\n" + diff)]


def check_docs(paths: Paths, manifest: Manifest) -> List[Finding]:
    """Compare the YAML documents with the manifest, so that a method whose
    YAML fails to merge (check_yaml_format, check_contract) is not also reported as undocumented."""

    findings = []
    docs = yaml_docs(paths, "methods")
    registered = set()
    for domain in manifest.domains:
        for method in domain.methods:
            name = f"{domain.name}.{method.name}"
            registered.add(name)
            if method.origin == "lynx-extension" and name not in docs:
                doc = paths.custom_docs_dir / domain.name / "methods" / f"{method.name}.yaml"
                findings.append(Finding("error", f"missing custom CDP doc: {paths.relative(doc)}"))
    for name, doc in docs.items():
        if name not in registered:
            findings.append(
                Finding("error", f"custom CDP doc without matching method: {paths.relative(doc)}")
            )
    return findings


def check_non_object_results(contract: Contract) -> List[Finding]:
    return [
        Finding("warning", f"{m.name} returns {'|'.join(m.returns.types)}")
        for m in sorted(contract.methods.values(), key=lambda m: m.name)
        if m.root_result and m.returns.types != ("object",)
    ]


# YAML format


METHOD_KEYS = {
    "summary",
    "description",
    "parameters",
    "returns",
    "returnsRoot",
    "events",
    "notes",
    "examples",
}
EVENT_KEYS = {"summary", "description", "parameters", "notes", "examples", "route"}
FIELD_KEYS = {
    "name",
    "type",
    "ref",
    "optional",
    "default",
    "description",
    "enum",
    "minimum",
    "maximum",
    "items",
    "properties",
    "deprecated",
    "experimental",
}
SCHEMA_KEYS = FIELD_KEYS - {"name", "optional", "default"}


def _kinds(value: Any) -> Tuple[List[str], str]:
    if isinstance(value, str):
        if "|" in value:
            return [], "union types are written as a list, e.g. type: [string, integer]"
        return [value], ""
    if isinstance(value, list) and value and all(isinstance(v, str) for v in value):
        return list(value), ""
    return [], f"type must be a type name or a list of type names, got {value!r}"


def check_schema(node: Any, where: str, problems: List[str], is_field: bool) -> None:
    if not isinstance(node, dict):
        problems.append(f"{where}: expected a mapping")
        return
    allowed = FIELD_KEYS if is_field else SCHEMA_KEYS
    for key in node:
        if key not in allowed:
            problems.append(f"{where}: unknown key {key!r}")
    has_type, has_ref = "type" in node, "ref" in node
    if has_type == has_ref:
        problems.append(f"{where}: exactly one of type and ref is required")
        return
    if has_ref:
        ref = node["ref"]
        if not isinstance(ref, str) or ref.count(".") != 1:
            problems.append(f"{where}: ref must be 'Domain.Type'")
        for key in ("properties", "items", "enum", "minimum", "maximum"):
            if key in node:
                problems.append(f"{where}: {key} cannot be combined with ref")
        return
    kinds, error = _kinds(node["type"])
    if error:
        problems.append(f"{where}: {error}")
        return
    for kind in kinds:
        if kind not in ALL_TYPES:
            problems.append(
                f"{where}: type {kind!r} is not one of {', '.join(ALL_TYPES)}"
            )
    if len(set(kinds)) != len(kinds):
        problems.append(f"{where}: duplicate union members")
    if "any" in kinds and len(kinds) > 1:
        problems.append(f"{where}: any cannot be part of a union")
    if "object" in kinds:
        if "properties" not in node:
            pass  # a free-form object
        elif not isinstance(node["properties"], list):
            problems.append(f"{where}: properties must be a list of fields")
        elif not node["properties"]:
            problems.append(
                f"{where}: properties: [] declares no fields; omit properties for a free-form object"
            )
        else:
            check_fields(node["properties"], f"{where}.properties", problems)
    elif "properties" in node:
        problems.append(f"{where}: properties is only valid for object")
    if "array" in kinds:
        if "items" not in node:
            problems.append(f"{where}: array must declare items")
        else:
            check_schema(node["items"], f"{where}.items", problems, is_field=False)
    elif "items" in node:
        problems.append(f"{where}: items is only valid for array")
    if "enum" in node:
        if "string" not in kinds:
            problems.append(f"{where}: enum is only valid for string")
        elif not isinstance(node["enum"], list) or not node["enum"]:
            problems.append(f"{where}: enum must be a non-empty list")
    for key in ("minimum", "maximum"):
        if key in node:
            if not ({"integer", "number"} & set(kinds)):
                problems.append(f"{where}: {key} is only valid for integer or number")
            elif isinstance(node[key], bool) or not isinstance(node[key], (int, float)):
                problems.append(f"{where}: {key} must be a number")


def check_fields(nodes: Any, where: str, problems: List[str]) -> None:
    if not isinstance(nodes, list):
        problems.append(f"{where}: expected a list of fields")
        return
    for index, node in enumerate(nodes):
        if not isinstance(node, dict) or not isinstance(node.get("name"), str):
            problems.append(f"{where}[{index}]: every field needs a string name")
            continue
        check_schema(node, f"{where}.{node['name']}", problems, is_field=True)
        if "optional" in node and not isinstance(node["optional"], bool):
            problems.append(f"{where}.{node['name']}: optional must be true or false")
        if "default" in node and not node.get("optional"):
            problems.append(f"{where}.{node['name']}: default requires optional: true")


def check_document(path: Path, rel: str, is_event: bool) -> List[str]:
    problems: List[str] = []
    try:
        data = read_yaml(path)
    except ContractError as exc:
        # Report the unreadable document itself instead of aborting the check.
        return [f"{rel}: {exc}"]
    if not isinstance(data, dict):
        return [f"{rel}: expected a mapping"]
    allowed = EVENT_KEYS if is_event else METHOD_KEYS
    for key in data:
        if key not in allowed:
            problems.append(f"{rel}: unknown top-level key {key!r}")
    if "parameters" in data:
        check_fields(data["parameters"], f"{rel}:parameters", problems)
    if "returns" in data:
        check_fields(data["returns"], f"{rel}:returns", problems)
    if "returnsRoot" in data:
        returns = data.get("returns")
        if data["returnsRoot"] is not True:
            problems.append(f"{rel}: returnsRoot must be true when present")
        elif not (
            isinstance(returns, list)
            and len(returns) == 1
            and isinstance(returns[0], dict)
            and returns[0].get("name") == "result"
        ):
            problems.append(f"{rel}: returnsRoot requires returns to be the single field `result`")
    if "events" in data:
        events = data["events"]
        if not isinstance(events, list) or not all(
            isinstance(e, str) and e.count(".") == 1 for e in events
        ):
            problems.append(f"{rel}: events must be a list of 'Domain.event' names")
    if "route" in data and data["route"] not in ("native", "engine"):
        problems.append(f"{rel}: route must be native or engine")
    examples = data.get("examples")
    if examples is not None:
        if not isinstance(examples, list):
            problems.append(f"{rel}: examples must be a list")
        else:
            for index, example in enumerate(examples):
                if not isinstance(example, dict):
                    problems.append(f"{rel}:examples[{index}]: expected a mapping")
                    continue
                for key in example:
                    if key not in ("title", "request", "response", "description"):
                        problems.append(f"{rel}:examples[{index}]: unknown key {key!r}")
    return problems


def check_yaml_format(paths: Paths) -> List[Finding]:
    problems: List[str] = []
    for doc in sorted(paths.custom_docs_dir.glob("*/methods/*.yaml")):
        problems.extend(check_document(doc, paths.relative(doc), is_event=False))
    for doc in sorted(paths.custom_docs_dir.glob("*/events/*.yaml")):
        problems.extend(check_document(doc, paths.relative(doc), is_event=True))
    for doc in sorted(paths.custom_docs_dir.glob("*/*")):
        if doc.is_dir() and doc.name not in ("methods", "events"):
            problems.append(f"{paths.relative(doc)}: only methods/ and events/ are supported")
    return [Finding("error", problem) for problem in problems]
