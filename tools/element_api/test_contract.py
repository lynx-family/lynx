# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

"""Fault injection for the Fiber contract. All mutations stay in memory."""

import copy
import tempfile
import unittest
from pathlib import Path

import contract
import generate
import verify


class ContractTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.groups = contract.load()
        cls.guards = verify.verify(cls.groups)

    def test_generated_outputs(self):
        generate.main("check")

    def test_all_historical_globals(self):
        names = list(self.groups)[:156]
        self.assertEqual(len(names), 156)
        self.assertEqual(sum(len(self.groups[n]) for n in names), 160)
        attrs = [self.groups[n][0].extended_attributes for n in names]
        self.assertEqual(sum(a["Runtime"] == "lepus,lepusng" for a in attrs), 150)
        self.assertEqual(sum(a["Exposure"] == "TypeScript" for a in attrs), 117)
        self.assertEqual(names[22], "__GetParent")
        self.assertEqual(names[138], "__MoveElements")

    def test_overloads_share_one_registration(self):
        defs = self.groups["__SetCustomLayout"]
        self.assertEqual(len(defs), 2)
        self.assertEqual(
            [[p.idl_type.base_type for p in o.arguments[1:]] for o in defs],
            [
                ["CustomLayoutMeasureCallback", "CustomLayoutPlaceCallback"],
                ["NullValue", "NullValue"],
            ],
        )
        registry = generate.cpp(self.groups)[contract.API / "fiber_registry.inc"]
        self.assertEqual(registry.count("&RendererFunctions::FiberSetCustomLayout,"), 1)

    def test_missing_and_reordered_slots(self):
        groups = dict(self.groups)
        del groups["__GetParent"]
        with self.assertRaisesRegex(ValueError, "__GetParent"):
            generate.check_history(groups, self.guards)
        a, b = copy.deepcopy(self.groups["__GetParent"] + self.groups["__GetChildren"])
        a.extended_attributes["Slot"], b.extended_attributes["Slot"] = "24", "23"
        groups.update({"__GetParent": [a], "__GetChildren": [b]})
        swapped = contract.group(op for ops in groups.values() for op in ops)
        with self.assertRaisesRegex(ValueError, "__GetParent"):
            generate.check_history(swapped, self.guards)

    def test_append_without_changing_existing_exposure(self):
        op = copy.deepcopy(self.groups["__GetParent"][0])
        op.name = "FiberExample"
        op.extended_attributes = {
            "JsName": "__Example",
            "Exposure": "Runtime",
            "Runtime": "lepusng",
            "Slot": str(len(self.groups) + 1),
        }
        groups = {**self.groups, "__Example": [op]}
        generate.check_history(groups, dict(self.guards, FiberExample="GE1"))
        path = contract.API / "fiber_registry.inc"
        before = generate.cpp(self.groups)[path].splitlines()
        after = generate.cpp(groups)[path].splitlines()
        self.assertEqual(before[:-1], after[:-2])
        self.assertIn("&RendererFunctions::FiberExample, false, true", after[-2])
        source = generate.DECLARATIONS.read_text()
        self.assertEqual(generate.typescript(groups, source), source)

    def test_duplicate_overload(self):
        with self.assertRaisesRegex(ValueError, "duplicate overload"):
            contract.group(self.groups["__GetParent"] * 2)

    def test_handwritten_global(self):
        source = verify.REGISTRY.read_text()
        for altered in (
            source.replace(
                'fiber_registry.inc"', 'fiber_registry.inc"\n {"x", 0, true, true},'
            ),
            source.replace(
                "(void)context;", 'context->RegisterGlobalFunction("__GetParent", f);'
            ),
            source.replace(
                "funcs, size);", "funcs, size); context->RegisterGlobalFunction(f, 1);"
            ),
        ):
            with self.assertRaises(ValueError):
                verify.verify_registration(altered)

    def test_native_arity_changed_without_idl_change(self):
        guards = dict(self.guards, FiberMoveElements="GE3")
        with self.assertRaisesRegex(ValueError, "__MoveElements"):
            generate.check_history(self.groups, guards)

    def test_stale_output_is_not_repaired_by_check(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "fiber_registry.inc"
            path.write_text("manual edit")
            with self.assertRaisesRegex(ValueError, "manual edit"):
                contract.sync({path: "expected"}, "check")
            self.assertEqual(path.read_text(), "manual edit")

    def test_unknown_or_unexposed_type_is_rejected(self):
        op = self.groups["__GetParent"][0]
        with self.assertRaisesRegex(ValueError, "unknown TS type"):
            generate.declaration(op, set())


if __name__ == "__main__":
    unittest.main()
