# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

"""Loads the effective CDP contract of Lynx DevTool.

The contract is merged from three inputs under devtool/lynx_devtool/protocol/:

- cdp_manifest.generated.yaml: the method inventory, maintained by the tool.
- custom_cdp_docs/: Lynx extensions and Lynx deviations from upstream.
- cdp_upstream/protocol.json: the vendored standard protocol.

No source code is read here.

Merge rules:
1. Extension methods and events are defined by YAML only.
2. Standard methods and events come from protocol.json. When a YAML document
   of the same name exists, its `parameters` or `returns` replace the upstream
   ones as a whole. That is how a Lynx deviation is recorded; `notes` say why.
3. The events of a domain are all upstream events of the manifest's domains
   plus every YAML document under custom_cdp_docs/<Domain>/events/. A YAML
   document for a standard event of a domain without methods (Target, for
   example) brings that upstream event into the contract.
4. YAML fields may reference upstream types with `ref: Domain.Type`.
5. Every event of an engine-routed domain gets the optional `viewId: integer`
   param that Lynx adds when it rewrites engine output.

`validate` checks a JSON value against a schema with the same semantics as the
runtime schema checker.
"""

from __future__ import annotations

import json
import math
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

PROTOCOL_DIR = Path(__file__).resolve().parents[1]

# Paths and YAML loading


class ContractError(Exception):
    """An input problem that prevents the tool from producing a result."""


@dataclass(frozen=True)
class Paths:
    source_root: Path
    upstream_schema: Path
    manifest: Path
    custom_docs_dir: Path
    domain_agent_dir: Path
    registration_source: Path
    primjs_protocols_source: Path
    lynx_config_source: Path

    @staticmethod
    def from_protocol_dir(protocol_dir: Path) -> "Paths":
        protocol_dir = protocol_dir.resolve()
        lynx_devtool_dir = protocol_dir.parent
        source_root = lynx_devtool_dir.parent.parent
        return Paths(
            source_root=source_root,
            upstream_schema=protocol_dir / "cdp_upstream" / "protocol.json",
            manifest=protocol_dir / "cdp_manifest.generated.yaml",
            custom_docs_dir=protocol_dir / "custom_cdp_docs",
            domain_agent_dir=lynx_devtool_dir / "agent" / "domain_agent",
            registration_source=lynx_devtool_dir / "lynx_devtool_ng.cc",
            primjs_protocols_source=source_root
            / "third_party"
            / "quickjs"
            / "src"
            / "src"
            / "inspector"
            / "protocols.cc",
            lynx_config_source=source_root / "core" / "renderer" / "tasm" / "config.h",
        )

    @staticmethod
    def default() -> "Paths":
        return Paths.from_protocol_dir(PROTOCOL_DIR)

    def relative(self, path: Path) -> str:
        # Try the path as given first: resolving it would follow a symlinked
        # dependency directory out of the source tree.
        for candidate in (path, path.resolve()):
            try:
                return candidate.relative_to(self.source_root).as_posix()
            except ValueError:
                pass
        return path.as_posix()


_yaml_module = None


def load_yaml_module():
    """Return PyYAML, preferring the copy vendored in third_party/py_deps."""

    global _yaml_module
    if _yaml_module is not None:
        return _yaml_module
    py_deps = Paths.default().source_root / "third_party" / "py_deps"
    if py_deps.is_dir() and str(py_deps) not in sys.path:
        sys.path.insert(0, str(py_deps))
    try:
        import yaml  # type: ignore
    except ImportError as exc:  # pragma: no cover - environment problem
        raise ContractError(
            f"PyYAML is required; expected it under {py_deps}"
        ) from exc
    _yaml_module = yaml
    return yaml


_UNIQUE_KEY_LOADER = None


