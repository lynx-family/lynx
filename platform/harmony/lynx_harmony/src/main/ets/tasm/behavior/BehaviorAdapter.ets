// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { UIContext } from '@kit.ArkUI';
import { IContext } from '../IContext';
import { LynxElement, LynxElementCallback } from '../LynxElement';
import { LynxGenericResourceFetcher } from '../../provider/LynxGenericResourceFetcher';
import { LynxMediaResourceFetcher } from '../../provider/LynxMediaResourceFetcher';
import { NativeBehaviorContext, NativeContent } from 'liblynx.so';
import {
  BehaviorRegistryMap, createNativeContent, createShadowNode, decodeMeasureResult,
  getBehaviorNodeType, mergeBehaviors, NodeType, syncXElementRegistry
} from './Behavior';
import { UIBase } from './ui/UIBase';
import { ShadowNode } from './shadow/ShadowNode';

class BehaviorContext extends NativeBehaviorContext implements IContext {
  readonly sign: number;
  private density: number;
  private readonly genericResourceFetcher?: LynxGenericResourceFetcher;
  private readonly mediaResourceFetcher?: LynxMediaResourceFetcher;
  private data?: Record<string, Object>;

  constructor(sign: number, density: number, genericResourceFetcher?: LynxGenericResourceFetcher,
    mediaResourceFetcher?: LynxMediaResourceFetcher) {
    super();
    this.sign = sign;
    this.density = density;
    this.genericResourceFetcher = genericResourceFetcher;
    this.mediaResourceFetcher = mediaResourceFetcher;
  }

  setContextData(data?: Record<string, Object>): void {
    this.data = data;
  }

  getContextData(): Record<string, Object> | undefined {
    return this.data;
  }

  sendCustomEvent(name: string, id: number, params: Object, paramName?: string): void {
    if (id !== this.sign) {
      throw new Error('A custom behavior can only send events for its own node.');
    }
    this.sendNativeEvent(this.sign, name, params, paramName ?? 'params');
  }

  getDensity(): number {
    return this.density;
  }

  findJSShadowNodeBySign(sign: number): Object | undefined {
    return this.findNativeShadowNode(sign);
  }

  getGenericResourceFetcher(): LynxGenericResourceFetcher | undefined {
    return this.genericResourceFetcher;
  }

  getMediaResourceFetcher(): LynxMediaResourceFetcher | undefined {
    return this.mediaResourceFetcher;
  }

  getLynxElementRoot(callback?: LynxElementCallback<LynxElement | null>): void {
    callback?.(null);
  }

  measureNativeNode(sign: number, width: number, widthMode: number,
    height: number, heightMode: number, finalMeasure: boolean): [number, number, number] | undefined {
    const result = this.measureNativeLayout(sign, width, widthMode, height, heightMode, finalMeasure);
    return result ? decodeMeasureResult(result) : undefined;
  }

  alignNativeNode(sign: number, left: number, top: number): void {
    this.alignNativeLayout(sign, left, top);
  }

  sendGlobalEvent(_name: string, _params: Object[]): void {
    throw new Error('Custom behavior global events are not supported.');
  }

  canConsumeTouchEvent(_x: number, _y: number): boolean {
    return false;
  }

  canConsumeTouchEventAtRoot(_x: number, _y: number, _content: NativeContent): boolean {
    return false;
  }

  updateRootTarget(_content: NativeContent): void {
    throw new Error('Custom behavior root target updates are not supported.');
  }
}

class BehaviorFactory {
  private behaviors: BehaviorRegistryMap;
  private readonly genericResourceFetcher?: LynxGenericResourceFetcher;
  private readonly mediaResourceFetcher?: LynxMediaResourceFetcher;

  constructor(behaviors: BehaviorRegistryMap, genericResourceFetcher?: LynxGenericResourceFetcher,
    mediaResourceFetcher?: LynxMediaResourceFetcher) {
    this.behaviors = behaviors;
    this.genericResourceFetcher = genericResourceFetcher;
    this.mediaResourceFetcher = mediaResourceFetcher;
  }

  setEnableSyncXElementRegistry(): void {
    syncXElementRegistry(this.behaviors);
  }

  createUIContext(tag: string, sign: number, density: number): BehaviorContext | undefined {
    return this.behaviors.has(tag)
      ? new BehaviorContext(sign, density, this.genericResourceFetcher, this.mediaResourceFetcher)
      : undefined;
  }

  createShadowContext(tag: string, sign: number, density: number): BehaviorContext | undefined {
    return this.behaviors.get(tag)?.shadowNodeClass ? new BehaviorContext(sign, density) : undefined;
  }

  create(tag: string, context: BehaviorContext): UIBase | undefined {
    const ui = this.behaviors.get(tag)?.createUI(context);
    ui?.setSign(context.sign, tag);
    return ui;
  }

  getNodeType(tag: string): NodeType {
    return getBehaviorNodeType(this.behaviors, tag);
  }

  createShadowNode(tag: string, context: BehaviorContext): ShadowNode | undefined {
    return createShadowNode(this.behaviors.get(tag), context, context.sign, tag);
  }

  createNativeContent(): NativeContent {
    return createNativeContent();
  }
}

export class BehaviorArgs {
  uiContext: UIContext;
  private behaviors: BehaviorRegistryMap;
  private readonly genericResourceFetcher?: LynxGenericResourceFetcher;
  private readonly mediaResourceFetcher?: LynxMediaResourceFetcher;

  constructor(uiContext: UIContext, behaviors: BehaviorRegistryMap,
    genericResourceFetcher?: LynxGenericResourceFetcher, mediaResourceFetcher?: LynxMediaResourceFetcher) {
    this.uiContext = uiContext;
    this.behaviors = behaviors;
    this.genericResourceFetcher = genericResourceFetcher;
    this.mediaResourceFetcher = mediaResourceFetcher;
  }

  createFactory(): BehaviorFactory {
    return new BehaviorFactory(new Map(this.behaviors), this.genericResourceFetcher, this.mediaResourceFetcher);
  }
}

/**
 * Snapshots builtins with page overrides. Treat the result as read-only.
 * UI behaviors use the supplied fetchers directly.
 */
export function convertBehaviorArgs(uiContext: UIContext,
  behaviors?: BehaviorRegistryMap, genericResourceFetcher?: LynxGenericResourceFetcher,
  mediaResourceFetcher?: LynxMediaResourceFetcher): BehaviorArgs {
  return new BehaviorArgs(uiContext, mergeBehaviors(behaviors), genericResourceFetcher, mediaResourceFetcher);
}
