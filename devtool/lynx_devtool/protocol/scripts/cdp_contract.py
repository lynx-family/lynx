#!/usr/bin/env python3
# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.

"""CDP contract tooling for Lynx DevTool.

    cdp_contract.py check                     run every cdp-metadata check item
    cdp_contract.py write                     rewrite cdp_manifest.generated.yaml
    cdp_contract.py upstream check            check the vendored protocol.json
    cdp_contract.py upstream write [options]  rewrite the vendored protocol.json

Each command runs one of the scripts in this directory, which also work when
run directly.
"""

from __future__ import annotations

import argparse
import sys
from typing import List, Optional

import update_cdp_metadata
import update_cdp_upstream


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        prog="cdp_contract.py",
        description="CDP contract tooling for Lynx DevTool.",
    )
    commands = parser.add_subparsers(dest="command", required=True, metavar="command")
    commands.add_parser("check", help="run every cdp-metadata check item")
    commands.add_parser("write", help="rewrite cdp_manifest.generated.yaml")
    upstream = commands.add_parser("upstream", help="check or update the vendored protocol.json")
    upstream_commands = upstream.add_subparsers(dest="action", required=True, metavar="action")
    # Options of `upstream write` belong to update_cdp_upstream.py, so its
    # parser handles them, --help included.
    upstream_commands.add_parser("check", add_help=False, help="check protocol.json")
    upstream_commands.add_parser("write", add_help=False, help="rewrite protocol.json")

    args, rest = parser.parse_known_args(argv)
    if args.command == "upstream":
        return update_cdp_upstream.main([f"--{args.action}", *rest])
    if rest:
        parser.error(f"unrecognized arguments: {' '.join(rest)}")
    return update_cdp_metadata.main([f"--{args.command}"])


if __name__ == "__main__":
    sys.exit(main())
