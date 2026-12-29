# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

import json
import os
from pathlib import Path
import tempfile
import threading
import unittest
from unittest import mock

import css_parser_generator
import generate_css_keywords


class PropertyIndexTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        original_directory = os.getcwd()
        os.chdir(self.directory.name)
        self.addCleanup(os.chdir, original_directory)
        Path("css_defines").mkdir()
        self.original = [{"count": 1}, {"id": 1, "name": "color"}]
        self.updated = self.original + [{"id": 2, "name": "width"}]
        self.updated[0] = {"count": 2}
        self.index = Path("property_index.json")
        self.index.write_text(json.dumps(self.original), encoding="utf-8")
        for entry in self.updated[1:]:
            Path("css_defines", entry["name"] + ".json").write_text(
                json.dumps(entry), encoding="utf-8"
            )

    def test_reader_sees_complete_index_during_write(self):
        writing = threading.Event()
        resume = threading.Event()
        failures = []

        def paused_dump(data, output, **kwargs):
            content = json.dumps(data, **kwargs)
            output.write(content[:1])
            output.flush()
            writing.set()
            if not resume.wait(5):
                raise TimeoutError("Reader did not finish")
            output.write(content[1:])

        def writer():
            try:
                css_parser_generator.check_and_get_defines()
            except BaseException as error:
                failures.append(error)

        with mock.patch.object(css_parser_generator.json, "dump", paused_dump):
            thread = threading.Thread(target=writer)
            thread.start()
            try:
                self.assertTrue(writing.wait(5))
                self.assertEqual(
                    generate_css_keywords.read_property_names(self.index), ["color"]
                )
            finally:
                resume.set()
                thread.join(5)
            self.assertFalse(thread.is_alive())
        self.assertEqual(failures, [])
        self.assertEqual(
            generate_css_keywords.read_property_names(self.index), ["color", "width"]
        )
        self.assertEqual(list(Path(".").glob("property_index.*.tmp")), [])

    def test_unchanged_index_is_not_replaced(self):
        self.index.write_text(json.dumps(self.updated), encoding="utf-8")
        with mock.patch.object(css_parser_generator.os, "replace") as replace:
            css_parser_generator.check_and_get_defines()
        replace.assert_not_called()

    def test_failed_write_preserves_index_and_removes_temporary_file(self):
        with mock.patch.object(
            css_parser_generator.json, "dump", side_effect=OSError("Write failed")
        ):
            with self.assertRaises(OSError):
                css_parser_generator.check_and_get_defines()
        self.assertEqual(json.loads(self.index.read_text()), self.original)
        self.assertEqual(list(Path(".").glob("property_index.*.tmp")), [])

    def test_changed_existing_property_is_rejected(self):
        Path("css_defines/color.json").write_text(
            json.dumps({"id": 1, "name": "height"}), encoding="utf-8"
        )
        with self.assertRaises(ValueError):
            css_parser_generator.check_and_get_defines()
        self.assertEqual(json.loads(self.index.read_text()), self.original)


if __name__ == "__main__":
    unittest.main()