def _unique_key_loader(yaml):
    """Return a SafeLoader that rejects duplicate mapping keys.

    PyYAML keeps the last value of a repeated key silently, which would drop
    part of a document, such as a second examples list.
    """
    global _UNIQUE_KEY_LOADER
    if _UNIQUE_KEY_LOADER is None:

        class UniqueKeyLoader(yaml.SafeLoader):
            pass

        def construct_mapping(loader, node, deep=False):
            seen = set()
            for key_node, _ in node.value:
                key = loader.construct_object(key_node, deep=deep)
                if key in seen:
                    raise yaml.constructor.ConstructorError(
                        "while constructing a mapping",
                        node.start_mark,
                        f"found duplicate key {key!r}",
                        key_node.start_mark,
                    )
                seen.add(key)
            return loader.construct_mapping(node, deep=deep)

        UniqueKeyLoader.add_constructor(
            yaml.resolver.BaseResolver.DEFAULT_MAPPING_TAG, construct_mapping
        )
        _UNIQUE_KEY_LOADER = UniqueKeyLoader
    return _UNIQUE_KEY_LOADER


def read_yaml(path: Path):
    yaml = load_yaml_module()
    try:
        return yaml.load(path.read_text(encoding="utf-8"), Loader=_unique_key_loader(yaml))
    except yaml.YAMLError as exc:
        raise ContractError(f"invalid YAML in {path}: {exc}") from exc


# Contract


SCALAR_TYPES = ("null", "boolean", "integer", "number", "string")
ALL_TYPES = SCALAR_TYPES + ("object", "array", "any")


class _NoDefault:
    def __repr__(self) -> str:
        return "NO_DEFAULT"


NO_DEFAULT = _NoDefault()


@dataclass(eq=False)
class Schema:
    types: Tuple[str, ...]
    # Object properties. None means the object structure is not declared.
    properties: Optional[List["Field"]] = None
    items: Optional["Schema"] = None
    enum: Optional[List[str]] = None
    minimum: Optional[float] = None
    maximum: Optional[float] = None
    # 'Domain.Type' for named upstream types.
    ref: Optional[str] = None
    description: str = ""

    @property
    def is_any(self) -> bool:
        return "any" in self.types

    def accepts(self, kind: str) -> bool:
        """Whether a value of `kind` can satisfy the type list."""
        if self.is_any or kind in self.types:
            return True
        # JSON integers are valid numbers.
        return kind == "integer" and "number" in self.types


@dataclass(eq=False)
class Field:
    name: str
    schema: Schema
    optional: bool = False
    default: Any = NO_DEFAULT
    description: str = ""

    @property
    def presence(self) -> str:
        if self.default is not NO_DEFAULT:
            return "defaulted"
        return "optional" if self.optional else "required"


def object_schema(fields: List[Field], description: str = "") -> Schema:
    return Schema(types=("object",), properties=list(fields), description=description)


EMPTY_OBJECT = object_schema([])


@dataclass
class Domain:
    name: str
    origin: str
    scope: str
    route: str
    methods: List[str] = field(default_factory=list)


@dataclass
class Method:
    name: str
    domain: str
    origin: str
    route: str
    params: Schema
    returns: Schema
    in_manifest: bool
    doc: Optional[Path] = None
    examples: List[dict] = field(default_factory=list)
    event_names: List[str] = field(default_factory=list)
    # True when the result is not an object (the YAML `name: result` form).
    root_result: bool = False


@dataclass
class Event:
    name: str
    domain: str
    origin: str
    route: str
    params: Schema
    doc: Optional[Path] = None
    examples: List[dict] = field(default_factory=list)


@dataclass
class ManifestMethod:
    name: str
    origin: str
    since: str
    source: str
    route: str


@dataclass
class ManifestDomain:
    name: str
    origin: str
    scope: str
    route: str
    methods: List[ManifestMethod]


@dataclass
class Manifest:
    domains: List[ManifestDomain]
    raw: dict


@dataclass
class Contract:
    domains: Dict[str, Domain]
    methods: Dict[str, Method]
    events: Dict[str, Event]
    # Problems found while merging. Each is (path, message).
    problems: List[Tuple[str, str]] = field(default_factory=list)

