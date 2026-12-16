# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

"""Check the CDP manifest and method documentation coverage."""

from __future__ import annotations

import difflib
from dataclasses import dataclass
from typing import List

from load_cdp_contract import Manifest, Paths, yaml_docs


@dataclass
class Finding:
    severity: str  # 'error' or 'warning'
    message: str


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
