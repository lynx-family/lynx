// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import lynx, { NativeContent } from 'liblynx.so';
import { FrameCallback, UIContext, window } from '@kit.ArkUI';
import { ForegroundFilterHost } from './ForegroundFilterHost';
import { BehaviorRegistryMap, NodeType } from './Behavior';
import { NodeContent } from '@ohos.arkui.node';
import { TraceCategory, TraceEvent } from '../../base/TraceEvent';
import { TraceEventDef } from '../../base/TraceEventDef';
import { FluencyTraceHelper } from '../performance/fluency/FluencyTraceHelper';
import { LynxContext } from '../LynxContext';
import { DrawEndTimingFrameCallback } from '../performance/DrawEndTimingFrameCallback';
import { PerformanceController } from '../performance/PerformanceController';
import { LynxResourceLoadInfo, LynxViewClient } from '../LynxViewClient';
import { FrameHost } from './frame/FrameHost';

const ANIMATION_FRAME_TIMEOUT_MS = 250;

class AnimationFrameCallback extends FrameCallback {
  private callback?: (frameTimeNanos: number) => void;
  private timeoutId?: number;
  private readonly pending: Set<AnimationFrameCallback>;

  constructor(callback: (frameTimeNanos: number) => void, pending: Set<AnimationFrameCallback>) {
    super();
    this.callback = callback;
    this.pending = pending;
  }

  onFrame(frameTimeNanos: number): void {
    this.complete(frameTimeNanos);
  }

  startTimeout(): void {
    if (this.callback && this.timeoutId === undefined) {
      // A zero timestamp reports a missing frame to the native requester.
      this.timeoutId = setTimeout(() => this.complete(0), ANIMATION_FRAME_TIMEOUT_MS);
    }
  }

  stopTimeout(): void {
    if (this.timeoutId !== undefined) {
      clearTimeout(this.timeoutId);
      this.timeoutId = undefined;
    }
  }

  cancel(): void {
    this.stopTimeout();
    this.pending.delete(this);
    this.callback = undefined;
  }

  private complete(frameTimeNanos: number): void {
    const callback = this.callback;
    this.cancel();
    callback?.(frameTimeNanos);
  }
}

export class UIOwner {
  native: lynx.UIOwner;
  uiContext: UIContext;
  behaviors: BehaviorRegistryMap;
  private perfController: PerformanceController;
  private readonly id: string;
  protected fluencyTraceHelper?: FluencyTraceHelper;
  private avoidKeyboardListener?: (translateY: number, isKeyboardTransition: boolean) => void;
  lynxContext: LynxContext;
  private clients?: LynxViewClient[];
  private rawInputEnabled: boolean = false;
  private rawInputEnabledListener?: (enabled: boolean) => void;
  private readonly pendingAnimationFrames = new Set<AnimationFrameCallback>();
  private isForeground: boolean = true;

  constructor(behaviors: BehaviorRegistryMap, uiContext: UIContext, lynxContext: LynxContext,
    perfCollector: PerformanceController) {
    TraceEvent.beginSection(TraceCategory.Lynx, TraceEventDef.UIOWNER_INIT);
    this.behaviors = behaviors;
    this.perfController = perfCollector;
    this.uiContext = uiContext;
    this.lynxContext = lynxContext;
    this.native = new lynx.UIOwner(this, this.create, uiContext, this.createNativeContent, this.startFluencyTrace,
      this.stopFluencyTrace, this.getNodeType, this.postDrawEndTimingFrameCallback, this.onAvoidKeyboardCallback,
      this.onResourceLoaded, this.createFrameHost);
    this.id = this.native.getId();
    this.clients = this.lynxContext.getLynxViewClient();
    if (this.lynxContext.getLynxImageConfig() !== undefined) {
      this.native.setLynxImageConfig(this.lynxContext.getLynxImageConfig());
    }
    TraceEvent.endSection(TraceCategory.Lynx, TraceEventDef.UIOWNER_INIT);
  }
  
  onResourceLoaded(result: LynxResourceLoadInfo) {
    this.clients?.forEach(client => client.onResourceLoaded(result));
  }

  notifyIntrinsicContentSizeChanged(width: number, height: number) {
    this.lynxContext.getLynxViewClient()?.forEach(client => {
      client.onIntrinsicContentSizeChange(width, height);
    });
  }

  startFluencyTrace(sign: number, scene: string, tag: string, instanceId: number, probability: number) {
    if (!this.fluencyTraceHelper) {
      this.fluencyTraceHelper = new FluencyTraceHelper();
    }
    this.fluencyTraceHelper.start(sign, scene, tag, instanceId, probability);
  }

  stopFluencyTrace(sign: number) {
    if (!this.fluencyTraceHelper) {
      return;
    }
    this.fluencyTraceHelper.stop(sign);
  }

  postDrawEndTimingFrameCallback(pipelineId:string) {
    this.uiContext?.postFrameCallback(new DrawEndTimingFrameCallback(this.perfController, pipelineId));
  }

