# CHANGELOG

## 0.1.10
1. [Feature] Check screenshot readiness with `waitForFrame({})` or `render --timing-policy auto`. Read engine timing with `getAllTimingInfo()` or `--timing <path>`. Timeout and cancellation return the latest available frame.

## 0.1.9
1. [BugFix] Fix missing glyphs in mixed-script screenshots by loading ICU data from `icudtl.dat` next to the native addon. On Linux, statically linked Fontconfig finds installed fallback fonts for CJK text and emoji.

## 0.1.8
1. [Feature] Support `'auto'` on either headless view dimension with optional `maxWidth` and `maxHeight` layout constraints. Use `screenshot({ withMetadata: true })` to get the PNG, pixel dimensions, logical layout size and pixel ratio together.

## 0.1.7
1. [Feature] Opt into DevTools and Perfetto independently with `LynxEnv.init({ enableDevtool, enableTrace })`. Both default to false. Set `enableDevtool: true` for CDP and DebugRouter. Set `enableTrace: true` to use `LynxEnv.startTrace` and `LynxEnv.stopTrace`.
2. [Feature] Record the initial render or preview with `--trace <path>`. Combine it with `--no-debug-router` to capture a trace without DevTools.
3. [Feature] Add the process-wide `LynxHostScript` API for loading and evaluating scripts in the BTS, MTS, and UI domains without starting a debug server. Scripts can observe live views and intercept template loads and JSB calls.
4. [BugFix] Discard timed-out template redirects and preserve the active Host Script when a replacement load times out.
5. [BugFix] Preserve the requested physical viewport size in software screenshots at fractional device pixel ratios.

## 0.1.6
1. [Feature] Register `nativeModules` on both MTS and BTS by default in `HeadlessLynxView` and `LynxTemplateRenderer`. Use `modules.<name>.threads` to restrict a module to `['mts']` or `['bts']`. Setting `enableJSRuntime: false` disables BTS and keeps MTS available.
   - MTS calls via `lynx.module(name).invoke(method, ...args)` return plain values synchronously. Host methods can invoke callbacks inline or later, independently of the return value. A returned Promise yields `undefined` synchronously and does not invoke callbacks.
   - BTS supports synchronous return values (including `Buffer`, `TypedArray`, and `ArrayBuffer`), asynchronous callbacks, and Promise rejection reporting.
2. [Feature] Support dispatching global events to the BTS runtime with `sendGlobalEvent`.
3. [Feature] Support custom `resourceFetcher` callbacks in `HeadlessLynxViewOptions` and export `LynxResourceType` for template and asset interception.
4. [Feature] Support capturing full or cropped RGBA frames with `captureFrame` on `HeadlessLynxView` and `LynxTemplateRenderer`.
5. [BugFix] Preserve `nativeModules` across DevTools reloads and discard pending callbacks from the previous page.

## 0.1.5
1. [BugFix] Restrict DebugRouter OpenCard to public `http://` and `https://` URLs by default, re-checking resolved addresses and every redirect. Pass `--allow-any-open-card-source` or `allowAnySource: true` to also load local files and loopback or private hosts.

## 0.1.4
1. [BugFix] Prevent macOS preview window crashes during close and destruction by retaining the window host through renderer shutdown and safely handling pending callbacks.

## 0.1.3
1. [Feature] Support evaluating JavaScript in a view's BTS runtime with `evaluateScript`.
2. [Feature] Support sharing a BTS runtime across views with the same non-empty `groupName`.
3. [Feature] Support synchronous local JavaScript loading from configurable `resourceRootPaths`.

## 0.1.2
1. [Feature] Support process-wide Lynx log level configuration through LynxEnv and the CLI.

## 0.1.1
1. [Feature] Set default clientInfo in node-lynx for debug router
2. [Feature] Support headless CDP input events through Input.emulateTouchFromMouseEvent.

## 0.1.0
1. [Feature] Migrate node-lynx to the embedder windowless headless renderer with Clay software rendering support.
