// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import {
  hsrFramework,
  interceptor,
  LynxUpdateMeta,
  runOnBackgroundThread,
  runOnMainThread,
  runOnUIThread,
} from '@lynx-js/host-script';
import type {
  HostScriptErrorCode,
  HostScriptJsbCallEvent,
  HsrFrameworkViewCounts,
  HsrFrameworkViewRecord,
  HsrFrameworkViewSummary,
  LynxTemplateData,
  LynxView,
} from '@lynx-js/host-script';

const data: LynxTemplateData = { count: 1 };
const code: HostScriptErrorCode = 'INVALID_ARGUMENT';
void code;
function useView(view: LynxView) {
  const accepted: boolean = view.loadURL('https://example.com/main.bundle', {
    data,
  });
  void accepted;
  view.updateMetaData(new LynxUpdateMeta({ updateData: data }));
  view.updateMetaData({ globalProps: data });
  view.on('error', (code, message) => {
    code.toFixed();
    message.toUpperCase();
  });
  // @ts-expect-error Page data must be an object.
  view.updateMetaData({ updateData: 'invalid' });
  // @ts-expect-error Page operations return acceptance, not completion promises.
  const completion: Promise<void> = view.reloadTemplate({ data });
  void completion;
}
// @ts-expect-error The View-bound entry was removed.
import('@lynx-js/host-script').then(({ defineHostScript }) => defineHostScript);
// @ts-expect-error LynxTemplateData has no runtime constructor.
new LynxTemplateData({});

// The main entry does not implicitly declare process globals.
// @ts-expect-error Native global declarations are opt-in.
globalThis.interceptor;

const result: Promise<number> = runOnMainThread(() => 42);
const background: Promise<{ ok: boolean }> = runOnBackgroundThread(() => ({
  ok: true,
}));
const sourceResult: Promise<unknown> = runOnUIThread(
  '1 + 1',
  'host-script://test.js'
);
void [result, background, sourceResult];
// @ts-expect-error Thread functions must be synchronous.
runOnUIThread(async () => 42);
// @ts-expect-error Ordinary functions returning promises are also unsupported.
runOnMainThread(() => Promise.resolve(42));
// @ts-expect-error Thread tasks take no arguments.
runOnBackgroundThread((value: number) => value);
// @ts-expect-error Generator functions are not ordinary functions.
runOnUIThread(function* () {
  yield 1;
});
// @ts-expect-error Functions cannot be JSON-encoded across contexts.
runOnUIThread(() => () => 1);
// @ts-expect-error BigInt cannot be JSON-encoded across contexts.
runOnUIThread(() => BigInt(1));

const savedViews = new Map<string, LynxView>();
interceptor
  .on('view.created', (lynxView) => {
    savedViews.set(lynxView.viewId, lynxView);
    useView(lynxView);
    lynxView.url.toUpperCase();
    const available: boolean = lynxView.available;
    void available;
    lynxView.on('destroyed', () => savedViews.delete(lynxView.viewId));
    // @ts-expect-error Interceptor Views are already bound; there is no ready event.
    lynxView.on('ready', () => {});
    // @ts-expect-error Interceptor Views have no binding promise.
    void lynxView.ready;
  })
  .dispose();