  postAnimationFrameCallback(callback: (frameTimeNanos: number) => void): void {
    const request = new AnimationFrameCallback(callback, this.pendingAnimationFrames);
    this.pendingAnimationFrames.add(request);
    let registered = false;
    try {
      this.uiContext.postFrameCallback(request);
      registered = true;
    } finally {
      if (!registered) {
        request.cancel();
      }
    }
    if (this.isForeground) {
      request.startTimeout();
    }
  }

  getId(): string {
    return this.id;
  }

  setRawInputEnabled(enabled: boolean): void {
    this.rawInputEnabled = enabled;
    this.rawInputEnabledListener?.(enabled);
  }

  isRawInputEnabled(): boolean {
    return this.rawInputEnabled;
  }

  setRawInputEnabledListener(listener?: (enabled: boolean) => void): void {
    this.rawInputEnabledListener = listener;
    listener?.(this.rawInputEnabled);
  }

  getWindowScale(): number[] {
    try {
      const name = this.uiContext.getWindowName();
      if (name !== undefined) {
        const win = window.findWindow(name);
        const layout = win.getWindowProperties().windowRect;
        const global = win.getGlobalRect();
        if (layout.width > 0 && layout.height > 0 && global.width > 0 && global.height > 0) {
          return [global.width / layout.width, global.height / layout.height];
        }
      }
    } catch (_) {
      // Keep the unscaled behavior if the window API is unavailable.
    }
    return [1, 1];
  }

  getNodeType(tag: string): NodeType {
    return this.behaviors.get(tag)?.type ?? NodeType.UNKNOWN;
  }

  setEnableSyncXElementRegistry(): void {
    const behavior = this.behaviors.get('x-webview');
    if (behavior !== undefined) {
      this.behaviors.set('webview', behavior);
    }
  }

  attachPageRoot(nativeContent: NativeContent) {
    this.native.attachPageRoot(nativeContent);
  }

  create(context: number[], tag: string, sign: number): lynx.UIBase | undefined {
    if (!this.uiContext) {
      return
    }
    let behavior = this.behaviors.get(tag);
    if (behavior !== undefined) {
      const traceEvent = TraceEventDef.UIOWNER_CREATE_VIEW + tag;
      TraceEvent.beginSection(TraceCategory.Lynx, traceEvent);
      let ui = behavior.createUI(this.lynxContext);
      if (ui !== undefined) {
        ui.setSign(sign, tag);
        ui.attachToNative(this.uiContext, context);
        ui.onCreate();
        TraceEvent.endSection(TraceCategory.Lynx, traceEvent);
        return ui.nativeUI;
      }
      TraceEvent.endSection(TraceCategory.Lynx, traceEvent);
    }
    return;
  }

  createNativeContent(): lynx.NativeContent {
    let content = new NodeContent();
    let nodeContent = new lynx.NativeContent(content);
    return nodeContent;
  }

  createFrameHost(nativeFrame: lynx.UIFrame, _sign: number): FrameHost {
    return new FrameHost(this.lynxContext, this.uiContext, nativeFrame);
  }

  createForegroundFilterHost(radiusPx: number, stackId: number): ForegroundFilterHost | undefined {
    return ForegroundFilterHost.create(this.uiContext, stackId, radiusPx);
  }

  destroy() {
    this.pendingAnimationFrames.forEach(request => request.cancel());
    this.setAvoidKeyboardListener(undefined);
    this.setRawInputEnabledListener(undefined);
    this.native.destroy(this.id);
    if (this.fluencyTraceHelper) {
      this.fluencyTraceHelper.destroy();
    }
  }

  requestLayout() {
    this.native.requestLayout();
  }

  keyboardStatusChanged(height: number) {
    this.native.keyboardStatusChanged(height);
  }

  setAvoidKeyboardListener(avoidKeyboardListener?: (translateY: number, isKeyboardTransition: boolean) => void):void {
    this.avoidKeyboardListener = avoidKeyboardListener;
  }

  onAvoidKeyboardCallback(translateY: number, isKeyboardTransition: boolean) {
    this.avoidKeyboardListener?.(translateY, isKeyboardTransition)
  }

  canConsumeTouchEvent(x: number, y: number): boolean {
    return this.native.canConsumeTouchEvent(x, y);
  }

  canConsumeTouchEventAtRoot(x: number, y: number, content: NativeContent): boolean {
    return this.native.canConsumeTouchEventAtRoot(x, y, content);
  }

  updateRootTarget(content: NativeContent): void {
    this.native.updateRootTarget(content);
  }

  public onEnterForeground(): void {
    this.isForeground = true;
    this.pendingAnimationFrames.forEach(request => request.startTimeout());
    this.native.onEnterForeground();
  }

  public onEnterBackground(): void {
    this.isForeground = false;
    this.pendingAnimationFrames.forEach(request => request.stopTimeout());
    this.native.onEnterBackground();
  }

  public onWindowFocusChanged(focused: boolean): void {
    this.native.onWindowFocusChanged(focused);
  }
}
