// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { afterEach, describe, expect, it } from '@ohos/hypium';
import { LynxContext } from '../../../main/ets/tasm/LynxContext';
import { LynxHostScriptViewHooks, LynxHostScriptViewHooksDelegate } from '../../../main/ets/tasm/LynxHostScriptViewHooks';
import { MetaData } from '../../../main/ets/tasm/MetaData';

class ThrowingDelegate implements LynxHostScriptViewHooksDelegate {
  readonly calls: string[] = [];

  private fail(name: string): void {
    this.calls.push(name);
    throw new Error(name);
  }

  registerView(context: LynxContext, viewId: number, url: string, getLoadMetaData?: () => MetaData): void {
    this.fail('register');
  }

  updateViewUrl(viewId: number, url: string): void {
    this.fail('url');
  }

  notifyLifecycle(viewId: number, name: string, code: number, message: string): void {
    this.fail(name);
  }

  unregisterView(viewId: number): void {
    this.fail('unregister');
  }
}

export default function LynxHostScriptViewHooksTest() {
  describe('LynxHostScriptViewHooksTest', () => {
    afterEach(() => {
      LynxHostScriptViewHooks.setDelegate(undefined);
    });

    it('isolatesEachDelegateFailureWithoutDisablingLaterCallbacks', 0, () => {
      const delegate = new ThrowingDelegate();
      LynxHostScriptViewHooks.setDelegate(delegate);
      LynxHostScriptViewHooks.registerView(new LynxContext(), 7, 'first', () => new MetaData());
      LynxHostScriptViewHooks.updateViewUrl(7, 'second');
      LynxHostScriptViewHooks.notifyLifecycle(7, 'error', 1, 'failure');
      LynxHostScriptViewHooks.unregisterView(7);
      expect(delegate.calls.join(',')).assertEqual('register,url,error,unregister');
    });
  });
}
