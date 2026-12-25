// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { LLog } from '../base/LLog';
import { LynxContext } from './LynxContext';
import { MetaData } from './MetaData';

const TAG = 'LynxHostScriptViewHooks';

export interface LynxHostScriptViewHooksDelegate {
  /**
   * getLoadMetaData reads the View's template load inputs. Treat them as read-only.
   * It does not track renderer updates or reloads after the template has loaded.
   */
  registerView(
    context: LynxContext,
    viewId: number,
    url: string,
    getLoadMetaData?: () => MetaData,
  ): void;
  unregisterView(viewId: number): void;
  updateViewUrl(viewId: number, url: string): void;
  notifyLifecycle(viewId: number, name: string, code: number, message: string): void;
}

export class LynxHostScriptViewHooks {
  private static delegate?: LynxHostScriptViewHooksDelegate;

  public static setDelegate(delegate?: LynxHostScriptViewHooksDelegate): void {
    LynxHostScriptViewHooks.delegate = delegate;
  }

  public static registerView(
    context: LynxContext,
    viewId: number,
    url: string,
    getLoadMetaData?: () => MetaData,
  ): void {
    try {
      LynxHostScriptViewHooks.delegate?.registerView(context, viewId, url, getLoadMetaData);
    } catch (error) {
      LLog.e(TAG, `registerView failed for view ${viewId}: ${String(error)}`);
    }
  }

  public static unregisterView(viewId: number): void {
    try {
      LynxHostScriptViewHooks.delegate?.unregisterView(viewId);
    } catch (error) {
      LLog.e(TAG, `unregisterView failed for view ${viewId}: ${String(error)}`);
    }
  }

  public static updateViewUrl(viewId: number, url: string): void {
    try {
      LynxHostScriptViewHooks.delegate?.updateViewUrl(viewId, url);
    } catch (error) {
      LLog.e(TAG, `updateViewUrl failed for view ${viewId}: ${String(error)}`);
    }
  }

  public static notifyLifecycle(viewId: number, name: string, code: number = 0, message: string = ''): void {
    try {
      LynxHostScriptViewHooks.delegate?.notifyLifecycle(viewId, name, code, message);
    } catch (error) {
      LLog.e(TAG, `notifyLifecycle failed for view ${viewId}: ${String(error)}`);
    }
  }
}
