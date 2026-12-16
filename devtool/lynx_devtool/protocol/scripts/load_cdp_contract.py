# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

"""Load the CDP method inventory and the upstream command index."""

from __future__ import annotations

import json
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional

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

    def domain(self, name: str) -> Optional[ManifestDomain]:
        for domain in self.domains:
            if domain.name == name:
                return domain
        return None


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
        for entry in domains:
            name = entry.get("domain")
            if not isinstance(name, str):
                continue
            self.domains[name] = entry
            for command in entry.get("commands", []) or []:
                self.commands[f"{name}.{command['name']}"] = command

    def method_names(self) -> Dict[str, set]:
        result: Dict[str, set] = {name: set() for name in self.domains}
        for full_name in self.commands:
            domain, method = full_name.split(".", 1)
            result[domain].add(method)
        return result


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
