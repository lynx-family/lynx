# CHANGELOG

## 4.7.0

- Clarify that `ResponseHandler.then()` may invoke its callback before returning when the `fetchBundle()` response is already available.
- Add `experimental-enable-parallel-render` to `<frame>` on Android to run child engines in parallel and group their first UI flush. It defaults to `false`.
- Add the optional `enable-circular-layout` boolean to `<list>`. It defaults to `false` and lets single-column C++ lists wrap item indices in both directions when sticky positioning is disabled and all items are recyclable.
- Allow `whiteSpace: 'collapse'` on `<text>` to collapse consecutive ASCII whitespace on Android and iOS.
- Add `harmony-level-unique-id` to `OverlayProps` so `<overlay mode="page">` can target a page by ArkUI node ID or use the existing boolean option.
- Remove the legacy `__GlobalEvent` message type. Main-thread listeners now subscribe by the actual global event name.
- Add `accessibility-id` to locate elements by a stable identifier in Android, iOS, and Harmony UI tests. The existing `ios-platform-accessibility-id` remains supported on iOS.
- Add `justify-threshold` to `<text>` to limit extra spacing on justified lines when TextService is enabled on Android or iOS.

## 4.6.0

- Add the `experimental-optimize-waterfall-scroll-fill` boolean prop to `<list>`. When enabled, a scrolling C++ waterfall list uses the target viewport to select items to bind. It defaults to `false`.
- Add the `punctuation-trim-rule` attribute to `<text>` for configuring compression ratios per punctuation character.
- Add map camera and custom map marker props and UI methods on iOS, Android, and Harmony.
- Add independent `enable-horizontal-scroll-bar` and `enable-vertical-scroll-bar` props to `<webview>` for Android, iOS, and Harmony. Both default to `false`.
- Add the `harmony-use-foreground-filter` boolean attribute for isolating CSS filters from the backdrop on HarmonyOS API 21 and later.

## 4.5.0

- Add `text-spacing-trim` CSS typings.
- Add `lynx.pause()` and `lynx.resume()` for pausing and resuming timers, microtasks, animation frame callbacks, and animation VSync on the current page.
- Add `thread-strategy` to `<frame>` typings and declare the `FrameThreadStrategy` enum for rendering thread models.
- Add `<transfer-view>` typings with a required string `transfer-id` for Android and iOS.
- Add the Android and Harmony `experimental-consume-gesture` property to `<scroll-coordinator-header>`. It defaults to `false` to limit rollout impact and is planned to default to `true` before removal. Keep `android-consume-gesture` as a deprecated Android property.

## 4.4.2

- Add `requestTimeoutMs` to `RequestInit.lynxExtension` for configuring the Fetch request timeout in milliseconds.

## 4.4.1

- Add `lynx.performance.getMemoryUsage()` method.

## 4.4.0

- Add `experimental-use-new-update-animation` and `experimental-new-update-animation` to `<list>` typings.
- Add `bindlistanimationstart`, `bindlistanimationend`, `bindlistanimationcancel`, and `bindlistanimationupdate` typings with their event details and platform annotations.
- Add `set-soft-input-mode` to `<input>` and `<textarea>` typings.
- Add structured `MarkdownTextAttachment` typings for `text-mark-attachments`, including range, click target, background, and border styles.
- Complete missing Element property declarations with platform versions and default values.
- Add `InlineImageProps` for `<inline-image>` while preserving `NoProps` for `<inline-truncation>`.
- Add desktop PointerEvent payload fields and bindings, available when `enableEventHandleRefactor` is enabled. CSS `pointer-events` remains independent of this setting.

## 4.3.2
- Add `bindtextClick` and `MarkdownTextClickEvent` typings for `<markdown>` text attachment clicks.
- Add Clay support metadata and callback result fields for `list.scrollBy`.

## 4.3.1
- Add `ios-hide-keyboard-accessory-view` to `<webview>` typings.

## 4.3.0

