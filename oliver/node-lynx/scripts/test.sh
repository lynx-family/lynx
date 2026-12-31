#!/usr/bin/env bash
# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.
# cspell:words libfontconfig

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PACKAGE_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
export npm_config_cache="${NODE_LYNX_NPM_CACHE:-${TMPDIR:-/tmp}/node-lynx-npm-cache}"
mkdir -p "${npm_config_cache}"

case "$(uname -s)" in
  Darwin)
    PLATFORM="darwin"
    ARCH="arm64"
    ;;
  Linux)
    PLATFORM="linux"
    ARCH="x64"
    ;;
  *)
    echo "unsupported os type: $(uname -s)" >&2
    exit 1
    ;;
esac

PLATFORM_DIR="${PACKAGE_ROOT}/platform/${PLATFORM}-${ARCH}"

cd "${PACKAGE_ROOT}"
pnpm run build
if [[ "${PLATFORM}" == "linux" ]]; then
  dynamic_section="$("${PACKAGE_ROOT}/../../buildtools/llvm/bin/llvm-readelf" -d "${PLATFORM_DIR}/node_lynx.node")"
  if [[ "${dynamic_section}" == *libfontconfig.so* ]]; then
    echo "Linux node-lynx must link Fontconfig statically" >&2
    exit 1
  fi
fi
test -s "${PLATFORM_DIR}/icudtl.dat"
pnpm exec tsc --noEmit
pnpm exec tsc --noEmit --strict --skipLibCheck --target es2020 --module commonjs test/screenshot_types.ts

node test/publish_manifest_versions.js
node test/headless_view_features.js
node test/headless_view_integration.js
node test/standalone_trace.js
if [[ -n "${TASM_MODULE:-}" ]]; then
  if [[ "${PLATFORM}" == "linux" ]]; then
    node test/headless_text_fallback.js
  fi
  node test/headless_mts_modules.js
  node test/headless_auto_size.js
  node test/headless_ready_frame.js
fi
node test/cli_debug_router_no_initial_template.js
node test/open_card_source_policy.js
node test/remote_template_smoke.js
node test/local_template_dom_tree.js
node test/shared_runtime_smoke.js
node test/resource_root_boundaries.js
node test/open_card_manager.js
node test/protocol_smoke.js
node test/host_script_runtime.js

if [[ "${PLATFORM}" == "darwin" ]]; then
  node test/windowed_lifecycle.js
fi
