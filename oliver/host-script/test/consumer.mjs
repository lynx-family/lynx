// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import assert from 'node:assert/strict';
import * as api from '@lynx-js/host-script';

// Views come from lynxViews or interceptor events; there is no View-bound entry.
assert.deepEqual(Object.keys(api).sort(), [
  'LynxUpdateMeta',
  'hsrFramework',
  'interceptor',
  'lynxViews',
  'resources',
  'runOnBackgroundThread',
  'runOnMainThread',
  'runOnUIThread',
]);
const meta = new api.LynxUpdateMeta({ globalProps: { theme: 'dark' } });
assert.deepEqual(
  { ...meta },
  { updateData: undefined, globalProps: { theme: 'dark' } }
);
assert.throws(() => api.interceptor.on('view.created', () => {}), {
  code: 'UNSUPPORTED',
});
