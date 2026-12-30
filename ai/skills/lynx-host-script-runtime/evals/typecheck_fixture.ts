// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

/// <reference path="../references/typings/hsr-runtime.d.ts" />

import type {
  HostScriptErrorCode,
  HostScriptJsbCallEvent,
  HostScriptRuntimeErrorCode,
  HostScriptThread,
  HsrCdpErrorCode,
  HsrCdpEvaluateParams,
  HsrCdpEvaluateResult,
  HsrCdpLoadScriptParams,
  HsrCdpMessageReceivedEvent,
  LynxUpdateMeta,
  LynxView,
} from '../references/typings/hsr-runtime.d.ts';

declare const UpdateMetaCtor: typeof LynxUpdateMeta;

// 1. Thread bindings & runOn*Thread overloads
const currentThread: HostScriptThread = __hostScriptThread.thread;
void currentThread;

const pUi: Promise<string> = runOnUIThread(() => __hostScriptThread.thread);
const pBts: Promise<number> = runOnBackgroundThread(() => 42, 'hsr://bts.js');
const pMts: Promise<unknown> = runOnMainThread(
  'globalThis.__mtsReady = true; globalThis.__hostScriptThread.thread;',
  'hsr://mts.js'
);
void [pUi, pBts, pMts];

// @ts-expect-error async function result rejected by HostScriptUnsupportedResult
void runOnUIThread(async () => 1);
// @ts-expect-error function return rejected
void runOnUIThread(() => () => 1);
// @ts-expect-error symbol return rejected
void runOnUIThread(() => Symbol('x'));
// @ts-expect-error bigint return rejected
void runOnUIThread(() => 1n);

// 2. Timers & local resources
const tid: number = setTimeout((tag: string) => void tag, 10, 'ok');
clearTimeout(tid);

const pText: Promise<string> = resources.readText('plan.json');
const pBytes: Promise<ArrayBuffer> = resources.readBytes('card.tasm');
void [pText, pBytes];

// 3. Synchronous lynxViews & LynxView proxy API
const liveList: LynxView[] = lynxViews.list();
const byId: LynxView | null = lynxViews.get('1');
const bySid: LynxView | null = lynxViews.getByDebugRouterSessionId(6);
void [liveList, byId];

if (bySid && bySid.available) {
  const ok1: boolean = bySid.loadURL('https://example.com/a.js', {
    data: { k: 1 },
    globalProps: { g: true },
  });
  const ok2: boolean = bySid.loadTemplate({
    template: new ArrayBuffer(8),
    url: 'https://example.com/b.js',
    initialData: { a: 1 },
    readOnly: false,
  });
  const ok3: boolean = bySid.updateMetaData({ updateData: { a: 2 } });
  // @ts-expect-error empty object rejected at compile time (must provide updateData or globalProps)
  bySid.updateMetaData({});
  const ok4: boolean = bySid.updateMetaData(
    new UpdateMetaCtor({ globalProps: { theme: 'dark' } })
  );
  const ok5: boolean = bySid.updateViewport({
    width: 0x40000000 | 720 | 0,
    height: 0x80000000 | 1280 | 0,
    needLayout: true,
  });
  const ok6: boolean = bySid.sendGlobalEvent('ev', { a: 1 }, 'raw');
  const ok7: boolean = bySid.reloadTemplate({ data: { r: 1 } });
  const ok8: boolean = bySid.loadSSR({
    data: new ArrayBuffer(4),
    url: 'https://example.com/ssr',
  });
  const ok9: boolean = bySid.hydrateSSR({
    data: new ArrayBuffer(4),
    url: 'https://example.com/ssr',
  });
  // @ts-expect-error View binary inputs require the buffer itself
  bySid.loadTemplate({ template: new Uint8Array(4), url: 'a' });
  // @ts-expect-error SSR uses the same buffer contract
  bySid.loadSSR({ data: new Uint8Array(4), url: 'a' });
  const onError = (code: number, message: string) => void [code, message];
  bySid
    .on('firstScreen', () => {})
    .on('error', onError)
    .off('error', onError);
  void [ok1, ok2, ok3, ok4, ok5, ok6, ok7, ok8, ok9];
}

// 4. All 10 interceptor events
const sCreated = interceptor.on('view.created', (v) => {
  void v.viewId;
});

interceptor
  .observe(
    'jsb.call',
    (event, view) => {
      event.args.slice();
      view?.viewId.toUpperCase();
    },
    { priority: 'low' }
  )
  .dispose();
declare const jsbEvent: 'jsb.call' | 'jsb.result';
interceptor.observe(jsbEvent, (event) => void event.module);
// @ts-expect-error A result event has no args.
interceptor.observe(jsbEvent, (event: HostScriptJsbCallEvent) =>
  event.args.slice()
);
interceptor.on('view.created', () => {}, { priority: -0.5 }).dispose();
// @ts-expect-error Unknown priority preset.
interceptor.on('view.created', () => {}, { priority: 'first' });
// @ts-expect-error view.created does not accept replay options.
interceptor.on('view.created', (v: LynxView) => void v, { replay: false });

const sCreate = interceptor.on('view.create', (ev, chain, v) => {
  const _nullCheck: null = v;
  void _nullCheck;
  const d: number | undefined = ev.request.density;
  void d;
  return chain.finalize({
    fontScale: 1.1,
    lynxViewConfig: { flag: '1' },
    deviceScreenSize: ev.request.deviceScreenSize,
  });
});

