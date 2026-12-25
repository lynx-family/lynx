// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import hsr, {
  NativeElementInfo,
  NativeElementTreeNode,
  NativeViewGeometry
} from 'liblynx_hsr.so';
import { LynxContext } from '@lynx/lynx';
import { HostScriptViewHooks } from './HostScriptViewHooks';

export type HostScriptLoadCallback = (error: string | null) => void;
export type HostScriptEvaluateCallback = (valueJson: string | null, error: string | null) => void;

export { NativeElementInfo, NativeElementTreeNode, NativeViewGeometry };

export class LynxHostScript {
  public static readonly THREAD_BACKGROUND: number = 0;
  public static readonly THREAD_MAIN: number = 1;
  public static readonly THREAD_UI: number = 2;

  public static isAvailable(): boolean {
    return hsr.nativeIsInstalled();
  }

  public static getViewId(context: LynxContext): number {
    return HostScriptViewHooks.INSTANCE.getViewId(context);
  }

  public static loadScript(
    source: string,
    url: string,
    thread: number,
    callback: HostScriptLoadCallback,
  ): void {
    if (!LynxHostScript.isAvailable()) {
      callback('RUNTIME_NOT_RUNNING');
      return;
    }
    hsr.nativeLoadScript(source, url, thread, callback);
  }

  public static evaluate(
    source: string,
    url: string,
    thread: number,
    callback: HostScriptEvaluateCallback,
  ): void {
    if (!LynxHostScript.isAvailable()) {
      callback(null, 'RUNTIME_NOT_RUNNING');
      return;
    }
    hsr.nativeEvaluate(source, url, thread, callback);
  }

  public static getViewGeometry(context: LynxContext): NativeViewGeometry | null {
    const nativeOwner = context.getUIOwner()?.native;
    if (!nativeOwner) {
      return null;
    }
    return hsr.nativeGetViewGeometry(nativeOwner);
  }

  public static getElementByTestTag(context: LynxContext, testTag: string): NativeElementInfo | null {
    const nativeOwner = context.getUIOwner()?.native;
    if (!nativeOwner) {
      return null;
    }
    return hsr.nativeGetElementByTestTag(nativeOwner, testTag);
  }

  public static getElementTree(context: LynxContext): NativeElementTreeNode | null {
    const nativeOwner = context.getUIOwner()?.native;
    if (!nativeOwner) {
      return null;
    }
    return hsr.nativeGetElementTree(nativeOwner);
  }

  // Returns whether an element with `testTag` exists and requests a best-effort
  // scroll into view when inside a scrollable container.
  public static scrollIntoView(context: LynxContext, testTag: string): boolean {
    const nativeOwner = context.getUIOwner()?.native;
    if (!nativeOwner) {
      return false;
    }
    return hsr.nativeScrollIntoView(nativeOwner, testTag);
  }

  public static emulateTouch(
    context: LynxContext,
    eventType: string,
    xPx: number,
    yPx: number,
  ): boolean {
    return hsr.nativeEmulateTouch(context, eventType, xPx, yPx);
  }
}
