# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

import os
from pathlib import Path
import shutil
import subprocess
import sys


def prepare_skity_fontconfig(root, out, env):
  # Skia and txt both require //third_party/fontconfig. Extend GN's secondary
  # source tree in the build directory without changing the checkout.
  secondary = out / 'node-lynx-secondary'
  original = root / 'build/secondary'
  for source in original.rglob('*'):
    if source.is_file():
      link = secondary / source.relative_to(original)
      link.parent.mkdir(parents=True, exist_ok=True)
      if not link.is_symlink():
        link.symlink_to(source)
  fontconfig = secondary / 'third_party/fontconfig'
  if not fontconfig.is_symlink():
    fontconfig.symlink_to(root / 'oliver/node-lynx/fontconfig')
  dotfile = out / 'node-lynx.gn'
  dotfile.write_text('import("//.gn")\n'
                     f'secondary_source = "//{secondary.relative_to(root)}"\n')

  llvm = root / 'buildtools/llvm/bin'
  env.update(CC=str(llvm / 'clang'), CXX=str(llvm / 'clang++'),
             CMAKE_GENERATOR='Ninja')
  # Skity checks FreeType against lib/libpng.a even on lib64 hosts.
  png = out / 'skity_build/third_party/libpng'
  (png / 'lib').mkdir(parents=True, exist_ok=True)
  if not os.path.lexists(png / 'lib64'):
    (png / 'lib64').symlink_to('lib')
  return dotfile


def build(root, oliver, args=None, linux_runtime_files=()):
  if args is None:
    args = oliver.parse_args()
  out = root / 'out/Default'
  if args.platform == 'linux':
    if args.clean:
      oliver.gn_clean(root)
    env = os.environ.copy()
    cmd = [root / 'buildtools/gn/gn', 'gen', out]
    # GN prefers a target in the source tree over the secondary source.
    if (root / 'third_party/fontconfig/BUILD.gn').is_file():
      license_file = root / 'third_party/fontconfig/src/COPYING'
    else:
      dotfile = prepare_skity_fontconfig(root, out, env)
      cmd.extend([f'--root={root}', f'--dotfile={dotfile}'])
      license_file = root / 'third_party/skity/third_party/fontconfig/COPYING'
    gn_args = 'import("//oliver/node-lynx/linux.gni")'
    gn_args += f' is_debug={str(args.debug).lower()}'
    if args.sysroot:
      gn_args += f' target_sysroot="{root / args.sysroot}"'
    if getattr(args, 'use_sccache', False):
      gn_args += ' use_sccache=true'
    subprocess.run([*cmd, f'--args={gn_args}'], cwd=root, env=env, check=True)
    oliver.build_by_ninja(root, args.show_log)
    oliver.copy_target('linux', '', args.debug, root, 'node-lynx')
    platform = 'linux-x64'
  elif args.platform == 'darwin':
    result = oliver.build('darwin', args.debug, root, args.show_log, 'node-lynx',
                          False, args.clean, args.local, args.sysroot,
                          use_sccache=getattr(args, 'use_sccache', False))
    if result:
      raise SystemExit(result)
    platform = 'darwin-arm64'
  else:
    raise SystemExit('Expected --platform linux or darwin')

  package = root / 'oliver/node-lynx'
  output = package / 'build' / args.platform / ('Debug' if args.debug else 'Release')
  shutil.copy(out / 'icudtl.dat', output)
  target = package / 'platform' / platform
  shutil.copy(output / oliver.get_output_name('node-lynx'), target / 'node_lynx.node')
  shutil.copy(output / 'icudtl.dat', target)
  if args.platform == 'linux':
    shutil.copy(license_file, target / 'LICENSE.fontconfig')
    # Libraries resolved relative to the addon must accompany both copies.
    for filename in linux_runtime_files:
      shutil.copy(out / filename, output)
      shutil.copy(out / filename, target)


if __name__ == '__main__':
  root = Path(__file__).resolve().parents[3]
  sys.path.insert(0, str(root / 'oliver'))
  import build_gn

  build(root, build_gn)