const sLoad = interceptor.on('view.loadTemplate', (ev, chain) => {
  if (ev.origin === 'host-script') return chain.next();
  // @ts-expect-error next() accepts only load template patch fields
  chain.next({ unknown: true });
  if (ev.request.source.kind === 'bundle') {
    return chain.finalize({
      url: 'hsr://local/card.js',
      source: { kind: 'bytes', bytes: new ArrayBuffer(4) },
      initialData: { patched: true },
    });
  }
  return chain.finalize({ source: ev.request.source });
});

interceptor.on('view.loadTemplate', (_ev, chain) =>
  // @ts-expect-error fabricated bundle descriptor is rejected by unique symbol brand
  chain.finalize({ source: { kind: 'bundle' } })
);

interceptor.on('view.loadTemplate', (_ev, chain) =>
  // @ts-expect-error TypedArray is not accepted where ArrayBuffer is required
  chain.finalize({ source: { kind: 'bytes', bytes: new Uint8Array(4) } })
);

const sMeta = interceptor.on('view.updateMetaData', (ev, chain) => {
  if (ev.origin !== 'host') return chain.next();
  // @ts-expect-error TypedArrays are also invalid inside copyable data
  chain.finalize({ updateData: { bytes: new Uint8Array(4) } });
  return chain.finalize({ updateData: null, globalProps: { ok: true } });
});

const sVp = interceptor.on('view.updateViewport', (ev, chain) => {
  void ev.request.width;
  return chain.finalize({ width: 0x40000000 | 540 | 0 });
});

const sRes = interceptor.on('resource.fetch', (ev, chain) => {
  // @ts-expect-error A resource mock cannot take a TypedArray
  chain.mock({ bytes: new Uint8Array(4) });
  // @ts-expect-error DataView is a view over a buffer
  chain.mock({ bytes: new DataView(new ArrayBuffer(4)) });
  // @ts-expect-error The runtime rejects SharedArrayBuffer
  chain.mock({ bytes: new SharedArrayBuffer(4) });
  if (ev.resourceType === 'externalJs') {
    const bytes = new Uint8Array([1, 2, 3]).subarray(1);
    return chain.mock({ bytes: Uint8Array.from(bytes).buffer });
  }
  if (ev.resourceType === 'frame') {
    return chain.finalize({ url: 'https://example.com/frame.js' });
  }
  return chain.next();
});

const sCall = interceptor.on('jsb.call', (ev, chain) => {
  if (ev.missingModule) {
    chain.mock({ returnValue: 1, callbacks: undefined });
    chain.mock({ returnValue: undefined, callbacks: undefined });
    return chain.mock({
      returnValue: { ok: true },
      callbacks: ev.callbackIndices.map((argumentIndex) =>
        Promise.resolve({ argumentIndex, args: [{ code: 1 }] })
      ),
    });
  }
  return chain.next({ method: ev.method, args: ev.args, context: { t: 1 } });
});

const sResolve = interceptor.on('jsb.resolveModule', (ev, chain) => {
  if (ev.module !== 'ReplayMod') return chain.next();
  // @ts-expect-error Module resolution has no patchable request fields.
  chain.next({ module: 'other' });
  return chain.mock({ methods: ['call'] });
});

const sResult = interceptor.on('jsb.result', (ev, chain) => {
  const isMocked: true | undefined = ev.mocked;
  const isMissingModule: true | undefined = ev.missingModule;
  void [isMocked, isMissingModule];
  return chain.next({ value: undefined });
});

const sCb = interceptor.on('jsb.callback', (ev, chain) => {
  const isMocked: true | undefined = ev.mocked;
  const isMissingModule: true | undefined = ev.missingModule;
  void [isMocked, isMissingModule];
  return Promise.resolve(chain.next({ args: ev.args }));
});

// @ts-expect-error unknown event name rejected
interceptor.on('view.unknown', () => {});

void [
  sCreated,
  sCreate,
  sLoad,
  sMeta,
  sVp,
  sRes,
  sCall,
  sResolve,
  sResult,
  sCb,
];

// 5. Ensure internal framework & Java SPI symbols are intentionally absent
// @ts-expect-error hsrFramework is intentionally omitted from user-facing .d.ts
void globalThis.hsrFramework;
// @ts-expect-error HostScriptPlatformHooks is not exposed to JS scripts
void globalThis.HostScriptPlatformHooks;

// 6. Global CDP wire types & error codes
const loadParams: HsrCdpLoadScriptParams = {
  thread: 'ui',
  source: { type: 'inline', script: '' },
};
const evalParams: HsrCdpEvaluateParams = { thread: 'bts', expression: '' };
const evalRes: HsrCdpEvaluateResult = { valueType: 'undefined' };
const pushEv: HsrCdpMessageReceivedEvent = { message: '{}' };
const jsErr: HostScriptErrorCode = 'INVALID_ARGUMENT';
const cdpErr: HsrCdpErrorCode = 'HSR_LOAD_IN_PROGRESS';
const rtErr: HostScriptRuntimeErrorCode = 'ASYNC_RESULT_UNSUPPORTED';
void [loadParams, evalParams, evalRes, pushEv, jsErr, cdpErr, rtErr];
