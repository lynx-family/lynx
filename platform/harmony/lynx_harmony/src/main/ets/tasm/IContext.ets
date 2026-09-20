// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
import { image } from '@kit.ImageKit';
import { LynxGenericResourceFetcher, LynxMediaResourceFetcher, NativeContent } from "../Index";
import { LynxElement, LynxElementCallback } from './LynxElement';

export interface IContext {
  setContextData(data?: Record<string, Object>): void;

  getContextData(): Record<string, Object> | undefined;

  sendCustomEvent(name: string, id: number, params: Object, paramName?: string): void;

  findJSShadowNodeBySign(sign: number): Object | undefined;

  setFocusedUI?(sign: number): void;
  markDirty?(sign: number): void;

  requestLayout?(sign: number): void;

  sendGlobalEvent(name: string, params: Object[]): void;

  getLynxElementRoot(callback?: LynxElementCallback<LynxElement | null>): void;

  measureNativeNode(sign: number,
    width: number,
    widthMode: number,
    height: number,
    heightMode: number,
    finalMeasure: boolean): [number, number, number] | undefined;

  alignNativeNode(sign: number, left: number, top: number) : void;

  getGenericResourceFetcher(): LynxGenericResourceFetcher | undefined;

  getMediaResourceFetcher(): LynxMediaResourceFetcher | undefined;

  getDensity(): number;

  requestRasterSnapshot?(sign: number): Promise<image.PixelMap | undefined>;

  canConsumeTouchEvent(x: number, y: number): boolean;
  isRawInputEnabled?(): boolean;

  canConsumeTouchEventAtRoot(x: number, y: number, content: NativeContent): boolean;

  updateRootTarget(content: NativeContent): void;
}
