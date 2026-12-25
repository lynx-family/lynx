// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import hsr from 'liblynx_hsr.so';
import {
  LLog,
  LynxContext,
  LynxHostScriptViewHooksDelegate,
  LynxUpdateMeta,
  MeasureMode,
  MetaData,
  TemplateData
} from '@lynx/lynx';

const TAG = 'HostScriptViewHooks';

const CMD_LOAD_TEMPLATE = 'loadTemplate';
const CMD_LOAD_SSR = 'loadSSR';
const CMD_HYDRATE_SSR = 'hydrateSSR';
const CMD_UPDATE_META_DATA = 'updateMetaData';
const CMD_RELOAD_TEMPLATE = 'reloadTemplate';
const CMD_SEND_GLOBAL_EVENT = 'sendGlobalEvent';
const CMD_UPDATE_VIEWPORT = 'updateViewport';
const MEASURE_SPEC_SIZE_MASK = 0x3fffffff;

function decodeMeasureSpecMode(spec: number): MeasureMode {
  switch ((spec | 0) >>> 30) {
    case 0:
      return MeasureMode.INDEFINITE;
    case 1:
      return MeasureMode.DEFINITE;
    case 2:
      return MeasureMode.AT_MOST;
    default:
      return MeasureMode.DEFINITE;
  }
}

function decodeMeasureSpecSize(spec: number): number {
  return (spec | 0) & MEASURE_SPEC_SIZE_MASK;
}

function toJsonObjectString(value: Object | string | number | boolean | null | undefined): string | undefined {
  if (value === undefined || value === null) {
    return undefined;
  }
  if (typeof value === 'string') {
    return value;
  }
  if (typeof value === 'object') {
    return JSON.stringify(value);
  }
  return undefined;
}

function createTemplateData(
  json: string | undefined,
  processor: string | undefined,
  readOnly: boolean,
): TemplateData | undefined {
  if (json === undefined || json.length === 0) {
    return undefined;
  }
  const td = new TemplateData(json, processor ?? '');
  td.readOnly = readOnly;
  return td;
}

export class HostScriptViewHooks implements LynxHostScriptViewHooksDelegate {
  public static readonly INSTANCE: HostScriptViewHooks = new HostScriptViewHooks();
  private readonly views: Map<number, LynxContext> = new Map();
  private readonly viewIds: Map<LynxContext, number> = new Map();
  private readonly loadMetaDataGetters: Map<number, () => MetaData> = new Map();

  private constructor() {}

  public registerView(
    context: LynxContext,
    viewId: number,
    url: string,
    getLoadMetaData?: () => MetaData,
  ): void {
    if (viewId < 0) {
      return;
    }
    const previous = this.views.get(viewId);
    if (previous && previous !== context && this.viewIds.get(previous) === viewId) {
      this.viewIds.delete(previous);
    }
    this.views.set(viewId, context);
    this.viewIds.set(context, viewId);
    if (getLoadMetaData) {
      this.loadMetaDataGetters.set(viewId, getLoadMetaData);
    } else {
      this.loadMetaDataGetters.delete(viewId);
    }
    hsr.nativeRegisterView(viewId, url ?? '');
  }

  public unregisterView(viewId: number): void {
    if (viewId < 0) {
      return;
    }
    const context = this.views.get(viewId);
    if (context && this.viewIds.get(context) === viewId) {
      this.viewIds.delete(context);
    }
    this.views.delete(viewId);
    this.loadMetaDataGetters.delete(viewId);
    hsr.nativeUnregisterView(viewId);
  }

  public getViewId(context: LynxContext): number {
    return this.viewIds.get(context) ?? -1;
  }

  public updateViewUrl(viewId: number, url: string): void {
    if (viewId < 0) {
      return;
    }
    hsr.nativeUpdateViewUrl(viewId, url ?? '');
  }

  public notifyLifecycle(viewId: number, name: string, code: number, message: string): void {
    if (viewId < 0) {
      return;
    }
    hsr.nativeNotifyView(viewId, name, code, message ?? '');
  }