- Add missing `repeat`, `altKey`, `shiftKey`, `ctrlKey`, and `metaKey` fields to `BaseKeyEvent`.
- Clarify that `android-navigation-bar-style="transparent"` requires `android-adapt-edge-to-edge={true}`.
- Add `android-overlay-scope` to `<overlay>` typings.
- Add `inputType` to the `<input>` and `<textarea>` input event typings to distinguish paste from normal input.
- Remove deprecated `experimental-recycle-sticky-item` from `<list>` typings.
- Add/Update platform support annotations for Element attributes, events, and methods.

## 4.2.2
- Add `-x-box` to the supported `display` values.

## 4.2.1
- Add `android-navigation-bar-style` to `<overlay>` typings.

## 4.2.0
- Add `box-shadow` to `transition-property` typings.
- Add Harmony support metadata for `maxSnapCount` on the `item-snap` property for `<list>`.
- Add `experimental-android-enable-new-overflow` typing for `<scroll-view>`.

## 4.1.0
- Introduce experimental `<video>` element types.
- Add `pan-intercept-direction`, `pan-intercept-scope`, `pan-intercept-gesture-class`, `pan-intercept-view-class` and `pan-intercept-view-tag` properties.
- Add `maxSnapCount` to the `item-snap` property for `<list>`.

## 4.0.0
- Introduce `<blur-view>`.
- Add missing `lynx.loadScript<T>(sectionName, { bundleName }): T` declaration on `CommonLynx`. The platform API has existed since LynxSDK 3.7; this is a types-only fix.
- Fix `ResponseHandler.then` signature: was `(info: BundleInfo) => {}`, corrected to `(callback: (info: BundleInfo) => void) => void` to match the runtime contract.
- Introduce `<webview>`.
- Add `-x-caret-gradient`, `-x-caret-width`, `-x-caret-height` and `-x-caret-radius` CSS typings.
- Add `takeContentScreenshot` method typings for `<scroll-view>`.
- Introduce `<markdown>` element types.
- Add `current-color` prop typings for `<svg>`.

## 3.9.0

- Add `startRecording` and `stopRecording` methods for lynx.
- Add `getScrollInfo` method for list.
- Introduce `<scroll-coordinator>` and related element typings.
- Add `bindmouseenter` and `bindmouseleave` typings for mouse events.
- lynx.requestResourcePrefetch support awaitComplete options.
- Introduce `<viewpager>`.
- Add `preset-width`, `preset-height`, `enable-multi-async-thread` and `bindloadmetrics` typings for `frame` element.

## 3.8.0

- Add coding skills in types folder to optimize code-gen result.
- Add memory event.
- Update `image` typings.
- Add `title-bar-view` element types.
- Add `refresh` element types.
- Add `font` type for `requestResourcePrefetch`.
- Add `-x-auto-font-size-line-ranges` CSS property.
- Add `auto-width` and `auto-height` properties for `frame` element.

## 3.7.0

### Minor Changes

- Add `experimental-search-ref-anchor-strategy` property for `<list>` element.

- Add `bindstartplay`, `bindcurrentloopcomplete` and `bindfinalloopcomplete` callback for animated image.

- Add global `getNapiLoader()` function.

- Add `<svg>` element types.

- Update `image` typings.
## 3.6.0

### Minor Changes

- Add `experimental-update-sticky-for-diff` property for list.

- Add new reporting fields for `ImageLoadEvent`

- Add `lynx.stopExposure` and `lynx.resumeExposure` APIs.

- Fix list-type to avoid incompatible type error.

- Introduce `item-key` on `list.scrollToPosition`.

- Introduce `enable-scroll-bar` property for `<textarea>` element.

- Support `bindload` on `frame` element.

- Introduce `<overlay>` element.

- Introduce `global-props` property for `<frame>` element.

## 3.5.9
- Update `list` and `list-item` typings.

## 3.5.8
- Update common typings on elements.

## 3.5.6
- The `flowIds` parameter in the Trace API supports passing an undefined value.

## 3.5.5
- Add the `pointer-events` CSS property.

## 3.5.4
- Add `event-through-active-regions`, `enable-exposure-ui-clip` properties.

## 3.5.3
- Add `harmony-scroll-edge-effect` property for scroll container.

## 3.5.2
- Add `EventSource` types.

## 3.5.1
- Add `frame` element types.

## 3.5.0

### Major Changes
- Update into Lynx3.5.

### Patch Changes

