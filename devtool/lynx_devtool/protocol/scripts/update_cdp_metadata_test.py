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

import check_cdp_contract as checks  # noqa: E402
import generate_cdp_protocol as generator  # noqa: E402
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

    def contract(self):
        return model.build_contract(self.paths)

    def scan_source(self, text):
        result = metadata.ScanResult()
        metadata._scan_registrations(metadata.tokenize(text), "sample_agent.cc", result)
        return result

    def test_private_table_is_sorted_and_reproducible(self):
        output = self.paths.manifest.parent / "out"
        self.assertEqual(0, generator.generate(output, self.paths))
        table = output / "cdp_contract_data.inc"
        content = table.read_text()
        self.assertLess(content.index('"Runtime.enable"'), content.index('"Sample.run"'))
        self.assertIn('"Runtime.created"', content)
        self.assertIn('{"count", &kSchema', content)
        self.assertEqual(content, generator.emit_cpp(self.contract()))
        self.assertEqual([table], list(output.iterdir()))

    def test_generation_tracks_added_and_removed_documents(self):
        before = generator.generation_inputs(self.paths)
        self.assertIn(self.method.parent, before)
        self.assertIn(self.method, before)
        new_doc = self.method.with_name("extra.yaml")
        self.write(new_doc, {"returns": []})
        self.assertIn(new_doc, generator.generation_inputs(self.paths))
        new_doc.unlink()
        self.assertEqual(before, generator.generation_inputs(self.paths))

    def test_merge_includes_engine_events_and_optional_view_id(self):
        event = self.contract().events["Runtime.created"]
        self.assertEqual(event.route, "engine")
        fields = {field.name: field for field in event.params.properties}
        self.assertEqual(fields["context"].schema.ref, "Runtime.Context")
        self.assertTrue(fields["viewId"].optional)

    def test_event_yaml_imports_domain_without_methods(self):
        self.write(self.paths.manifest, {"domains": []})
        self.write(self.paths.custom_docs_dir / "Runtime/events/created.yaml",
                   {"route": "engine"})
        contract = self.contract()
        self.assertIn("Runtime.created", contract.events)
        for event in contract.events.values():
            self.assertIn(event.domain, contract.domains)
        self.assertEqual(contract.domains["Runtime"].methods, [])

    def test_native_defaults_and_bounds(self):
        params = self.contract().methods["Sample.run"].params
        self.assertIsNone(model.validate(params, {}))
        self.assertIsNone(model.validate(params, {"count": 3}))
        self.assertIn("maximum", model.validate(params, {"count": 11}))
        self.assertIn("integer", model.validate(params, {"count": True}))

    def test_numbers_reject_non_finite_values(self):
        schema = model.Schema(("number",))
        for value in (float("inf"), float("-inf"), float("nan")):
            with self.subTest(value=value):
                self.assertIn("finite", model.validate(schema, value))
        self.assertIsNone(model.validate(schema, 1.5))
        self.assertIsNone(model.validate(model.Schema(("integer",)), 1.0))

    def test_number_schema_accepts_integers_not_booleans(self):
        schema = model.Schema(("number",))
        self.assertTrue(schema.accepts("integer"))
        self.assertFalse(schema.accepts("boolean"))
        self.assertIsNone(model.validate(schema, 2))
        self.assertIn("expected number", model.validate(schema, True))

    def test_required_any_accepts_null_but_not_missing(self):
        schema = model.object_schema([model.Field("value", model.Schema(("any",)))])
        self.assertIsNone(model.validate(schema, {"value": None}))
        self.assertIn("missing", model.validate(schema, {}))

    def test_optional_null_is_absent(self):
        schema = model.object_schema([model.Field("value", model.Schema(("string",)), optional=True)])
        self.assertIsNone(model.validate(schema, {"value": None}))

    def test_explicit_root_result_does_not_wrap_platform_object(self):
        self.write(self.method, {"returnsRoot": True, "returns": [
            {"name": "result", "type": "object", "properties": []}]})
        contract = self.contract()
        method = contract.methods["Sample.run"]
        self.assertIsNone(model.validate(method.returns, {"value": "enabled"}))
        self.assertFalse(checks.check_non_object_results(contract))

    def test_unknown_ref_is_reported(self):
        self.write(self.method, {"parameters": [{"name": "value", "ref": "Runtime.Missing"}]})
        self.assertIn("unknown upstream type", checks.check_contract(self.contract())[0].message)

    def test_duplicate_fields_are_rejected(self):
        self.write(self.method, {"parameters": [{"name": "value", "type": "string"}] * 2})
        self.assertTrue(any("duplicate field" in f.message for f in checks.check_contract(self.contract())))

    def test_invalid_default_is_rejected(self):
        self.write(self.method, {"parameters": [{"name": "value", "type": "integer", "optional": True, "default": "bad"}]})
        self.assertTrue(checks.check_contract(self.contract()))

    def test_error_example_can_demonstrate_invalid_params(self):
        self.write(self.method, {"parameters": [{"name": "value", "type": "string"}],
            "examples": [{"request": {"method": "Sample.run", "params": {}},
                          "response": {"error": {"code": -32602, "message": "missing value"}}}]})
        self.assertFalse(checks.check_examples(self.contract(), self.paths))

    def test_success_example_with_invalid_params_fails(self):
        self.write(self.method, {"parameters": [{"name": "value", "type": "string"}],
            "examples": [{"request": {"method": "Sample.run", "params": {}},
                          "response": {"result": {}}}]})
        self.assertTrue(checks.check_examples(self.contract(), self.paths))

    def test_incomplete_container_is_rejected(self):
        self.write(self.method, {"parameters": [{"name": "value", "type": "array"}]})
        self.assertTrue(checks.check_yaml_format(self.paths))

    def test_free_form_object_accepts_any_object_and_empty_properties_rejected(self):
        self.write(self.method, {"parameters": [{"name": "data", "type": "object"}]})
        self.assertFalse(checks.check_yaml_format(self.paths))
        params = self.contract().methods["Sample.run"].params
        self.assertIsNone(model.validate(params, {"data": {"any": 1}}))
        self.assertIn("object", model.validate(params, {"data": [1]}))

        self.write(self.method, {"parameters": [
            {"name": "data", "type": "object", "properties": []}]})
        problems = checks.check_yaml_format(self.paths)
        self.assertTrue(any("omit properties" in f.message for f in problems))

    def test_duplicate_yaml_key_is_rejected(self):
        self.method.write_text("parameters: []\nexamples: []\nexamples: []\n")
        self.assertTrue(any(
            "duplicate key 'examples'" in f.message
            for f in checks.check_yaml_format(self.paths)))
        contract = self.contract()
        self.assertTrue(any(
            "duplicate key 'examples'" in message for _, message in contract.problems))
        self.assertNotIn("Sample.run", contract.methods)

    def test_missing_doc_is_reported_by_m2_only(self):
        self.method.unlink()
        manifest = model.load_manifest(self.paths.manifest)
        findings = checks.check_docs(self.paths, manifest)
        self.assertEqual(len(findings), 1)
        self.assertIn("missing custom CDP doc", findings[0].message)
        self.assertFalse(checks.check_contract(self.contract()))

    def test_broken_doc_is_not_reported_as_orphan(self):
        self.write(self.method, {"parameters": [{"name": "value", "type": "unknown"}]})
        manifest = model.load_manifest(self.paths.manifest)
        self.assertFalse(checks.check_docs(self.paths, manifest))
        self.assertTrue(checks.check_contract(self.contract()))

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

    def test_mixed_domain_resolves_methods_independently_of_scope_and_events(self):
        result = metadata.ScanResult(primjs_methods=["Runtime.enable"], primjs_source="protocols.cc")
        result.methods["Runtime.local"] = [metadata.Site("runtime_agent.cc", 3)]
        methods = metadata.inventory(result)
        self.assertEqual([(m.method, m.route) for m in methods],
                         [("enable", "engine"), ("local", "native")])
        manifest = metadata.build_manifest_text(
            methods, {"Runtime": "global-and-instance"}, model.Upstream(self.paths.upstream_schema),
            model.Manifest(domains=[], raw={}), "4.2")
        self.paths.manifest.write_text(manifest)
        self.write(self.paths.custom_docs_dir / "Runtime/methods/local.yaml", {"parameters": []})
        contract = self.contract()
        self.assertEqual(contract.methods["Runtime.local"].route, "native")
        self.assertEqual(contract.methods["Runtime.enable"].route, "engine")
        self.assertEqual(contract.events["Runtime.created"].route, "engine")
        self.assertEqual(contract.domains["Runtime"].scope, "global-and-instance")

    def _patch_scan(self, manifest_text):
        original_scan = metadata.scan
        original_expected = metadata.expected_manifest
        self.addCleanup(setattr, metadata, "scan", original_scan)
        self.addCleanup(setattr, metadata, "expected_manifest", original_expected)
        metadata.scan = lambda paths: metadata.ScanResult()
        metadata.expected_manifest = lambda paths, result: manifest_text

    def test_invalid_doc_format_is_an_error(self):
        self.write(self.method, {"parameters": [{"name": "ids", "type": "array"}], "returns": []})
        self._patch_scan(self.paths.manifest.read_text(encoding="utf-8"))

        findings, stale = metadata.collect_findings(self.paths)
        self.assertFalse(stale)
        self.assertTrue(
            any(f.severity == "error" and "items" in f.message for f in findings))

    def test_stale_manifest_and_missing_doc_are_errors(self):
        manifest_text = self.paths.manifest.read_text(encoding="utf-8")

        # The code implies a different manifest than the checked-in one.
        self._patch_scan(manifest_text + "\n")
        findings, stale = metadata.collect_findings(self.paths)
        self.assertTrue(stale)
        self.assertTrue(
            any(f.severity == "error" and "stale" in f.message for f in findings))

        # The code implies an extension method that has no YAML document.
        undocumented = load_yaml_module().safe_dump({"domains": [
            {"name": "Extra", "route": "native", "methods": [
                {"name": "ping", "origin": "lynx-extension"}]}]})
        self._patch_scan(undocumented)
        findings, _ = metadata.collect_findings(self.paths)
        self.assertTrue(any(
            f.severity == "error" and "missing custom CDP doc" in f.message
            for f in findings))

    def test_stale_manifest_and_malformed_field_are_both_reported(self):
        manifest_text = self.paths.manifest.read_text(encoding="utf-8")
        self._patch_scan(manifest_text + "\n")
        self.write(self.method, {"parameters": [
            {"name": "count", "type": "integer", "maximum": "ten"}], "returns": []})

        findings, stale = metadata.collect_findings(self.paths)
        self.assertTrue(stale)
        self.assertTrue(any(
            f.severity == "error" and "stale" in f.message for f in findings))
        self.assertTrue(any(
            f.severity == "error" and "Sample/methods/run.yaml" in f.message
            and "maximum must be a number" in f.message for f in findings))

    def test_unreadable_doc_does_not_abort_the_check(self):
        manifest_text = self.paths.manifest.read_text(encoding="utf-8")
        self._patch_scan(manifest_text + "\n")
        self.method.write_text("parameters: [\n  name: count\n", encoding="utf-8")

        findings, stale = metadata.collect_findings(self.paths)
        self.assertTrue(stale)
        self.assertTrue(any(
            f.severity == "error" and "stale" in f.message for f in findings))
        self.assertTrue(any(
            f.severity == "error" and "Sample/methods/run.yaml" in f.message
            and "invalid YAML" in f.message for f in findings))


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
