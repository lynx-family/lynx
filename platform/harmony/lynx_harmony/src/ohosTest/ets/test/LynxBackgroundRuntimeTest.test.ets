// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { describe, expect, it } from '@ohos/hypium';
import { abilityDelegatorRegistry } from '@kit.TestKit';
import { LynxBackgroundRuntimeOptions } from '../../../main/ets/jsbridge/LynxBackgroundRuntimeOptions';
import { LynxBackgroundRuntime } from '../../../main/ets/tasm/LynxBackgroundRuntime';
import { LynxEnv } from '../../../main/ets/tasm/LynxEnv';

export default function LynxBackgroundRuntimeTest() {
  describe('LynxBackgroundRuntimeTest', () => {
    it('destroys a standalone runtime once and rejects further subscriptions', 0, () => {
      LynxEnv.initialize(abilityDelegatorRegistry.getAbilityDelegator().getAppContext());
      const runtime = new LynxBackgroundRuntime(new LynxBackgroundRuntimeOptions(),
        undefined, undefined, undefined, undefined, undefined, undefined);
      expect(runtime.getNativePtr() !== BigInt(0)).assertTrue();
      const listener = runtime.subscribeSessionStorage('key', () => {});
      expect(listener >= 0).assertTrue();

      runtime.getSessionStorageItem('key', () => {});
      runtime.destroy();
      runtime.destroy();

      expect(runtime.getNativePtr() === BigInt(0)).assertTrue();
      expect(runtime.subscribeSessionStorage('key', () => {})).assertEqual(-1);
    });
  });
}
