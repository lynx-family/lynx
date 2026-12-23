// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { LynxModule, ModuleClassWrapper } from '../jsbridge/LynxModule';
import { LynxModuleManager } from '../jsbridge/LynxModuleManager';
import { LynxBackgroundRuntimeOptions } from '../jsbridge/LynxBackgroundRuntimeOptions';
import { LynxBackgroundRuntime } from './LynxBackgroundRuntime';
import { EmbeddedMode } from './LynxView';
import { LynxContext } from './LynxContext';
import { MetaData, TemplateData } from './MetaData';
import { TemplateBundle } from './TemplateBundle';
import { LLog } from '../base/LLog';

class EmbeddedRuntime extends LynxBackgroundRuntime {
  destroy(): void {
    this.nativeDestroy();
  }
}

class LynxEmbeddedModule extends LynxModule {
  getData(id: number, resolve: (data: Object) => void, reject: (error: Object) => void): void {
    const view = (this.param as WeakRef<LogicExecutor>).deref()?.lookup(id);
    if (!view) {
      reject({ 'message': 'Unknown embedded view' } as Record<string, string>);
      return;
    }
    resolve(view.data.data ?? ({} as Record<string, Object>));
  }

  updateData(id: number, patch: Record<string, Object>, resolve: () => void, reject: (error: Object) => void): void {
    const view = (this.param as WeakRef<LogicExecutor>).deref()?.lookup(id);
    if (!view || !patch || typeof patch !== 'object' || Array.isArray(patch)) {
      reject({ 'message': 'Invalid embedded update' } as Record<string, string>);
      return;
    }
    view.context.updateMetaData(new MetaData(new TemplateData(patch)));
    resolve();
  }
}

/** One group per template and page. Destroy the group when its owner goes away. */
export class LynxViewGroup {
  readonly embeddedMode: EmbeddedMode;
  readonly executor: LogicExecutor;

  /** The group owns the supplied executor. Use a separate instance for each group. */
  constructor(embeddedMode: EmbeddedMode = EmbeddedMode.EMBEDDED_MODE_BASE, executor?: LogicExecutor) {
    this.embeddedMode = embeddedMode | EmbeddedMode.EMBEDDED_MODE_BASE;
    this.executor = executor ?? new DefaultLogicExecutor();
  }

  /** Register shared runtime modules before loading the first view. */
  registerModule(name: string, wrapper: ModuleClassWrapper): void {
    this.executor.registerModule(name, wrapper);
  }

  /** Resolve a view-scoped module, never the shared runtime's own module. */
  getModule(viewId: number, name: string): LynxModule | undefined {
    return this.executor.lookup(viewId)?.modules.getModule(name);
  }

  destroy(): void {
    this.executor.destroy();
  }
}

/**
 * Extend this class to handle one group's logic without starting the default JS runtime.
 * Override the protected hooks. The SDK manages binding IDs, module lookup and teardown.
 */
export abstract class LogicExecutor {
  private modules: Map<string, ModuleClassWrapper> = new Map();
  private views: Map<number, WeakRef<EmbeddedView>> = new Map();
  private nextId: number = 1;
  private started: boolean = false;
  private url?: string;
  private destroyed: boolean = false;

  registerModule(name: string, wrapper: ModuleClassWrapper): void {
    if (!this.destroyed && !this.started) {
      this.modules.set(name, wrapper);
    }
  }

  /** @internal Bind a renderer to its current data. */
  bind(view: EmbeddedView, url: string): number {
    if (this.destroyed || (this.url !== undefined && this.url !== url)) {
      LLog.e('LynxViewGroup', 'Cannot bind to a destroyed group or a different template');
      return 0;
    }
    this.url = url;
    const id = this.nextId++;
    this.views.set(id, new WeakRef(view));
    return id;
  }

  /** @internal Resolve the current binding for module dispatch. */
  lookup(id: number): EmbeddedView | undefined {
    return this.views.get(id)?.deref();
  }

  /** @internal Invalidate the binding before reporting its destruction. */
  unbind(id: number, loaded: boolean): void {
    if (this.views.delete(id) && loaded) {
      this.onLynxEvent(id, 'onDestroy');
    }
  }

  get ready(): boolean {
    return this.started;
  }

  start(bundle: TemplateBundle, globalProps?: TemplateData): void {
    if (this.started || this.destroyed || this.url === undefined || !bundle.isValid()) {
      return;
    }
    this.modules.set('LynxEmbeddedModule', { moduleClass: LynxEmbeddedModule, param: new WeakRef(this) });
    // A host hook may synchronously re-enter the group or destroy it.
    this.started = true;
    try {
      this.onStart(this.url, bundle, this.modules, globalProps);
    } catch (error) {
      this.started = false;
      throw error as Error;
    }
  }

  call(id: number, method: string, args?: Object): void {
    if (this.views.has(id)) {
      this.onLynxEvent(id, method, args);
    }
  }

  sendGlobalEvent(id: number, name: string, params: Object[]): void {
    if (this.views.has(id)) {
      this.onGlobalEvent(id, name, params);
    }
  }

  destroy(): void {
    if (this.destroyed) {
      return;
    }
    this.destroyed = true;
    this.views.forEach(view => view.deref()?.detach());
    this.views.clear();
    this.modules.clear();
    this.started = false;
    this.onDestroy();
  }

