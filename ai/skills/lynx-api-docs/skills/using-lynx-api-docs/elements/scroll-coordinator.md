# Lynx scroll-coordinator Element

`<scroll-coordinator>` is the public native element for coordinated header and slot scrolling. Use it when a page needs a collapsible header area plus a scrollable content slot that move together.

## Structure

Use the public child tags for the authored tree:

```xml
<scroll-coordinator bindoffset="onOffset">
  <scroll-coordinator-toolbar />
  <scroll-coordinator-header />
  <scroll-coordinator-slot>
    <scroll-view />
  </scroll-coordinator-slot>
  <scroll-coordinator-slot-drag />
</scroll-coordinator>
```

The header and slot are the structural children. Keep normal page content inside `<scroll-coordinator-slot>`.

## Core Props

| Prop | Platforms | Description |
| --- | --- | --- |
| `enable-scroll` | Android, iOS, Harmony | Enables or disables coordinator scrolling |
| `scroll-enable` | iOS, Harmony | Alias for `enable-scroll`. Use `enable-scroll` across all three platforms. |
| `granularity` | Android, iOS, Harmony | Controls how often offset changes are emitted |
| `header-over-slot` | Android, iOS, Harmony | Places the header over the slot area |

## Child Props

| Prop | Child | Platforms | Description |
| --- | --- | --- | --- |
| `enable-drag` | `scroll-coordinator-slot-drag` | Android, iOS, Harmony | Enables the drag affordance |
| `experimental-consume-gesture` | `scroll-coordinator-header` | Android, Harmony | Scrolls a vertical header child first, then hands remaining scroll to the coordinator at its boundary |
| `android-consume-gesture` | `scroll-coordinator-header` | Android | Consumes gestures on the Android header path |

`experimental-consume-gesture` enables child-first scrolling on Android and Harmony. It currently defaults to `false` to limit rollout impact; it is planned to default to `true` and then be removed. On Android, set `enable-nested-scroll="true"` on the header's `<scroll-view>` for boundary handoff. This property does not affect iOS. The legacy `android-consume-gesture` property retains its interception behavior and does not enable this child-first policy.

## Platform Props

Android:

- `compat-container-popup`
- `tab-movable-enable`
- `toolbar-interaction-enable`
- `header-scrollview-enable`
- `experimental-header-slot-overflow-hit-test`
- `android-enable-touch-stop-fling`
- `android-header-over-slot`
- `android-nested-scroll-as-child`
- `android-adapt-to-empty-slot`
- `android-header-tap-slop`

`android-adapt-to-empty-slot` defaults to `false`. Set it to `true` to limit collapse at the visible boundary when the active slot is empty or cannot scroll.

iOS and Harmony:

- `bounces`
- `allow-vertical-bounce`
- `enable-scroll-bar`
- `scroll-bar-enable`

iOS:

- `refresh-mode`
- `ios-force-scroll-detach`
- `ios-scroll-view-filter`
- `ios-scroll-exclude`
- `ios-top-padding-for-native`
- `experimental-header-slot-overflow-hit-test`
- `ios-scrolls-to-top`

Harmony supports the core props and the public child tags. Set `header-over-slot` before first render on Harmony.

## Methods

| Method | Platforms | Description |
| --- | --- | --- |
| `setFoldExpanded` | Android, iOS, Harmony | Moves the coordinator to a requested unit offset |
| `scrollBy` | Android, iOS, Harmony | Scrolls by a relative offset |
| `getScrollInfo` | Android, iOS | Returns current scroll information through the callback |

## Events

| Event | Platforms | Payload |
| --- | --- | --- |
| `offset` | Android, iOS, Harmony | `offset`, `height` |

`offset` reports the current coordinator offset. `height` reports the coordinated header height.

## Usage Notes

- Use `<scroll-view>` for a plain scroll area; use `<scroll-coordinator>` when the header and slot need coordinated movement.
- Keep `scroll-coordinator-*` children in their expected roles so platform child dispatch remains predictable.
- In Clay, when layout reduces the available fold range, the coordinator clamps an out-of-range offset without moving the slot's own scroller.
- Treat Android tuning props as Android-only unless another platform is explicitly listed.
- `getScrollInfo` is not a Harmony method in the current native implementation.