  public dispatchCommand(
    viewId: number,
    op: string,
    paramsJson: string,
    binary?: ArrayBuffer,
  ): boolean {
    const context = this.views.get(viewId);
    if (!context || !op) {
      return false;
    }
    let params: Record<string, Object> = {};
    if (paramsJson && paramsJson.length > 0) {
      try {
        params = JSON.parse(paramsJson) as Record<string, Object>;
      } catch (error) {
        hsr.nativeNotifyView(viewId, 'error', -1, String(error));
        return false;
      }
    }
    try {
      switch (op) {
        case CMD_LOAD_TEMPLATE:
          this.handleLoadTemplate(viewId, context, params, binary);
          return true;
        case CMD_LOAD_SSR:
        case CMD_HYDRATE_SSR:
          // Harmony SDK does not provide native SSR / hydrateSSR entry points.
          return false;
        case CMD_UPDATE_META_DATA:
          this.handleUpdateMetaData(context, params);
          return true;
        case CMD_RELOAD_TEMPLATE:
          this.handleReloadTemplate(context, params);
          return true;
        case CMD_SEND_GLOBAL_EVENT:
          this.handleSendGlobalEvent(context, params);
          return true;
        case CMD_UPDATE_VIEWPORT:
          this.handleUpdateViewport(context, params);
          return true;
        default:
          LLog.w(TAG, `Unsupported Host Script View command: ${op}`);
          return false;
      }
    } catch (error) {
      hsr.nativeNotifyView(viewId, 'error', -1, String(error));
      return true;
    }
  }

  private handleLoadTemplate(
    viewId: number,
    context: LynxContext,
    params: Record<string, Object>,
    binary?: ArrayBuffer,
  ): void {
    const url = typeof params['url'] === 'string' ? (params['url'] as string) : '';
    const processor = typeof params['processor'] === 'string' && (params['processor'] as string).length > 0
      ? (params['processor'] as string)
      : undefined;
    const readOnly = params['readOnly'] === true;
    const initialData = createTemplateData(toJsonObjectString(params['initialData']), processor, readOnly);
    const incomingGlobalProps = createTemplateData(toJsonObjectString(params['globalProps']), undefined, false);
    // A new template starts with the View's load inputs, not the previous renderer state.
    const existingGlobalProps = this.loadMetaDataGetters.get(viewId)?.().globalProps;
    let resolvedGlobalProps: TemplateData | undefined = existingGlobalProps;
    if (incomingGlobalProps !== undefined) {
      if (existingGlobalProps !== undefined && existingGlobalProps.data !== undefined) {
        const merged = new TemplateData(
          typeof existingGlobalProps.data === 'string'
            ? existingGlobalProps.data
            : JSON.stringify(existingGlobalProps.data),
        );
        merged.merge(incomingGlobalProps.data);
        resolvedGlobalProps = merged;
      } else {
        resolvedGlobalProps = incomingGlobalProps;
      }
    }
    const metaData = new MetaData(initialData, resolvedGlobalProps);
    const buffer = binary && binary.byteLength > 0 ? binary : undefined;
    context.loadTemplate(url, undefined, buffer, metaData);
  }

  private handleUpdateMetaData(context: LynxContext, params: Record<string, Object>): void {
    const updateData = createTemplateData(toJsonObjectString(params['updateData']), undefined, false);
    const globalProps = createTemplateData(toJsonObjectString(params['globalProps']), undefined, false);
    context.updateMetaData(new LynxUpdateMeta(updateData, globalProps));
  }

  private handleReloadTemplate(context: LynxContext, params: Record<string, Object>): void {
    // Reload the current renderer. Omitted props keep its latest values, including host updates.
    const data = createTemplateData(toJsonObjectString(params['data']), undefined, false);
    const globalProps = createTemplateData(toJsonObjectString(params['globalProps']), undefined, false);
    context.reload(new MetaData(data, globalProps));
  }

  private handleSendGlobalEvent(context: LynxContext, params: Record<string, Object>): void {
    const name = typeof params['name'] === 'string' ? (params['name'] as string) : '';
    const rawParams = params['params'];
    let eventParams: Object[];
    if (Array.isArray(rawParams)) {
      eventParams = rawParams as Object[];
    } else if (typeof rawParams === 'string') {
      const parsed: Object = JSON.parse(rawParams);
      if (!Array.isArray(parsed)) {
        throw new Error('Event params must be a JSON array');
      }
      eventParams = parsed as Object[];
    } else {
      throw new Error('Event params must be a JSON array');
    }
    context.sendGlobalEvent(name, eventParams);
  }

  private handleUpdateViewport(context: LynxContext, params: Record<string, Object>): void {
    const widthSpec = typeof params['width'] === 'number' ? (params['width'] as number) : 0;
    const heightSpec = typeof params['height'] === 'number' ? (params['height'] as number) : 0;
    // LynxContext.updateViewport does not currently accept a needLayout parameter.
    context.updateViewport(
      decodeMeasureSpecSize(widthSpec),
      decodeMeasureSpecMode(widthSpec),
      decodeMeasureSpecSize(heightSpec),
      decodeMeasureSpecMode(heightSpec),
    );
  }
}