  /** Initialize once with the template and registered modules. Calls can arrive as soon as this returns. */
  protected abstract onStart(url: string, bundle: TemplateBundle, modules: Map<string, ModuleClassWrapper>,
    globalProps?: TemplateData): void;
  /** Includes onLoad, onDataChanged and onDestroy for the individual binding. */
  protected abstract onLynxEvent(id: number, method: string, args?: Object): void;
  /** Receive a global event with the active binding ID separate from the original parameters. */
  protected abstract onGlobalEvent(id: number, name: string, params: Object[]): void;
  /** Release group resources once, even if no view loaded. */
  protected abstract onDestroy(): void;
}

/** Runs the template's embedded module in one background runtime per group. */
export class DefaultLogicExecutor extends LogicExecutor {
  private runtime?: EmbeddedRuntime;

  protected onStart(url: string, bundle: TemplateBundle, modules: Map<string, ModuleClassWrapper>,
    globalProps?: TemplateData): void {
    this.runtime = new EmbeddedRuntime(new LynxBackgroundRuntimeOptions(), undefined, undefined, undefined,
      modules, undefined, new MetaData(undefined, globalProps));
    this.runtime.evaluateBundleScript(url + '/logic.js', bundle, '/app-service.js');
  }

  protected onLynxEvent(id: number, method: string, args?: Object): void {
    this.runtime?.callJSFunction('embeddedModule', method, args === undefined ? [id] : [args, id]);
  }

  protected onGlobalEvent(id: number, name: string, params: Object[]): void {
    this.runtime?.callJSFunction('GlobalEventEmitter', 'emit', [name, params.concat([id])]);
  }

  protected onDestroy(): void {
    this.runtime?.destroy();
    this.runtime = undefined;
  }
}

// A renderer may outlive a list item. RESET gives the next item a fresh id,
// so late native calls from the old item can never reach its replacement.
export class EmbeddedView {
  readonly context: LynxContext;
  readonly modules: LynxModuleManager;
  data: TemplateData = new TemplateData({});
  private executor: LogicExecutor;
  private id: number = 0;
  private url?: string;
  private loaded: boolean = false;
  private firstScreen: boolean = false;
  private bundle?: TemplateBundle;
  private globalProps?: TemplateData;
  private pending: Array<() => void> = [];

  constructor(executor: LogicExecutor, modules: LynxModuleManager, context: LynxContext) {
    this.executor = executor;
    this.modules = modules;
    this.context = context;
  }

  load(url: string, meta: MetaData, bundle?: TemplateBundle): void {
    // onCreate can enqueue events before the first asynchronous template arrives.
    if (this.url !== undefined) {
      this.detach();
    }
    this.url = url;
    this.id = this.executor.bind(this, url);
    this.data = new TemplateData({});
    this.data.merge(meta.templateData?.data);
    this.globalProps = meta.globalProps;
    this.bundle = bundle;
    this.firstScreen = false;
  }

  onBundleReady(bundle: TemplateBundle): void {
    if (!this.loaded && this.id) {
      this.bundle = bundle;
      this.tryLoad();
    }
  }

  onTemplateLoaded(mode: EmbeddedMode): void {
    // Use template load as the fallback when embedded layout skips the first screen callback.
    if ((mode & (EmbeddedMode.LAYOUT_IN_ELEMENT | EmbeddedMode.FRAGMENT_LAYER_RENDER)) === 0) {
      this.onFirstScreen();
    }
  }

  onFirstScreen(): void {
    this.firstScreen = true;
    this.tryLoad();
  }

  private tryLoad(): void {
    if (!this.id || this.loaded || !this.firstScreen) {
      return;
    }
    if (!this.executor.ready) {
      if (!this.bundle?.isValid()) {
        return;
      }
      this.executor.start(this.bundle, this.globalProps);
    }
    this.bundle = undefined;
    this.globalProps = undefined;
    this.loaded = true;
    this.executor.call(this.id, 'onLoad', this.data.data);
    this.pending.forEach(dispatch => dispatch());
    this.pending = [];
  }

  update(data: TemplateData, reset: boolean): void {
    if (reset) {
      this.detach();
      if (this.url !== undefined) {
        this.id = this.executor.bind(this, this.url);
      }
      this.data = new TemplateData({});
    }
    this.data.merge(data.data);
    if (this.loaded) {
      this.executor.call(this.id, 'onDataChanged', this.data.data);
    } else {
      this.tryLoad();
    }
  }

  clearPendingEvents(): void {
    this.pending.length = 0;
  }

  private dispatch(dispatch: () => void): void {
    if (this.loaded) {
      dispatch();
    } else if (this.pending.length < 32) {
      this.pending.push(dispatch);
    } else {
      LLog.w('LynxViewGroup', 'Dropping event while waiting for the embedded script');
    }
  }

  onEvent(method: string, args?: Object): void {
    this.dispatch(() => this.executor.call(this.id, method, args));
  }

  sendGlobalEvent(name: string, params: Object[]): void {
    this.dispatch(() => this.executor.sendGlobalEvent(this.id, name, params));
  }

  detach(): void {
    this.executor.unbind(this.id, this.loaded);
    this.id = 0;
    this.loaded = false;
    this.pending = [];
  }
}
