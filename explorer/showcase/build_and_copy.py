#!/usr/bin/env python3
# Copyright 2025 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.
import shutil
import sys
from pathlib import Path

SHOWCASE = Path(__file__).resolve().parent
sys.path.append(str(SHOWCASE.parents[1]))
from tools.js_tools.pnpm_helper import run_pnpm_command


# The newer packages also change unrelated demos such as layout/linear.
# Keep the published bundles everywhere except these Darwin pages and the
# local lazy entry, which needs its own directory of chunks.
DARWIN_PAGES = (
    'css/relative_layout',
    'fetch/main',
    'layout/flex_shrink',
    'layout/flex_wrap',
    'layout/grid_area_alignment',
    'layout/grid_axis_alignment',
    'layout/grid_placement',
    'layout/grid_size',
    'layout/position',
    'scroll-view/base',
    'text/cross_text_selection',
)


def package_showcase(showcase):
    """Collect and validate all inputs before replacing any resources."""
    explorer = showcase.parent
    packages = showcase / 'node_modules/@lynx-example'
    sources = {package.name: package / 'dist' for package in packages.iterdir()
               if package.is_dir()}
    sources['menu'] = showcase / 'menu/dist'
    bundles = {}
    for name, dist in sources.items():
        files = list(dist.glob('*.lynx.bundle'))
        if not files:
            raise RuntimeError(f'No showcase bundles in {dist}')
        for bundle in files:
            bundles[Path(name) / bundle.name] = bundle

    darwin = showcase / 'node_modules/@lynx-example-darwin'
    darwin_bundles = bundles.copy()
    for page in DARWIN_PAGES:
        path = Path(page + '.lynx.bundle')
        source = darwin / path.parent / 'dist' / path.name
        if not source.is_file():
            raise RuntimeError(f'Missing Darwin showcase bundle: {source}')
        darwin_bundles[path] = source

    # Keep the local entry and its chunks together. The ordinary entry
    # resolves chunks from the website and stays in use on the other hosts.
    local = darwin / 'lazy-bundle/dist-explorer'
    entry = local / 'main.lynx.bundle'
    chunks = list((local / 'async').glob('*.bundle'))
    if not entry.is_file() or not chunks:
        raise RuntimeError(f'Missing showcase lazy bundle or async chunk in {local}')

    for bundle in [entry, *chunks]:
        darwin_bundles[Path('lazy-bundle') / bundle.relative_to(local)] = bundle

    destinations = {
        'android/lynx_explorer/src/main/assets': bundles,
        'harmony/lynx_explorer/src/main/resources/rawfile': bundles,
        'windows/lynx_explorer/resources': bundles,
        'darwin/ios/lynx_explorer/LynxExplorer/Resource': darwin_bundles,
        'darwin/macos/lynx_explorer/Resource': darwin_bundles,
    }
    for resources, files in destinations.items():
        target = explorer / resources / 'showcase'
        if target.exists():
            shutil.rmtree(target)
        for relative_path, source in files.items():
            destination = target / relative_path
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(source, destination)


if __name__ == '__main__':
    run_pnpm_command(['pnpm', 'run', 'build'], SHOWCASE)
    package_showcase(SHOWCASE)