# Upstream


class Upstream:
    """The vendored protocol.json, indexed by name."""

    def __init__(self, schema_path: Path):
        if not schema_path.exists():
            raise ContractError(f"missing vendored CDP schema: {schema_path}")
        try:
            data = json.loads(schema_path.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            raise ContractError(f"invalid JSON in {schema_path}: {exc}") from exc
        domains = data.get("domains")
        if not isinstance(domains, list):
            raise ContractError(f"{schema_path} must contain a top-level domains array")
        self.domains: Dict[str, dict] = {}
        self.commands: Dict[str, dict] = {}
        self.events: Dict[str, dict] = {}
        self.type_defs: Dict[str, Tuple[str, dict]] = {}
        for entry in domains:
            name = entry.get("domain")
            if not isinstance(name, str):
                continue
            self.domains[name] = entry
            for command in entry.get("commands", []) or []:
                self.commands[f"{name}.{command['name']}"] = command
            for event in entry.get("events", []) or []:
                self.events[f"{name}.{event['name']}"] = event
            for type_def in entry.get("types", []) or []:
                self.type_defs[f"{name}.{type_def['id']}"] = (name, type_def)
        self.types: Dict[str, Schema] = {}

    def method_names(self) -> Dict[str, set]:
        result: Dict[str, set] = {name: set() for name in self.domains}
        for full_name in self.commands:
            domain, method = full_name.split(".", 1)
            result[domain].add(method)
        return result

    def named_type(self, ref: str, domain: str) -> Schema:
        qualified = ref if "." in ref else f"{domain}.{ref}"
        cached = self.types.get(qualified)
        if cached is not None:
            return cached
        if qualified not in self.type_defs:
            raise ContractError(f"unknown upstream type {qualified}")
        type_domain, type_def = self.type_defs[qualified]
        # Register before converting so recursive types resolve to this object.
        schema = Schema(types=("any",), ref=qualified)
        self.types[qualified] = schema
        converted = self._convert(type_def, type_domain)
        schema.types = converted.types
        schema.properties = converted.properties
        schema.items = converted.items
        schema.enum = converted.enum
        # The native DOM and CSS executors read these values as signed ints.
        # Apply the same bounds to every reference, including nested edits.
        if qualified in ("DOM.NodeId", "DOM.BackendNodeId"):
            schema.minimum, schema.maximum = -(2**31), 2**31 - 1
        if qualified == "CSS.SourceRange":
            for coord in schema.properties or []:
                if coord.schema.types == ("integer",):
                    coord.schema.minimum, coord.schema.maximum = -(2**31), 2**31 - 1
        schema.description = type_def.get("description", "")
        return schema

    def _convert(self, node: dict, domain: str) -> Schema:
        if "$ref" in node:
            return self.named_type(node["$ref"], domain)
        kind = node.get("type")
        if kind == "object":
            properties = node.get("properties")
            fields = None
            if properties is not None:
                fields = [self.field(p, domain) for p in properties]
            return Schema(types=("object",), properties=fields)
        if kind == "array":
            items = node.get("items")
            return Schema(
                types=("array",),
                items=self._convert(items, domain) if items else None,
            )
        if kind in ("string", "integer", "number", "boolean", "any"):
            return Schema(types=(kind,), enum=list(node["enum"]) if "enum" in node else None)
        raise ContractError(f"unsupported upstream type {kind!r} in domain {domain}")

    def field(self, node: dict, domain: str) -> Field:
        return Field(
            name=node["name"],
            schema=self._convert(node, domain),
            optional=bool(node.get("optional", False)),
            description=node.get("description", ""),
        )

    def fields(self, nodes: Optional[List[dict]], domain: str) -> List[Field]:
        return [self.field(node, domain) for node in nodes or []]

# YAML documents


def parse_type_list(value: Any) -> Tuple[str, ...]:
    if isinstance(value, list):
        kinds = [str(v) for v in value]
    elif isinstance(value, str):
        kinds = [part.strip() for part in value.split("|")]
    else:
        raise ContractError(f"type must be a string or a list, got {value!r}")
    for kind in kinds:
        if kind not in ALL_TYPES:
            raise ContractError(f"unknown type {kind!r}")
    return tuple(kinds)


class DocReader:
    """Convert YAML field descriptions into schemas."""

    def __init__(self, upstream: Upstream, paths: Paths):
        self.upstream = upstream
        self.paths = paths

    def schema(self, node: dict, where: str) -> Schema:
        if not isinstance(node, dict):
            raise ContractError(f"{where}: expected a mapping")
        if "ref" in node:
            ref = node["ref"]
            if not isinstance(ref, str) or "." not in ref:
                raise ContractError(f"{where}: ref must be 'Domain.Type'")
            try:
                return self.upstream.named_type(ref, ref.split(".", 1)[0])
            except ContractError as exc:
                raise ContractError(f"{where}: {exc}") from exc
        if "type" not in node:
            raise ContractError(f"{where}: missing type or ref")
        try:
            kinds = parse_type_list(node["type"])
        except ContractError as exc:
            raise ContractError(f"{where}: {exc}") from exc
        schema = Schema(types=kinds, description=str(node.get("description", "")))
        if "properties" in node:
            schema.properties = self.fields(node["properties"], where)
        if "items" in node:
            schema.items = self.schema(node["items"], where + ".items")
        if "enum" in node:
            schema.enum = [str(value) for value in node["enum"]]
        for key in ("minimum", "maximum"):
            if key in node:
                try:
                    setattr(schema, key, float(node[key]))
                except (TypeError, ValueError) as exc:
                    raise ContractError(f"{where}: {key} must be a number") from exc
        return schema

    def field(self, node: dict, where: str) -> Field:
        if not isinstance(node, dict) or "name" not in node:
            raise ContractError(f"{where}: every field needs a name")
        name = str(node["name"])
        return Field(
            name=name,
            schema=self.schema(node, f"{where}.{name}"),
            optional=bool(node.get("optional", False)),
            default=node["default"] if "default" in node else NO_DEFAULT,
            description=str(node.get("description", "")),
        )

    def fields(self, nodes: Any, where: str) -> List[Field]:
        if nodes is None:
            return []
        if not isinstance(nodes, list):
            raise ContractError(f"{where}: expected a list of fields")
        return [self.field(node, where) for node in nodes]


def yaml_docs(paths: Paths, kind: str) -> Dict[str, Path]:
    """Map 'Domain.name' to its document path, for kind 'methods' or 'events'."""

    result: Dict[str, Path] = {}
    if not paths.custom_docs_dir.exists():
        return result
    for doc in sorted(paths.custom_docs_dir.glob(f"*/{kind}/*.yaml")):
        result[f"{doc.parents[1].name}.{doc.stem}"] = doc
    return result

# Manifest


def load_manifest(path: Path) -> Manifest:
    if not path.exists():
        return Manifest(domains=[], raw={})
    data = read_yaml(path) or {}
    domains = []
    for entry in data.get("domains", []) or []:
        methods = [
            ManifestMethod(
                name=str(m["name"]),
                origin=str(m.get("origin", "")),
                since=str(m.get("since", "")),
                source=str(m.get("source", "")),
                route=str(m.get("route", entry.get("route", "native"))),
            )
            for m in entry.get("methods", []) or []
        ]
        if entry.get("route", "native") not in ("native", "engine") or any(
            m.route not in ("native", "engine") for m in methods
        ):
            raise ContractError(f"{path}: invalid route in {entry['name']}")
        domains.append(
            ManifestDomain(
                name=str(entry["name"]),
                origin=str(entry.get("origin", "")),
                scope=str(entry.get("scope", "")),
                route=str(entry.get("route", "native")),
                methods=methods,
            )
        )
    return Manifest(domains=domains, raw=data)

# Merge


VIEW_ID_DESCRIPTION = (
    "Lynx view the engine output belongs to. Added by Lynx when it rewrites "
    "engine output."
)


def _returns_schema(fields: List[Field], root: bool) -> Tuple[Schema, bool]:
    """Build the result schema for a returns list.

    A historical method whose result is not an object sets `returnsRoot: true`
    and describes the result as the single pseudo field `name: result`.
    """

    if root:
        if len(fields) != 1 or fields[0].name != "result":
            raise ContractError("returnsRoot requires a single field named result")
        return fields[0].schema, True
    return object_schema(fields), False


def build_contract(paths: Paths, manifest: Optional[Manifest] = None) -> Contract:
    upstream = Upstream(paths.upstream_schema)
    manifest = manifest if manifest is not None else load_manifest(paths.manifest)
    reader = DocReader(upstream, paths)
    method_docs = yaml_docs(paths, "methods")
    event_docs = yaml_docs(paths, "events")
    problems: List[Tuple[str, str]] = []

    domains: Dict[str, Domain] = {}
    for entry in manifest.domains:
        domains[entry.name] = Domain(
            name=entry.name,
            origin=entry.origin,
            scope=entry.scope,
            route=entry.route,
            methods=[f"{entry.name}.{m.name}" for m in entry.methods],
        )

    def load_doc(doc: Path) -> dict:
        data = read_yaml(doc)
        if not isinstance(data, dict):
            raise ContractError(f"{paths.relative(doc)}: expected a mapping")
        return data

    methods: Dict[str, Method] = {}
    for entry in manifest.domains:
        for item in entry.methods:
            full_name = f"{entry.name}.{item.name}"
            doc = method_docs.get(full_name)
            rel = paths.relative(doc) if doc else ""
            command = upstream.commands.get(full_name)
            if command is None and doc is None:
                # A Lynx extension without YAML is reported by check_docs.
                if item.origin != "lynx-extension":
                    problems.append(
                        (paths.relative(paths.manifest), f"{full_name} has neither upstream definition nor YAML")
                    )
                continue
            try:
                # A document that cannot be read is reported with its path, and
                # only this entry is skipped.
                data = load_doc(doc) if doc else {}
                if doc is not None and "parameters" in data:
                    params = object_schema(reader.fields(data["parameters"], f"{rel}:parameters"))
                elif command is not None:
                    params = object_schema(upstream.fields(command.get("parameters"), entry.name))
                else:
                    params = object_schema([])
                if entry.name == "DOM":
                    # Inline DOM parameters such as depth and search indexes
                    # are read with JsonCpp asInt(). Preserve tighter bounds.
                    for param in params.properties or []:
                        field = param.schema
                        if field.types == ("integer",) and not field.ref:
                            if field.minimum is None:
                                field.minimum = -(2**31)
                            if field.maximum is None:
                                field.maximum = 2**31 - 1
                if doc is not None and "returns" in data:
                    returns, root_result = _returns_schema(
                        reader.fields(data["returns"], f"{rel}:returns"),
                        bool(data.get("returnsRoot", False)),
                    )
                elif command is not None:
                    returns = object_schema(upstream.fields(command.get("returns"), entry.name))
                    root_result = False
                else:
                    returns, root_result = object_schema([]), False
            except ContractError as exc:
                problems.append((rel or full_name, str(exc)))
                continue
            methods[full_name] = Method(
                name=full_name,
                domain=entry.name,
                origin=item.origin,
                route=item.route,
                params=params,
                returns=returns,
                in_manifest=True,
                doc=doc,
                examples=list(data.get("examples") or []),
                event_names=[str(e) for e in data.get("events") or []],
                root_result=root_result,
            )

    events: Dict[str, Event] = {}

    def add_event(full_name: str, route: str) -> None:
        doc = event_docs.get(full_name)
        rel = paths.relative(doc) if doc else ""
        upstream_event = upstream.events.get(full_name)
        origin = "standard" if upstream_event is not None else "lynx-extension"
        if upstream_event is None and doc is None:
            return
        try:
            data = load_doc(doc) if doc else {}
            route = str(data.get("route", route))
            if doc is not None and "parameters" in data:
                params = object_schema(reader.fields(data["parameters"], f"{rel}:parameters"))
            elif upstream_event is not None:
                domain = full_name.split(".", 1)[0]
                params = object_schema(upstream.fields(upstream_event.get("parameters"), domain))
            else:
                params = object_schema([])
        except ContractError as exc:
            problems.append((rel or full_name, str(exc)))
            return
        if route == "engine" and not any(f.name == "viewId" for f in params.properties or []):
            params = object_schema(
                list(params.properties or [])
                + [
                    Field(
                        name="viewId",
                        schema=Schema(types=("integer",)),
                        optional=True,
                        description=VIEW_ID_DESCRIPTION,
                    )
                ]
            )
        domain_name = full_name.split(".", 1)[0]
        domain = domains.get(domain_name)
        if domain is None:
            # A domain can consist of events only. Register it so that every
            # event can be looked up through contract.domains.
            domains[domain_name] = Domain(
                name=domain_name, origin=origin, scope="", route=route
            )
        elif origin == "standard":
            domain.origin = origin
        events[full_name] = Event(
            name=full_name,
            domain=domain_name,
            origin=origin,
            route=route,
            params=params,
            doc=doc,
            examples=list(data.get("examples") or []),
        )

    for entry in manifest.domains:
        for full_name in upstream.events:
            if full_name.split(".", 1)[0] == entry.name:
                add_event(full_name, entry.route)
    for full_name in event_docs:
        if full_name in events:
            continue
        domain = domains.get(full_name.split(".", 1)[0])
        add_event(full_name, domain.route if domain else "native")

    return Contract(
        domains=domains,
        methods=methods,
        events=events,
        problems=problems,
    )


# Validation


def kind_of(value: Any) -> str:
    if value is None:
        return "null"
    if isinstance(value, bool):
        return "boolean"
    if isinstance(value, int):
        return "integer"
    if isinstance(value, float):
        return "integer" if math.isfinite(value) and value.is_integer() else "number"
    if isinstance(value, str):
        return "string"
    if isinstance(value, list):
        return "array"
    if isinstance(value, dict):
        return "object"
    return type(value).__name__


def _join(path: str, name: str) -> str:
    return f"{path}.{name}" if path else name


def validate(schema: Schema, value: Any, path: str = "value") -> Optional[str]:
    """Return None when `value` matches, otherwise a description."""

    if schema.is_any:
        return None
    kind = kind_of(value)
    if not schema.accepts(kind):
        expected = " or ".join(schema.types)
        return f"{path}: expected {expected}, got {kind}"
    if kind in ("integer", "number"):
        if isinstance(value, float) and not math.isfinite(value):
            return f"{path}: expected a finite number"
        if schema.minimum is not None and value < schema.minimum:
            return f"{path}: value {value} is less than minimum {schema.minimum:g}"
        if schema.maximum is not None and value > schema.maximum:
            return f"{path}: value {value} is greater than maximum {schema.maximum:g}"
        return None
    if kind == "string":
        if schema.enum is not None and value not in schema.enum:
            return f"{path}: value '{value}' is not one of: {', '.join(schema.enum)}"
        return None
    if kind == "array":
        if schema.items is None:
            return None
        for index, item in enumerate(value):
            error = validate(schema.items, item, f"{path}[{index}]")
            if error:
                return error
        return None
    if kind == "object":
        for field in schema.properties or []:
            nullable = field.schema.is_any or "null" in field.schema.types
            member = value.get(field.name, _MISSING)
            if member is _MISSING or (member is None and not nullable):
                if field.presence == "required":
                    what = "missing" if member is _MISSING else "null"
                    return f"{_join(path, field.name)}: required field is {what}"
                continue
            error = validate(field.schema, member, _join(path, field.name))
            if error:
                return error
    return None


_MISSING = object()
