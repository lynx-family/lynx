// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import * as path from 'path';
import { performance } from 'perf_hooks';
import { isMainThread } from 'worker_threads';
import {
  fetchBuffer,
  loadNodeLynxNativeBinding,
  withTimeout,
} from './headless-lynx-view';

export type HostScriptThread = 'bts' | 'mts' | 'ui';

export interface HostScriptInstallOptions {
  /**
   * Optional directory root exposed to HSR scripts via `resources.readText` and
   * `resources.readBytes` (relative paths only, symlinks rejected).
   */
  resourceRoot?: string;
}

export interface HostScriptLoadOptions {
  /** Target execution domain. Defaults to `'bts'`. */
  thread?: HostScriptThread;
  /** Source URL label shown in stack traces and script history. */
  url?: string;
  /**
   * Wait in milliseconds. Defaults to 30000. An expired load keeps the current
   * script. Synchronous UI execution blocks timeout delivery and can run past
   * the deadline.
   */
  timeoutMs?: number;
}

export interface HostScriptEvaluateOptions extends HostScriptLoadOptions {
  /** When true, omits this evaluation from the domain script history ledger. */
  debug?: boolean;
}

const DEFAULT_HSR_TIMEOUT_MS = 30000;

const THREAD_VALUES: Record<HostScriptThread, number> = {
  bts: 0,
  mts: 1,
  ui: 2,
};

function resolveThread(thread: HostScriptThread | undefined): number {
  const target = thread ?? 'bts';
  if (!Object.prototype.hasOwnProperty.call(THREAD_VALUES, target)) {
    throw new Error(`unsupported Host Script thread: ${String(target)}`);
  }
  return THREAD_VALUES[target];
}

function resolveTimeoutMs(timeoutMs: number | undefined): number {
  const resolved = timeoutMs ?? DEFAULT_HSR_TIMEOUT_MS;
  if (!Number.isFinite(resolved) || resolved <= 0) {
    throw new Error('timeoutMs must be a positive number');
  }
  return resolved;
}

function hostBinding() {
  if (!isMainThread) {
    throw new Error('Host Script requires the Node main thread');
  }
  return loadNodeLynxNativeBinding().LynxHostScript;
}

function installedBinding() {
  const binding = hostBinding();
  if (!binding.isInstalled()) throw new Error('HSR runtime is not connected');
  return binding;
}

async function installScript(
  binding: ReturnType<typeof installedBinding>,
  source: string,
  url: string,
  thread: number,
  timeoutMs: number,
  action: string
): Promise<void> {
  const load = binding.loadScript(source, url, thread, timeoutMs);
  try {
    await withTimeout(load, timeoutMs, action, (error) =>
      typeof load.cancel === 'function' ? load.cancel(error) : true
    );
  } catch (error) {
    if (error instanceof Error && error.message === 'RUNTIME_LOAD_CANCELLED') {
      throw new Error(`${action} timed out after ${timeoutMs}ms`);
    }
    throw error;
  }
}

/**
 * Process-wide Host Script Runtime (HSR) controller for node-lynx.
 *
 * Call `LynxHostScript.install()` once on the Node.js main thread before
 * creating views. Installation does not expose a network script endpoint.
 */
export class LynxHostScript {
  static install(options: HostScriptInstallOptions = {}): void {
    const resourceRoot = options.resourceRoot
      ? path.resolve(options.resourceRoot)
      : '';
    hostBinding().install(resourceRoot);
  }

  static isInstalled(): boolean {
    return hostBinding().isInstalled();
  }

  static async loadScript(
    source: string,
    options: HostScriptLoadOptions = {}
  ): Promise<void> {
    if (typeof source !== 'string') {
      throw new Error('source must be a string');
    }
    const thread = resolveThread(options.thread);
    const timeoutMs = resolveTimeoutMs(options.timeoutMs);
    await installScript(
      installedBinding(),
      source,
      options.url ?? '',
      thread,
      timeoutMs,
      'LynxHostScript.loadScript'
    );
  }

  static async loadScriptFromUrl(
    url: string,
    options: Omit<HostScriptLoadOptions, 'url'> = {}
  ): Promise<void> {
    if (typeof url !== 'string' || url.length === 0) {
      throw new Error('url must be a non-empty string');
    }
    const timeoutMs = resolveTimeoutMs(options.timeoutMs);
    const thread = resolveThread(options.thread);
    const binding = installedBinding();
    const deadline = performance.now() + timeoutMs;
    const abortController = new AbortController();
    const buffer = await withTimeout(
      fetchBuffer(url, { signal: abortController.signal }),
      timeoutMs,
      `download ${url}`,
      (error) => {
        abortController.abort(error);
        return true;
      }
    );
    const remaining = deadline - performance.now();
    if (remaining <= 0)
      throw new Error('LynxHostScript.loadScriptFromUrl timed out');
    await installScript(
      binding,
      buffer.toString('utf8'),
      url,
      thread,
      remaining,
      'LynxHostScript.loadScriptFromUrl'
    );
  }

  static async evaluate<T = unknown>(
    expression: string,
    options: HostScriptEvaluateOptions = {}
  ): Promise<T> {
    if (typeof expression !== 'string') {
      throw new Error('expression must be a string');
    }
    const thread = resolveThread(options.thread);
    const timeoutMs = resolveTimeoutMs(options.timeoutMs);
    const pending = installedBinding().evaluate(
      expression,
      options.url ?? '',
      thread,
      options.debug === true,
      timeoutMs
    );
    let result: { hasValue: boolean; valueJson?: string };
    try {
      result = await withTimeout(
        pending,
        timeoutMs,
        'LynxHostScript.evaluate',
        (error) =>
          typeof pending.cancel === 'function' ? pending.cancel(error) : true
      );
    } catch (error) {
      if (
        error instanceof Error &&
        error.message === 'RUNTIME_LOAD_CANCELLED'
      ) {
        throw new Error(
          `LynxHostScript.evaluate timed out after ${timeoutMs}ms`
        );
      }
      throw error;
    }
    if (!result.hasValue) {
      return undefined as T;
    }
    if (typeof result.valueJson !== 'string') {
      throw new Error('Host Script returned a value without JSON');
    }
    return JSON.parse(result.valueJson) as T;
  }
}
