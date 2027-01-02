// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

/**
 * The Lynx config to set.
 *
 * @public
 */

export interface Config {
  /**
   * Decodes a page-level desktop mouse-event compatibility switch intended for W3C-aligned semantics on macOS and Windows. Runtime behavior depends on downstream desktop event handling consuming the stored PageConfig value.
   *
   * @ClayMacOS
   * @ClayWindows
   *
   * Since: LynxSDK 3.8
   *
   * @defaultValue false
   */
  alignMouseEventWithW3C?: boolean;

  /**
   * Controls iOS long-press recognition after scroll gestures. When enabled, Lynx requires long press to wait for a decelerating scroll view pan recognizer to fail, suppressing long press during inertial scrolling.
   *
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  disableLongpressAfterScroll?: boolean;

  /**
   * Controls whether Android turns on the helper-based Lynx accessibility path for the page. When enabled, LynxAccessibilityWrapper initializes the accessibility helper and a11y-id based lookup path; when disabled, runtime falls back to the default or delegate-based accessibility behavior.
   *
   * @Android
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  enableA11y?: boolean;

  /**
   * Controls the default accessibility-element status for Android Lynx views. When enabled, views whose own a11y status is default inherit important-for-accessibility behavior from page config; when disabled, those views stay out of the default accessibility tree unless explicitly marked.
   *
   * @Android
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue true
   */
  enableAccessibilityElement?: boolean;

  /**
   * Controls whether the style system applies the CSS inheritance path during style propagation. When enabled, Fiber style propagation and inherited-property updates respect CSS inheritance; when disabled, inherited style propagation stays off.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  enableCSSInheritance?: boolean;

  /**
   * Controls whether runtime treats inline style values as CSS variables and resolves them through the inline-variable path. When enabled, decoded page config turns on inline CSS variable support for runtime CSS readers and style resolution; when disabled, inline style values are handled as ordinary static styles. If the field is omitted, the setting can still be driven by native or settings fallback.
   *
   * @Android
   * @iOS
   * @Harmony
   *
   * Since: LynxSDK 3.6
   *
   * @defaultValue false
   */
  enableCSSInlineVariables?: boolean;

  /**
   * Controls unified CSS rule support in template CSS encoding and decoding. When enabled, CSS rules such as style, media, supports, keyframes, font-face, and layer rules are parsed and decoded through the unified rule path.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 4.0
   *
   * @defaultValue false
   */
  enableCSSRule?: boolean;

  /**
   * Controls whether iOS multi-finger touch handling ends only after the last finger is lifted. When enabled, the touch recognizer reports ended or cancelled when the final finger leaves; when disabled, the legacy earlier-ending behavior remains.
   *
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  enableEndGestureAtLastFingerUp?: boolean;

  /**
   * Controls whether runtime uses the refactored event-listener and dispatch path. When enabled, element decode, Radon event processing, and touch dispatch use the newer listener registration flow that supports rebinding and interception; when disabled, runtime stays on the legacy event hookup path. If the field is omitted, decoder falls back to the settings source.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.5
   *
   * @defaultValue false
   */
  enableEventHandleRefactor?: boolean;

  /**
   * Controls whether touches on the root area can pass through the Lynx page instead of being consumed by Lynx. When enabled, root touch dispatch returns false and overlay or host views underneath can receive the event; when disabled, Lynx keeps normal touch consumption.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  enableEventThrough?: boolean;

  /**
   * Controls whether descendants whose event-through value is undefined can inherit event-through from the page node. When disabled, event-through inheritance stops before the page node to preserve the legacy behavior.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 4.3
   *
   * @defaultValue false
   */
  enableEventThroughInheritFromPage?: boolean;

  /**
   * Controls standard HTTP streaming support for the Lynx Fetch API. When enabled through page or native config, Fetch requests use the standard streaming response path; when disabled or unset, Fetch keeps the non-standard streaming fallback unless a legacy streaming flag is present.
   *
   * @Android
   * @iOS
   *
   * Since: LynxSDK 3.7
   *
   * @defaultValue undefined
   */
  enableFetchAPIStandardStreaming?: boolean;

  /**
   * Controls the newer fixed-position layout path. When enabled, fixed nodes participate in the new fixed layout and container insertion logic; when disabled, fixed elements keep the legacy positioning behavior unless unified fixed behavior is enabled.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  enableFixedNew?: boolean;

  /**
   * When enabled, flex-basis defaults to 0% instead of 0 when omitted in flex shorthand, matching web browser behavior.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.8
   *
   * @defaultValue false
   */
  enableFlexBasisZeroPercent?: boolean;

