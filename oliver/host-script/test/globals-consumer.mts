// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type {} from '@lynx-js/host-script/globals';
import type { HostScriptThread } from '@lynx-js/host-script';

const thread: HostScriptThread = __hostScriptThread.thread;
void thread;
// @ts-expect-error The native thread identity is immutable.
__hostScriptThread.thread = 'ui';

// Only native global names appear inside this function's serialized source.
const installed: Promise<void> = runOnUIThread(() => {
  globalThis.interceptor.on('view.loadTemplate', ({ request }, chain) => {
    return chain.proceed({
      initialData: { ...request.initialData, debug: true },
    });
  });
});
void installed;
const current: Promise<HostScriptThread> = runOnBackgroundThread(
  () => __hostScriptThread.thread
);
void current;
runOnMainThread('globalThis.count = 1;');
__hostScriptThread.runOnUIThread(() => 42);
