// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { bootstrapFramework } from './framework.js';
import { captureIntrinsics } from './intrinsics.js';
import type {
  BootstrapConfig,
  BootstrapExports,
  HsrNativeBridge,
  ToolPort,
} from './protocol.js';
import { bootstrapTool } from './tool-facade.js';

export function bootstrap(
  port: HsrNativeBridge | ToolPort,
  config: BootstrapConfig
): BootstrapExports {
  const intrinsics = captureIntrinsics();
  if (config.mode === 'tool') {
    return bootstrapTool(port as ToolPort, config, intrinsics);
  }
  return bootstrapFramework(port as HsrNativeBridge, config, intrinsics);
}
