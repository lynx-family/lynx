#!/usr/bin/env python3
# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

import dataclasses
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import load_cdp_contract as model  # noqa: E402
import update_cdp_metadata as metadata  # noqa: E402
from load_cdp_contract import Paths, load_yaml_module  # noqa: E402


class ContractToolTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.paths = Paths.from_protocol_dir(
            Path(temp.name) / "devtool/lynx_devtool/protocol")
        self.paths.upstream_schema.parent.mkdir(parents=True)
        self.paths.upstream_schema.write_text(json.dumps({"domains": [{
            "domain": "Runtime",
            "types": [{"id": "Context", "type": "object", "properties": [
                {"name": "id", "type": "integer"}]}],
            "commands": [{"name": "enable", "parameters": [], "returns": []}],
            "events": [{"name": "created", "parameters": [
                {"name": "context", "$ref": "Context"}]}]
        }]}))
        self.write(self.paths.manifest, {"domains": [
            {"name": "Runtime", "route": "engine", "methods": [
                {"name": "enable", "origin": "standard"}]},
            {"name": "Sample", "route": "native", "methods": [
                {"name": "run", "origin": "lynx-extension"}]}]})
        self.method = self.paths.custom_docs_dir / "Sample/methods/run.yaml"
        self.write(self.method, {"parameters": [
            {"name": "count", "type": "integer", "optional": True,
             "default": 3, "minimum": 0, "maximum": 10}], "returns": []})

    def write(self, path, data):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(load_yaml_module().safe_dump(data))

    def scan_source(self, text):
        result = metadata.ScanResult()
        metadata._scan_registrations(metadata.tokenize(text), "sample_agent.cc", result)
        return result

    def test_scan_ignores_comments_and_strings(self):
        result = self.scan_source(
            '// functions_map_["Sample.ignored"] = &Agent::Ignored;\n'
            '/* functions_map_["Sample.alsoIgnored"] = &Agent::Ignored; */\n'
            'auto text = "functions_map_[\\"Sample.inString\\"] = x";\n'
            'functions_map_["Sample.run"] = &Agent::Run;\n')
        self.assertEqual(set(result.methods), {"Sample.run"})
        self.assertEqual(result.methods["Sample.run"][0].line, 4)

    def test_scan_counts_method_comparison(self):
        result = self.scan_source('if (method == "Sample.run") {}')
        self.assertEqual(set(result.methods), {"Sample.run"})

    def test_scan_skips_names_that_are_not_methods(self):
        result = self.scan_source('functions_map_["notAMethod"] = &Agent::Run;')
        self.assertFalse(result.methods)

    def test_mixed_domain_resolves_methods_independently_of_scope(self):
        result = metadata.ScanResult(primjs_methods=["Runtime.enable"], primjs_source="protocols.cc")
        result.methods["Runtime.local"] = [metadata.Site("runtime_agent.cc", 3)]
        methods, problems = metadata.inventory(result)
        self.assertFalse(problems)
        self.assertEqual([(m.method, m.route) for m in methods],
                         [("enable", "engine"), ("local", "native")])
        manifest = metadata.build_manifest_text(
            methods, {"Runtime": "global-and-instance"}, model.Upstream(self.paths.upstream_schema),
            model.Manifest(domains=[], raw={}), "4.2")
        self.paths.manifest.write_text(manifest)
        domain = model.load_manifest(self.paths.manifest).domain("Runtime")
        self.assertEqual(domain.scope, "global-and-instance")
        self.assertEqual([(m.name, m.route) for m in domain.methods],
                         [("enable", "engine"), ("local", "native")])

    def _patch_scan(self, manifest_text, inventory_problems):
        original_scan = metadata.scan
        original_expected = metadata.expected_manifest
        self.addCleanup(setattr, metadata, "scan", original_scan)
        self.addCleanup(setattr, metadata, "expected_manifest", original_expected)
        metadata.scan = lambda paths: metadata.ScanResult()
        metadata.expected_manifest = lambda paths, result: (manifest_text, inventory_problems)

    def test_inventory_problems_are_errors(self):
        manifest_text = self.paths.manifest.read_text(encoding="utf-8")
        self._patch_scan(manifest_text, ["runtime_agent.cc:3: Sample.missing"])

        findings, _ = metadata.collect_findings(self.paths)
        self.assertTrue(
            any(f.severity == "error" and "Sample.missing" in f.message for f in findings))

    def test_stale_manifest_and_missing_doc_are_errors(self):
        manifest_text = self.paths.manifest.read_text(encoding="utf-8")

        # The code implies a different manifest than the checked-in one.
        self._patch_scan(manifest_text + "\n", [])
        findings, stale = metadata.collect_findings(self.paths)
        self.assertTrue(stale)
        self.assertTrue(
            any(f.severity == "error" and "stale" in f.message for f in findings))

        # The code implies an extension method that has no YAML document.
        undocumented = load_yaml_module().safe_dump({"domains": [
            {"name": "Extra", "route": "native", "methods": [
                {"name": "ping", "origin": "lynx-extension"}]}]})
        self._patch_scan(undocumented, [])
        findings, _ = metadata.collect_findings(self.paths)
        self.assertTrue(any(
            f.severity == "error" and "missing custom CDP doc" in f.message
            for f in findings))


