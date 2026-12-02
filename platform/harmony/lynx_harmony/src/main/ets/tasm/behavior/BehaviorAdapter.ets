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
  BehaviorRegistryMap, createNativeContent, mergeBehaviors, NodeType, syncXElementRegistry
} from './Behavior';
import { UIBase } from './ui/UIBase';

class BehaviorContext extends NativeBehaviorContext implements IContext {
  readonly sign: number;
  private density: number;
  private data?: Record<string, Object>;

  constructor(sign: number, density: number) {
    super();
    this.sign = sign;
    this.density = density;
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

  findJSShadowNodeBySign(_sign: number): Object | undefined {
    return undefined;
  }

  getGenericResourceFetcher(): LynxGenericResourceFetcher | undefined {
    return undefined;
  }

  getMediaResourceFetcher(): LynxMediaResourceFetcher | undefined {
    return undefined;
  }

  getLynxElementRoot(callback?: LynxElementCallback<LynxElement | null>): void {
    callback?.(null);
  }

  measureNativeNode(_sign: number, _width: number, _widthMode: number,
    _height: number, _heightMode: number, _finalMeasure: boolean): [number, number, number] | undefined {
    return undefined;
  }

  alignNativeNode(_sign: number, _left: number, _top: number): void {}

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
    const behavior = this.behaviors.get(tag);
    if (!behavior || behavior.shadowNodeClass ||
      ((behavior.type ?? NodeType.UNKNOWN) & (NodeType.CUSTOM | NodeType.VIRTUAL))) {
      return undefined;
    }
    return new BehaviorContext(sign, density);
  }

  create(tag: string, context: BehaviorContext): UIBase | undefined {
    const ui = this.behaviors.get(tag)?.createUI(context);
    ui?.setSign(context.sign, tag);
    return ui;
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