  /**
   * Controls whether the CSS parser accepts grid-column and grid-row shorthand syntax. When enabled, grid shorthand handlers parse placement shorthands into style values; when disabled, those shorthand declarations are rejected.
   *
   * @Android
   * @iOS
   * @Harmony
   *
   * Since: LynxSDK 3.9
   *
   * @defaultValue false
   */
  enableGridPlacementShorthands?: boolean;

  /**
   * Controls the first IntersectionObserver notification. When enabled, the current intersection ratio must differ from initialRatio and reach at least one configured threshold, including zero when the threshold is zero. When disabled, the first notification requires an intersection ratio strictly greater than initialRatio. Later notifications keep the threshold-crossing behavior.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 4.5
   *
   * @defaultValue false
   */
  enableIntersectionObserverInitialRatioCompatibility?: boolean;

  /**
   * Controls whether JS binding APIs surface binding failures as JS exceptions. When enabled, the runtime bundle turns on throw-exception behavior for JSI bindings; when disabled, bindings keep the older non-throwing behavior.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  enableJsBindingApiThrowException?: boolean;

  /**
   * Controls whether layout-only nodes are excluded as hit-test targets in Fragment Layer Render while their non-layout-only descendants remain eligible. When disabled, layout-only nodes keep the existing PlatformEventTarget hit-test behavior.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 4.0
   *
   * @defaultValue false
   */
  enableLayoutOnlyEventThrough?: boolean;

  /**
   * Controls whether list nodes are created through the newer Radon diff list architecture. When enabled, renderer functions can build RadonDiffListNode2 and decoder falls back to the settings value if the page omits it; when disabled, runtime keeps the older list architecture.
   *
   * @Android
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  enableListNewArchitecture?: boolean;

  /**
   * Controls whether dragging scrollable content with a mouse scrolls the container on Clay platforms. When disabled, mouse wheel and scrollbar scrolling remain available. For target SDK 4.3 and above, the default override is disabled.
   *
   * @ClayAndroid
   * @ClayIOS
   * @ClayMacOS
   * @ClayWindows
   *
   * Since: LynxSDK 4.3
   *
   * @defaultValue true
   */
  enableMouseDragScroll?: boolean;

  /**
   * Controls whether Lynx touch events carry multi-finger state instead of collapsing to single-touch behavior. When enabled, touch events include information for multiple active fingers; when disabled, runtime keeps the single-touch event model.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  enableMultiTouch?: boolean;

  /**
   * Controls whether list rendering prefers the native C++ list implementation instead of the older platform list path. When enabled, list elements resolve to native-list mode in shell or page config; when disabled, runtime keeps the legacy platform implementation. When unset, native config can still decide the flag.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue undefined
   */
  enableNativeList?: boolean;

  /**
   * Controls whether runtime enables the new gesture arena and handler integration instead of the legacy touch-only gesture path. When enabled, platform UI owners initialize new gesture handlers and Radon or Fiber gesture updates take the new path; when disabled, scrolling and touch handling keep the legacy behavior.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  enableNewGesture?: boolean;

  /**
   * Controls whether iOS uses the newer transform-origin calculation for transforms and background positioning. When enabled, `LynxUI`, `LynxConverter+Transform`, and background handling use the new origin algorithm; when disabled, iOS keeps the legacy transform-origin math. From target SDK 2.6 onward, the default override is enabled.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue true
   */
  enableNewTransformOrigin?: boolean;

  /**
   * Controls CSS parser handling for numeric flex shorthand input. When enabled, numeric flex values preserve integer-style parsing; when disabled, numeric flex shorthand keeps the legacy numeric parsing behavior.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.8
   *
   * @defaultValue false
   */
  enableParseIntFlex?: boolean;

  /**
   * Enables exclusive platform touch ownership and platform lifecycle and focus notifications for an Android, iOS, or HarmonyOS Fragment Layer Rendering page. This setting is fixed when the page is initialized. When enabled, the Page receives standard touch events with raw-input metadata and named CustomEvents for lifecycle and focus changes. When disabled, the page keeps ordinary platform touch handling. Adding or removing event listeners does not change this setting.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 4.5
   *
   * @defaultValue false
   */
  enableRawInput?: boolean;