class ManifestSinceTest(unittest.TestCase):
    """`since` cannot be derived from code, so a rewrite must preserve it."""

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        (root / "protocol.json").write_text(json.dumps({"domains": [
            {"domain": "DOM", "commands": [{"name": "getDocument"}]},
            {"domain": "Runtime", "commands": [{"name": "enable"}]},
        ]}))
        self.upstream = model.Upstream(root / "protocol.json")
        self.manifest = root / "cdp_manifest.generated.yaml"
        self.methods = [
            metadata.InventoryMethod("Component", "uselessUpdate", "component.cc", "native"),
            metadata.InventoryMethod("DOM", "getDocument", "dom.cc", "native"),
            metadata.InventoryMethod("DOM", "getDocumentWithBoxModel", "dom.cc", "native"),
            metadata.InventoryMethod("DOM", "newMethod", "dom.cc", "native"),
            metadata.InventoryMethod("Lynx", "getData", "lynx.cc", "native"),
            metadata.InventoryMethod("Runtime", "enable", "protocols.cc", "engine"),
        ]
        self.scopes = {
            "Component": "global-and-instance",
            "DOM": "instance",
            "Lynx": "instance",
            "Runtime": "instance",
        }

    def build(self, existing):
        return metadata.build_manifest_text(
            self.methods, self.scopes, self.upstream, existing, "4.2")

    def test_scan_current_lynx_version(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            config = Path(temp_dir) / "config.h"
            config.write_text(
                "#define LYNX_VERSION tasm::V_4_2  // need updated when release lynx\n",
                encoding="utf-8",
            )
            paths = dataclasses.replace(
                metadata.Paths.default(), lynx_config_source=config)

            self.assertEqual(metadata.scan_current_lynx_version(paths), "4.2")

    def test_build_manifest_text_preserves_since_and_adds_route(self):
        self.manifest.write_text(
            "domains:\n"
            "  - name: DOM\n    route: native\n    methods:\n"
            "      - name: getDocument\n        origin: standard\n        since: '3.8'\n"
            "      - name: getDocumentWithBoxModel\n        origin: lynx-extension\n"
            "        since: '3.2'\n"
            "  - name: Component\n    route: native\n    methods:\n"
            "      - name: uselessUpdate\n        origin: lynx-extension\n        since: '3.8'\n",
            encoding="utf-8",
        )

        text = self.build(model.load_manifest(self.manifest))

        self.assertIn(
            "\n  - name: Component\n    origin: lynx-extension\n"
            "    scope: global-and-instance\n    route: native\n",
            text,
        )
        self.assertIn(
            "\n  - name: DOM\n    origin: standard\n    scope: instance\n    route: native\n",
            text,
        )
        self.assertIn(
            "\n  - name: Runtime\n    origin: standard\n    scope: instance\n    route: engine\n",
            text,
        )
        self.assertIn(
            "\n      - name: getDocument\n        origin: standard\n"
            "        since: '3.8'\n        source: dom.cc\n",
            text,
        )
        self.assertIn(
            "\n      - name: getDocumentWithBoxModel\n        origin: lynx-extension\n"
            "        since: '3.2'\n        source: dom.cc\n",
            text,
        )
        self.assertIn(
            "\n      - name: newMethod\n        origin: lynx-extension\n"
            "        since: '4.2'\n        source: dom.cc\n",
            text,
        )

    def test_build_manifest_text_rejects_existing_entry_without_since(self):
        self.manifest.write_text(
            "domains:\n  - name: DOM\n    route: native\n    methods:\n"
            "      - name: getDocument\n        origin: standard\n",
            encoding="utf-8",
        )

        with self.assertRaisesRegex(
            model.ContractError,
            r"existing manifest entry DOM\.getDocument is missing mandatory `since`",
        ):
            self.build(model.load_manifest(self.manifest))


if __name__ == "__main__":
    unittest.main()
