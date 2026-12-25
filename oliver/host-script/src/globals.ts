// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type {
  HostScriptInterceptor,
  HostScriptThreadBindings,
  HostScriptThreadRunner,
} from './process-types.js';
import type { HsrFramework, LynxViews } from './types.js';

/** Opt-in declarations for native process globals. This installs no runtime API. */
declare global {
  var interceptor: HostScriptInterceptor;
  var lynxViews: LynxViews;
  var hsrFramework: HsrFramework;
  var __hostScriptThread: HostScriptThreadBindings;
  var runOnMainThread: HostScriptThreadRunner;
  var runOnBackgroundThread: HostScriptThreadRunner;
  var runOnUIThread: HostScriptThreadRunner;
  /** Native one-shot timer; cancelled when its Host Script runtime detaches. */
  function setTimeout<Args extends unknown[]>(
    callback: (...args: Args) => void,
    delay?: number,
    ...args: Args
  ): number;
  function clearTimeout(id: number): void;
}
