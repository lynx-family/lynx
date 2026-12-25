// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

export interface NativeViewGeometry {
  widthVp: number;
  heightVp: number;
  screenXVp: number;
  screenYVp: number;
}

export interface NativeElementInfo {
  id: number;
  testTag: string;
  text: string;
  leftVp: number;
  topVp: number;
  rightVp: number;
  bottomVp: number;
  borderLeftVp: number;
  borderTopVp: number;
  borderRightVp: number;
  borderBottomVp: number;
  widthVp: number;
  heightVp: number;
}

export interface NativeElementTreeNode {
  id: number;
  testTag: string;
  text: string;
  children: NativeElementTreeNode[];
}

export const nativeInstall: (
  commit: boolean,
  dispatchCommand: (viewId: number, op: string, paramsJson: string, binary?: ArrayBuffer) => boolean,
) => boolean;

export const nativeIsInstalled: () => boolean;

export const nativeRegisterView: (viewId: number, url: string) => void;

export const nativeUnregisterView: (viewId: number) => void;

export const nativeUpdateViewUrl: (viewId: number, url: string) => void;

export const nativeNotifyView: (viewId: number, event: string, code: number, message: string) => void;

export const nativeLoadScript: (
  source: string,
  url: string,
  thread: number,
  callback: (error: string | null) => void,
) => void;

export const nativeEvaluate: (
  source: string,
  url: string,
  thread: number,
  callback: (valueJson: string | null, error: string | null) => void,
) => void;

export const nativeGetViewGeometry: (nativeUIOwner: Object) => NativeViewGeometry | null;

export const nativeGetElementByTestTag: (
  nativeUIOwner: Object,
  testTag: string,
) => NativeElementInfo | null;

export const nativeGetElementTree: (nativeUIOwner: Object) => NativeElementTreeNode | null;

export const nativeScrollIntoView: (nativeUIOwner: Object, testTag: string) => boolean;

export const nativeEmulateTouch: (
  lynxContext: Object,
  eventType: string,
  xPx: number,
  yPx: number,
) => boolean;
