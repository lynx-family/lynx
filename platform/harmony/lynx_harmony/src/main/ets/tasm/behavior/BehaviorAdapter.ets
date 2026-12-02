// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { UIContext } from '@kit.ArkUI';
import { AsyncCallback, BusinessError } from '@ohos.base';
import { IContext } from '../IContext';
import { LynxElement, LynxElementCallback } from '../LynxElement';
import { LynxGenericResourceFetcher } from '../../provider/LynxGenericResourceFetcher';
import { LynxMediaResourceFetcher } from '../../provider/LynxMediaResourceFetcher';
import { LynxResourceRequest } from '../../provider/LynxResourceRequest';
import { NativeBehaviorContext, NativeContent } from 'liblynx.so';
import {
  BehaviorRegistryMap, createNativeContent, createShadowNode, decodeMeasureResult,
  getBehaviorNodeType, mergeBehaviors, NodeType, syncXElementRegistry
} from './Behavior';
import { UIBase } from './ui/UIBase';
import { ShadowNode } from './shadow/ShadowNode';

function resourceError(message: string, code: number = -1): BusinessError {
  const error = new Error(message) as BusinessError;
  error.code = code;
  return error;
}

class BehaviorResourceFetcher extends LynxGenericResourceFetcher {
  private context: NativeBehaviorContext;

  constructor(context: NativeBehaviorContext) {
    super();
    this.context = context;
  }

  fetchResource(request: LynxResourceRequest, callback: AsyncCallback<ArrayBuffer>): void {
    if (!this.context.fetchNativeResource(request.url, request.type, (code, result) => {
      if (code === 0) {
        callback(undefined, result as ArrayBuffer);
      } else {
        callback(resourceError(result as string, code), undefined);
      }
    })) {
      callback(resourceError('Custom behavior resource loader is unavailable.'), undefined);
    }
  }

  fetchResourcePath(_request: LynxResourceRequest, callback: AsyncCallback<string>): void {
    callback(resourceError('Custom behavior resource paths are not supported.'), undefined);
  }

  cancel(_request: LynxResourceRequest): void {
    // The loader cannot cancel.
  }
}

class BehaviorContext extends NativeBehaviorContext implements IContext {
  readonly sign: number;
  private density: number;
  private hasResourceFetcher: boolean;
  private data?: Record<string, Object>;
  private resourceFetcher?: BehaviorResourceFetcher;

  constructor(sign: number, density: number, hasResourceFetcher: boolean) {
    super();
    this.sign = sign;
    this.density = density;
    this.hasResourceFetcher = hasResourceFetcher;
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
    if (this.hasResourceFetcher && !this.resourceFetcher) {
      this.resourceFetcher = new BehaviorResourceFetcher(this);
    }
    return this.resourceFetcher;
  }

  getMediaResourceFetcher(): LynxMediaResourceFetcher | undefined {
    return undefined;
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

  constructor(behaviors: BehaviorRegistryMap) {
    this.behaviors = behaviors;
  }

  setEnableSyncXElementRegistry(): void {
    syncXElementRegistry(this.behaviors);
  }

  createUIContext(tag: string, sign: number, density: number): BehaviorContext | undefined {
    return this.behaviors.has(tag) ? new BehaviorContext(sign, density, true) : undefined;
  }

  createShadowContext(tag: string, sign: number, density: number): BehaviorContext | undefined {
    return this.behaviors.get(tag)?.shadowNodeClass ? new BehaviorContext(sign, density, false) : undefined;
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

  constructor(uiContext: UIContext, behaviors: BehaviorRegistryMap) {
    this.uiContext = uiContext;
    this.behaviors = behaviors;
  }

  createFactory(): BehaviorFactory {
    return new BehaviorFactory(new Map(this.behaviors));
  }
}

/** Snapshots builtins with page overrides. Treat the result as read-only. */
export function convertBehaviorArgs(uiContext: UIContext,
  behaviors?: BehaviorRegistryMap): BehaviorArgs {
  return new BehaviorArgs(uiContext, mergeBehaviors(behaviors));
}
