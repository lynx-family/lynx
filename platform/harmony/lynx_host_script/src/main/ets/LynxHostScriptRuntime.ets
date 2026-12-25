// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import hsr from 'liblynx_hsr.so';
import { LynxHostScriptViewHooks } from '@lynx/lynx';
import { HostScriptViewHooks } from './HostScriptViewHooks';
import { LynxHostScript } from './LynxHostScript';

export class LynxHostScriptRuntime {
  // Install before creating the LynxViews to operate. Views created earlier are
  // not registered with Host Script.
  public static install(): boolean {
    if (LynxHostScript.isAvailable()) {
      return true;
    }
    const installed = hsr.nativeInstall(
      true,
      (viewId: number, op: string, paramsJson: string, binary?: ArrayBuffer): boolean => {
        return HostScriptViewHooks.INSTANCE.dispatchCommand(viewId, op, paramsJson, binary);
      },
    );
    if (installed) {
      LynxHostScriptViewHooks.setDelegate(HostScriptViewHooks.INSTANCE);
    }
    return installed;
  }
}