interceptor.observe('view.created', useView, { priority: 'low' }).dispose();
interceptor.observe('jsb.call', (event, view) => {
  event.module.toUpperCase();
  view?.viewId.toUpperCase();
  // @ts-expect-error Observers do not receive a decision chain.
  view?.proceed();
}, { priority: 0.5 });
declare const jsbEvent: 'jsb.call' | 'jsb.result';
interceptor.observe(jsbEvent, event => void event.module);
// @ts-expect-error The event may be jsb.result, which has no args.
interceptor.observe(jsbEvent, (event: HostScriptJsbCallEvent) => event.args.slice());
interceptor.observe('view.create', (_, view) => {
  const beforeCreation: null = view;
  void beforeCreation;
});
interceptor.on('view.created', useView, { priority: 'high' }).dispose();
interceptor.on('view.created', useView, { priority: -0.5 }).dispose();
// @ts-expect-error Priority belongs in the options object.
interceptor.on('view.created', useView, 0);
// @ts-expect-error Unknown priority preset.
interceptor.on('view.created', useView, { priority: 'urgent' });
interceptor.on('view.loadTemplate', ({ request, viewId, origin }, chain, view) => {
  viewId.toUpperCase();
  if (origin === 'host-script') return chain.proceed();
  // @ts-expect-error Origins are either host or host-script.
  if (origin === 'page') return chain.proceed();
  // @ts-expect-error Render-only events have no proxy.
  view.sendGlobalEvent('loading');
  view?.sendGlobalEvent('loading', { url: request.url });
  if (request.source.kind === 'bytes') request.source.size?.toFixed();
  chain.next({ source: request.source });
  // @ts-expect-error A load patch cannot change the viewport.
  chain.next({ width: 20 });
  chain.finalize({ source: request.source });
  chain.proceed({
    source: { kind: 'url' },
    url: 'https://example.com/next.bundle',
  });
  // @ts-expect-error Load interception has no mock action.
  chain.mock({});
  // @ts-expect-error Template replacement requires ArrayBuffer, not a number array.
  chain.proceed({ source: { kind: 'bytes', bytes: [1] } });
  const sized = new ArrayBuffer(1);
  // @ts-expect-error A bytes replacement carries bytes, not a size.
  chain.proceed({ source: { kind: 'bytes', bytes: sized, size: 1 } });
  // @ts-expect-error A bytes replacement requires bytes.
  chain.proceed({ source: { kind: 'bytes' } });
  // @ts-expect-error New buffer descriptors cannot create native sources.
  chain.proceed({ source: { kind: 'buffer' } });
  // @ts-expect-error A URL replacement carries only its kind.
  chain.proceed({ source: { kind: 'url', size: 1 } });
  // @ts-expect-error Patch data must be copyable.
  chain.proceed({ initialData: { at: new Date() } });
  // @ts-expect-error Patch data cannot contain functions.
  chain.proceed({ globalProps: { callback: () => {} } });
  chain.proceed(undefined);
  chain.proceed({ initialData: { ...request.initialData, debug: true } });
  chain.next(undefined);
  chain.next({ globalProps: { debugFlag: 1 } });
  // @ts-expect-error Incremental next() patches enforce the same field types.
  chain.next({ unknown: true });
  // @ts-expect-error Builder configuration is not patchable.
  chain.proceed({ lynxViewConfig: {} });
  return chain.proceed({
    source: { kind: 'bytes', bytes: new ArrayBuffer(1) },
    initialData: null,
    globalProps: { theme: 'dark' },
  });
});
interceptor.on('view.updateMetaData', ({ request }, chain) => {
  void request.updateData;
  return chain.finalize({ updateData: null, globalProps: { count: 1 } });
});
interceptor.on('jsb.call', (event, chain, lynxView) => {
  event.viewId.toUpperCase();
  event.viewURL.toUpperCase();
  // @ts-expect-error The current page URL snapshot is read-only.
  event.viewURL = 'https://example.com/other';
  if (lynxView) savedViews.set(lynxView.viewId, lynxView);
  event.invocationId.toUpperCase();
  event.module.toUpperCase();
  event.method.toUpperCase();
  event.opaqueIndices.map((index) => index.toFixed());
  chain.proceed({ args: event.args });
  // @ts-expect-error A JSB call cannot set result fields.
  chain.finalize({ value: 1 });
  chain.next({ method: 'v2', args: event.args, context: { trace: 1 } });
  chain.mock({ returnValue: 1, callbacks: undefined });
  chain.mock({ returnValue: undefined, callbacks: undefined });
  return chain.mock({
    returnValue: null,
    callbacks: event.callbackIndices.map((argumentIndex) => ({
      argumentIndex,
      args: [{ ok: true }],
    })),
  });
});
interceptor.on('jsb.result', ({ value, mocked, missingModule }, chain) => {
  const isMocked: true | undefined = mocked;
  const isMissingModule: true | undefined = missingModule;
  void [isMocked, isMissingModule];
  // @ts-expect-error Result interception has no mock action.
  chain.mock({});
  return chain.next({ value });
});
interceptor.on(
  'jsb.callback',
  async ({ argumentIndex, args, mocked, missingModule }, chain) => {
    const isMocked: true | undefined = mocked;
    const isMissingModule: true | undefined = missingModule;
    void [isMocked, isMissingModule];
    argumentIndex.toFixed();
    return chain.next({ args });
  }
);
interceptor.on('jsb.resolveModule', (event, chain) => {
  if (event.module === 'other') return chain.next();
  if (event.module === 'native') return chain.finalize();
  // @ts-expect-error Module resolution has no patchable request fields.
  chain.next({ module: 'other' });
  return chain.mock({ methods: ['ping'] });
});
// @ts-expect-error Decisions must be synchronous.
interceptor.on('view.updateMetaData', async (_event, chain) => chain.proceed());
// @ts-expect-error Returning undefined is not a proceed decision.
interceptor.on('jsb.call', () => {});
interceptor.on('view.create', ({ viewURL, request }, chain, lynxView) => {
  viewURL.toUpperCase();
  const none: null = lynxView;
  void none;
  request.deviceScreenSize?.width.toFixed();
  // @ts-expect-error The request is read-only.
  request.threadStrategy = 3;
  return chain.proceed({
    ...request,
    threadStrategy: 3,
    presetMeasuredSpec: { width: 0x400002d0, height: -2147482368 },
    lynxViewConfig: { platform_config: '{}' },
  });
});
// @ts-expect-error Creation patches have no mock action.
interceptor.on('view.create', (_event, chain) => chain.mock({}));
interceptor.on('view.updateViewport', ({ request }, chain) => {
  if (request.height === 0) return chain.proceed();
  // @ts-expect-error MeasureSpec values include their mode bits.
  chain.proceed({ heightMode: 'exactly' });
  return chain.proceed({ height: 0x40000640 });
});
interceptor.on('resource.fetch', (event, chain, lynxView) => {
  const { viewURL, request, resourceType } = event;
  viewURL.toUpperCase();
  if (lynxView) lynxView.url.toUpperCase();
  if (resourceType !== 'externalJs') return chain.proceed({ url: request.url });
  // @ts-expect-error A fetch answer needs bytes.
  chain.mock({});
  return chain.mock({ bytes: new ArrayBuffer(1) });
});

const summaries: HsrFrameworkViewSummary[] = hsrFramework.views.list({
  includeDestroyed: true,
  limit: 20,
});
const fullRecords: HsrFrameworkViewRecord[] = hsrFramework.views.list({
  includeDestroyed: true,
  includeLifecycle: true,
});
const singleFull: HsrFrameworkViewRecord | null = hsrFramework.views.get('1', {
  lifecycleLimit: 10,
});
const singleSummary: HsrFrameworkViewSummary | null = hsrFramework.views.get(
  '1',
  { includeLifecycle: false }
);
const bySession: HsrFrameworkViewRecord | null =
  hsrFramework.views.getByDebugRouterSessionId(1, { lifecycleLimit: 5 });
const counts: HsrFrameworkViewCounts = hsrFramework.views.count();
void [summaries, fullRecords, singleFull, singleSummary, bySession, counts];
