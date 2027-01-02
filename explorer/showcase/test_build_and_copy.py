# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

import tempfile
import unittest
from pathlib import Path

from build_and_copy import DARWIN_PAGES, package_showcase


class ShowcasePackagingTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        explorer = Path(tmp.name)
        self.showcase = explorer / 'showcase'
        self.ios = explorer / 'darwin/ios/lynx_explorer/LynxExplorer/Resource/showcase'
        self.mac = explorer / 'darwin/macos/lynx_explorer/Resource/showcase'
        self.entry = Path('lazy-bundle/main.lynx.bundle')
        self.chunk = Path('async/Lazy.123.bundle')
        self.android = explorer / 'android/lynx_explorer/src/main/assets/showcase'
        self.published = self.showcase / 'node_modules/@lynx-example'
        self.darwin = self.showcase / 'node_modules/@lynx-example-darwin'
        self.examples = self.darwin / 'lazy-bundle/dist-explorer'
        self.write(self.published / 'lazy-bundle/dist' / self.entry.name, 'published')
        for page in (*DARWIN_PAGES, 'layout/linear'):
            package, name = page.split('/')
            path = Path(package) / 'dist' / (name + '.lynx.bundle')
            self.write(self.published / path, 'published')
            self.write(self.darwin / path, 'darwin')
        self.write(self.showcase / 'menu/dist/main.lynx.bundle', 'menu')
        self.write(self.examples / self.entry.name, 'local')
        self.write(self.examples / self.chunk, 'chunk')

    @staticmethod
    def write(path, value):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(value)

    def test_local_entry_and_chunk_are_packaged_only_on_darwin(self):
        package_showcase(self.showcase)
        for target in (self.ios, self.mac):
            self.assertEqual((target / self.entry).read_text(), 'local')
            self.assertEqual((target / 'lazy-bundle' / self.chunk).read_text(), 'chunk')
            self.assertEqual((target / 'menu/main.lynx.bundle').read_text(), 'menu')
        for resources in ('android/lynx_explorer/src/main/assets',
                          'harmony/lynx_explorer/src/main/resources/rawfile',
                          'windows/lynx_explorer/resources'):
            target = self.showcase.parent / resources / 'showcase'
            self.assertEqual((target / self.entry).read_text(), 'published')
            self.assertFalse((target / 'lazy-bundle/async').exists())

    def test_darwin_updates_do_not_replace_unrelated_layout_examples(self):
        self.write(self.darwin / 'layout/dist/extra.lynx.bundle', 'extra')
        package_showcase(self.showcase)
        for target in (self.android, self.ios, self.mac):
            layout = target / 'layout'
            self.assertEqual((layout / 'linear.lynx.bundle').read_text(), 'published')
            self.assertFalse((layout / 'extra.lynx.bundle').exists())
            self.assertEqual((layout / 'flex_shrink.lynx.bundle').read_text(),
                             'published' if target == self.android else 'darwin')

    def test_missing_darwin_page_preserves_previous_resources(self):
        self.write(self.android / self.entry, 'previous')
        (self.darwin / 'layout/dist/flex_shrink.lynx.bundle').unlink()
        with self.assertRaisesRegex(RuntimeError, 'flex_shrink'):
            package_showcase(self.showcase)
        self.assertEqual((self.android / self.entry).read_text(), 'previous')

    def test_missing_chunk_preserves_previous_resources(self):
        self.write(self.mac / self.entry, 'previous')
        (self.examples / self.chunk).unlink()
        with self.assertRaisesRegex(RuntimeError, 'async chunk'):
            package_showcase(self.showcase)
        self.assertEqual((self.mac / self.entry).read_text(), 'previous')

    def test_missing_local_entry_does_not_mix_remote_entry_and_local_chunks(self):
        (self.examples / self.entry.name).unlink()
        with self.assertRaisesRegex(RuntimeError, 'lazy bundle'):
            package_showcase(self.showcase)
        self.assertFalse(self.ios.exists())

    def test_rebuild_replaces_stale_chunks(self):
        package_showcase(self.showcase)
        (self.examples / self.chunk).rename(self.examples / 'async/Lazy.456.bundle')
        package_showcase(self.showcase)
        chunks = self.ios / 'lazy-bundle/async'
        self.assertEqual([path.name for path in chunks.iterdir()], ['Lazy.456.bundle'])


if __name__ == '__main__':
    unittest.main()