- Add a new `flowIds` subfield to the TraceOption parameter in the Trace API to support one-to-many trace associations.
- Add `pc`, `windows`, `macOS` and `Harmony` platforms to System info.
- Refactor event definitions for improved IDE compatibility.

## 3.4.11
- Fix types of `selectAll()` of `SelectorQuery`.

## 3.4.10
- Add `animate` for `MainThread.Element`

## 3.4.9
- Add more interface for `scroll-view`.

## 3.4.8
- Introduce `disabled` for input and textarea.

## 3.4.6
- fix `TextCodecHelper` defines.
- Update `fetch` defines for chunk streaming.

## 3.4.5
- Complete the documentation for image related APIs.
- Add `recyclable` property for list-item.

## 3.4.4
- Complete the documentation for text related APIs.

## 3.4.3
- Add `font-variation-settings`,`font-feature-settings` and `font-optical-sizing` CSS properties.
- Add `experimental-recycle-available-item-before-layout` and `enable-dynamic-span-count` property for list.

## 3.4.2
- And `lynx.fetchBundle` api defines.
- And `ResponseHandler` defines.

## 3.4.1

- Add the following properties: `custom-context-menu`, `custom-text-selection`, `text-selection`.
- Add the following methods: `setTextSelection`, `getTextBoundingRect`, `getSelectedText`.
- Add `bindselectionchange` event.
- Add `addFont` method.

## 3.4.0

### Major Changes

- Introduce <input> and <textarea>

## 3.3.2
- SelectorQuery FieldsParams adds query attribute
- Revert automatically generated cssTypes
- Add typing for the runtime interfaces.
- Codegen longhand and shorthand properties from css_defines
- Add `experimental-recycle-sticky-item` and `sticky-buffer-count` for list
- Add `experimental-update-sticky-for-diff` for list
- Add ReloadBundleEntry to standardize the timing of reload behavior.
- Add typing for MessageEvent.

## 3.3.1

- Codegen csstype.d.ts from css_defines
- Rename `visibleCellsAfterUpdate` to `visibleItemAfterUpdate` for `list`
- Rename `visibleCellsBeforeUpdate` to `visibleItemBeforeUpdate` for `list`

## 3.3.0

### Major Changes

- Update Types Version to 3.3.*
- Add default properties for PipelineEntry.frameworkRenderingTiming
- Add some missing typing of event props
- Add type testing for objects & methods mounted in global
- Add type testing to lynx react.JSX.IntrinsicElements
- Add some missing types of built-in element `list`
- Add some missing types of built-in element `image`
- Add more events like `LayoutChangeEvent` into `MainThread` namespace
- Add animate operate function in selectorQuery

In this commit, we add `AnimationEvent`, `TransitionEvent`, `LayoutChangeEvent`, `UIAppearanceEvent` into `MainThread` namespace.
Now you can use like this:

```
function handleLayoutChange(e: MainThread.LayoutChangeEvent) {
  // ...
}

<view
  main-thread:bindlayoutchange={handleLayoutChange}
/>
```

## 3.2.1

### Patch Changes

- Add some missing types of built-in element `list-item`
- Rename PipelineEntry.FrameworkPipelineTiming to PipelineEntry.FrameworkRenderingTiming
- Supplement the missing `lynx.onError` definition
- partially support TextEncoder/TextDecoder
- Support needVisibleItemInfo for native List
- Add prop 'ios-background-shape-layer' for iOS
- lynx.requireModule support setting timeout time

## 3.2.0

### Major Changes

- Rename @lynx-dev/types to @lynx-js/types

## 1.0.15

### Patch Changes

- Refine the related type of event

## 1.0.14

### Patch Changes

- Support nestedScrollOptions for hm

## 1.0.10

### Patch Changes

- Support lynx.queueMicrotask

## 1.0.5

### Patch Changes

- Format the error code of dynamic component with new ErrorCodeFormat

## 1.0.4

### Patch Changes

- Export common scrollEvent in type-lynx.

## 1.0.3

### Patch Changes

- Add new Trace API `lynx.performance.isProfileRecording` to minimizes the performance overhead.

## 1.0.2

### Patch Changes

- Support `inline-truncation` element.

## 1.0.1

### Major Changes

- Add all lynx public api on this packages.
