// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { LynxContext } from './LynxContext';

export interface LynxHostScriptViewHooksDelegate {
  registerView(context: LynxContext, viewId: number, url: string): void;
  unregisterView(viewId: number): void;
  updateViewUrl(viewId: number, url: string): void;
  notifyLifecycle(viewId: number, name: string, code: number, message: string): void;
}

export class LynxHostScriptViewHooks {
  private static delegate?: LynxHostScriptViewHooksDelegate;

  public static setDelegate(delegate?: LynxHostScriptViewHooksDelegate): void {
    LynxHostScriptViewHooks.delegate = delegate;
  }

  public static registerView(context: LynxContext, viewId: number, url: string): void {
    LynxHostScriptViewHooks.delegate?.registerView(context, viewId, url);
  }

  public static unregisterView(viewId: number): void {
    LynxHostScriptViewHooks.delegate?.unregisterView(viewId);
  }

  public static updateViewUrl(viewId: number, url: string): void {
    LynxHostScriptViewHooks.delegate?.updateViewUrl(viewId, url);
  }

  public static notifyLifecycle(viewId: number, name: string, code: number = 0, message: string = ''): void {
    LynxHostScriptViewHooks.delegate?.notifyLifecycle(viewId, name, code, message);
  }
}