  /**
   * Controls whether reload patching triggers the LynxUI onNodeReload lifecycle on affected elements. When enabled, refresh patching walks reloaded elements and calls onNodeReload; when disabled, reload updates skip that lifecycle callback.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  enableReloadLifecycle?: boolean;

  /**
   * Controls whether iOS Lynx tap gestures can fire at the same time as outer native tap gestures. When enabled, LynxTap and host tap gestures are allowed to recognize together; when disabled, Lynx keeps the default mutual-exclusion behavior.
   *
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  enableSimultaneousTap?: boolean;

  /**
   * Controls whether platform text renderers treat text overflow as visible instead of clipping to bounds. When enabled, page config forwards the flag to platform text contexts and iOS or Harmony text rendering allows visible overflow; when disabled, text keeps the older clipped overflow behavior. From target SDK 2.8 onward, the default override is enabled.
   *
   * @Android
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  enableTextOverflow?: boolean;

  /**
   * Controls whether touch event coordinates account for element transforms. When enabled, Lynx and Canvas touch dispatch convert root touch points into the transformed target view coordinate space; when disabled, touch positions keep the legacy untransformed calculation.
   *
   * @Android
   * @Harmony
   *
   * Since: LynxSDK 3.6
   *
   * @defaultValue false
   */
  enableTransformedTouchPosition?: boolean;

  /**
   * Uses web defaults for background and mask layers, including layers without an image. Backgrounds use padding-box for positioning and border-box for clipping. Masks use border-box for both. Explicit box values take precedence. Supports edge offsets and validates image lists, positions and sizes. Enabled by default for targetSdkVersion 4.7 and later.
   *
   * @Android
   * @iOS
   * @Harmony
   *
   * Since: LynxSDK 4.7
   *
   * @defaultValue false
   */
  enableWebBackgroundAndMaskParsing?: boolean;

  /**
   * Allows page fetchBundle calls to invoke the resource fetcher without an extra I/O thread dispatch. A cached bundle may complete inline. Cache misses can still complete asynchronously.
   *
   * @Android
   * @iOS
   *
   * Since: LynxSDK 4.3
   *
   * @defaultValue false
   */
  fetchBundleInCurrentThread?: boolean;

  /**
   * Controls whether font scale applies only to `sp` units. When enabled, non-sp font-relevant lengths use a font scale of 1 while `sp` values keep font-scale behavior; when disabled, font scale can affect broader text sizing.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  fontScaleEffectiveOnlyOnSp?: boolean;

  /**
   * Controls whether Android text measurement includes the font's top and bottom padding. When enabled, page config forwards `includeFontPadding` to text shadow nodes and text height or vertical centering includes font padding; when disabled, text metrics exclude that padding. When omitted, Android falls back to the historical SDK-based default (`true` for 2.4 <= target SDK < 2.9).
   *
   * @Android
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  includeFontPadding?: boolean;

  /**
   * Controls the Android PageConfig flag returned by `useRelativeKeyboardHeightApi()` for keyboard height callbacks. When enabled, keyboard APIs can report height relative to the Lynx view bottom to handle decor-view offset changes; when disabled, callbacks keep the default height semantics.
   *
   * @Android
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  keyboardCallbackPassRelativeHeight?: boolean;

  /**
   * Controls the platform long-press timeout before Lynx fires a `longpress` event. Smaller values make long-press recognition fire sooner, while the default or negative handling keeps the platform timeout behavior.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue undefined
   */
  longPressDuration?: number;

  /**
   * Controls the preferred frame-rate mode requested for animation-driven frame callbacks. `ElementManager` forwards this string to `ElementVsyncProxy`, so values such as `high`, `low`, or `auto` change the vsync cadence used while CSS animations request frames.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue "auto"
   */
  preferredFps?: string;

  /**
   * Controls whether descendant selectors are allowed to cross component scope boundaries during style resolution. When enabled, `AttributeHolder` and `StyleResolver` stop constraining descendant selectors to the current component scope; when disabled, descendant selectors only match inside the component scope. In Fiber, manual decode keeps the default off unless explicitly set.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue true
   */
  removeDescendantSelectorScope?: boolean;

  /**
   * Controls the movement threshold used by platform gesture recognizers before a tap is canceled. When pointer movement exceeds this distance, Android or Harmony tap handling no longer treats the interaction as a tap; smaller movement keeps the tap path eligible.
   *
   * @Android
   * @Harmony
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue "50px"
   */
  tapSlop?: string;

  /**
   * Controls whether `vw` and `vh` values use the unified viewport calculation path across layout and dynamic style updates. When enabled, Fiber elements and dynamic CSS updates recompute viewport units from the current viewport consistently; when disabled, some properties keep the older behavior. From target SDK 2.3 onward, the default override is enabled.
   *
   * @Android
   * @Harmony
   * @iOS
   *
   * Since: LynxSDK 3.2
   *
   * @defaultValue false
   */
  unifyVWVHBehavior?: boolean;
}
