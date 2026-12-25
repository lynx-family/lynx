// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import assert from 'node:assert/strict';
import {
  interceptor,
  runOnBackgroundThread,
  runOnMainThread,
  runOnUIThread,
} from '@lynx-js/host-script';
import '@lynx-js/host-script/globals';

// Both entry points import without native APIs and globals is declarations-only.
assert.equal(globalThis.interceptor, undefined);
assert.equal(globalThis.__hostScriptThread, undefined);
assert.equal(globalThis.lynx, undefined);
assert.throws(() => interceptor.on('view.created', () => {}), {
  code: 'UNSUPPORTED',
});
const runners = { runOnBackgroundThread, runOnMainThread, runOnUIThread };
for (const run of Object.values(runners)) {
  await assert.rejects(
    run(() => 1),
    { code: 'UNSUPPORTED' }
  );
}

const nativeError = new Error('native registration failed');
globalThis.interceptor = {
  on() {
    throw nativeError;
  },
};
assert.throws(
  () => interceptor.on('view.created', () => {}),
  (e) => e === nativeError
);

assert.throws(() => interceptor.observe('jsb.call', () => {}), {
  code: 'UNSUPPORTED',
});

const subscriptions = [];
const registrations = [];
globalThis.interceptor = {
  on(event, handler) {
    assert.equal(arguments.length, 2);
    assert.equal(this, globalThis.interceptor);
    registrations.push({ event, handler });
    const subscription = {
      dispose() {
        subscriptions.push(this);
      },
    };
    return subscription;
  },
};
const bytes = new Uint8Array([0, 127, 255]).buffer;
const patch = { source: { kind: 'bytes', bytes }, initialData: null };
const handler = (_event, chain) => chain.finalize(patch);
const subscription = interceptor.on('view.loadTemplate', handler);
assert.deepEqual(registrations, [{ event: 'view.loadTemplate', handler }]);
subscription.dispose();
assert.equal(subscriptions[0], subscription);
// Forward callbacks without JSON encoding, wrapping, or altering patch values.
assert.equal(
  registrations[0].handler({}, { finalize: (value) => value }),
  patch
);
const update = (_event, chain) => chain.next({ updateData: null });
const mock = (_event, chain) => chain.mock({ returnValue: undefined });
interceptor.on('view.updateMetaData', update);
interceptor.on('jsb.call', mock);
assert.equal(registrations[1].handler, update);
assert.equal(registrations[2].handler, mock);

const observer = () => {};
globalThis.interceptor = {
  on(...args) {
    assert.equal(this, globalThis.interceptor);
    assert.deepEqual(args, ['jsb.call', mock, { priority: -0.5 }]);
    return subscription;
  },
  observe(...args) {
    assert.equal(this, globalThis.interceptor);
    assert.deepEqual(args, ['jsb.call', observer, { priority: 'low' }]);
    return subscription;
  },
};
assert.equal(interceptor.on('jsb.call', mock, { priority: -0.5 }), subscription);
assert.equal(interceptor.observe('jsb.call', observer, { priority: 'low' }), subscription);

// Only the requested capability is required, and replacement is seen next call.
for (const [name, run] of Object.entries(runners)) {
  const pending = Promise.resolve({ ok: true });
  let called = false;
  const task = () => 42;
  globalThis.__hostScriptThread = {
    [name](source, url) {
      called = true;
      assert.equal(this, globalThis.__hostScriptThread);
      assert.equal(source, task);
      assert.equal(url, 'host-script://consumer.js');
      return pending;
    },
  };
  assert.equal(run(task, 'host-script://consumer.js'), pending);
  assert.equal(called, true);
  globalThis.__hostScriptThread = {
    [name](source, url) {
      assert.equal(source, 'globalThis.value = 42;');
      assert.equal(url, undefined);
      return Promise.resolve(42);
    },
  };
  assert.equal(await run('globalThis.value = 42;'), 42);
  globalThis.__hostScriptThread = {
    [name]() {
      return Promise.reject(nativeError);
    },
  };
  await assert.rejects(run(task), (e) => e === nativeError);
  // Synchronous native throws (such as after detach) gain INVALID_STATE.
  globalThis.__hostScriptThread = {
    [name]() {
      throw nativeError;
    },
  };
  await assert.rejects(
    run(task),
    (e) =>
      e.code === 'INVALID_STATE' &&
      e.message === nativeError.message &&
      e.cause === nativeError
  );
  const codedError = Object.assign(new Error('coded'), { code: 'UNSUPPORTED' });
  globalThis.__hostScriptThread = {
    [name]() {
      throw codedError;
    },
  };
  await assert.rejects(run(task), (e) => e === codedError);
}
delete globalThis.interceptor;
delete globalThis.__hostScriptThread;
assert.throws(() => interceptor.on('view.created', () => {}), {
  code: 'UNSUPPORTED',
});
await assert.rejects(runOnUIThread('void 0;'), { code: 'UNSUPPORTED' });
