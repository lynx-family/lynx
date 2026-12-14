// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { BaseEvent, BaseMethod, EventHandler, Callback } from '../events';
import { StandardProps } from '../props';
import { ScrollbarProps } from './common';

/**
 * The scroll state of the list.
 * SCROLL_STATE_STOP: In an idle, settled state.
 * SCROLL_STATE_DRAGGING: Is currently being dragged by outside input such as user touch.
 * SCROLL_STATE_DECELERATE: Is currently animating to a final position triggered by fling.
 * SCROLL_STATE_ANIMATION: Is currently animating to a final position triggered by smooth scroll.
 * @Android
 * @iOS
 * @Harmony
 * @PC
 */
export enum ListScrollState {
  SCROLL_STATE_STOP = 1,
  SCROLL_STATE_DRAGGING = 2,
  SCROLL_STATE_DECELERATE = 3,
  SCROLL_STATE_ANIMATION = 4,
}

/**
 * The source of the scroll event.
 * @Android
 * @iOS
 * @Harmony
 * @PC
 */
export enum ListEventSource {
  DIFF = 0,
  LAYOUT = 1,
  SCROLL = 2,
}

/**
 * The strategy to search the reference anchor for removed on-screen children.
 * NONE: Do not search the reference anchor.
 * TO_START: Search the reference anchor to the start of the list.
 * TO_END: Search the reference anchor to the end of the list.
 * @Android
 * @iOS
 * @Harmony
 * @PC
 */
export enum ListSearchRefAnchorStrategy {
  NONE = 0,
  TO_START = 1,
  TO_END = 2,
}

export interface ListAttachedCell {
  /**
   * id of list item
   * @iOS
   * @Android
   * @Web
   * @Harmony
   * @PC
   */
  id: string;
  /**
   * item-key of list item
   * @iOS
   * @Android
   * @Web
   * @Harmony
   * @PC
   */
  itemKey: string;
  /**
   * index of list item
   * @iOS
   * @Android
   * @Web
   * @Harmony
   * @PC
   */
  index: number;
  /**
   * left position of list item relative to list, in px
   * @iOS
   * @Android
   * @Web
   * @Harmony
   * @PC
   */
  left: number;
  /**
   * top position of list item relative to list, in px
   * @iOS
   * @Android
   * @Web
   * @Harmony
   * @PC
   */
  top: number;
  /**
   * right position of list item relative to list, in px
   * @iOS
   * @Android
   * @Web
   * @Harmony
   * @PC
   */
  right: number;
  /**
   * bottom position of list item relative to list, in px
   * @iOS
   * @Android
   * @Web
   * @Harmony
   * @PC
   */
  bottom: number;
}

export interface ListScrollInfo {
  /**
   * Horizontal scroll offset since the last scroll, in px.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  deltaX: number;
  /**
   * Vertical scroll offset since the last scroll, in px.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  deltaY: number;
  /**
   * Current horizontal scroll offset, in px.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  scrollLeft: number;
  /**
   * Current vertical scroll offset, in px.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  scrollTop: number;
  /**
   * Current content area width, in px.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  scrollWidth: number;
  /**
   * Current content area height, in px.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  scrollHeight: number;
  /**
   * list width, in px.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  listWidth: number;
  /**
   * list height, in px.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  listHeight: number;
  /**
   * Source of the event.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  eventSource: ListEventSource;
  /**
   * Information of the currently rendering list items.
   * @iOS
   * @Android
   * @Harmony
   * @PC
   */
  attachedCells: ListAttachedCell[];
}

export interface ListItemInfo {
  /**
   * Height of the list item, in px.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  height: number;
  /**
   * Width of the list item, in px.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  width: number;
  /**
   * ItemKey of the list-item.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  itemKey: string;
  /**
   * When the list is running in multi-thread mode, this property indicates whether the item is currently being rendered and has not finished rendering. In this state, the item will have a default height that is the same as the list's height or an estimated height if one has been set.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  isBinding: boolean;
  /**
   * The x coordinate of the item's top-left corner, in px. The axis is based on the total length of the content rather than the visible area or screen.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  originX: number;
  /**
   * The y coordinate of the item's top-left corner, in px. The axis is based on the total length of the content rather than the visible area or screen.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  originY: number;
  /**
   * Show if the list-item is currently being updated in this layout.
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  updated: boolean;
}

export interface ListScrollStateInfo {
  /**
   * scroll state
   * @iOS
   * @Android
   * @Harmony
   * @PC
   */
  state: ListScrollState;
}

export interface ListSnapInfo {
  /**
   * The index of the node that will be paginated to.
   * @iOS
   * @Android
   * @Harmony
   */
  position: number;
  /**
   * Current scrolling left offset, in px.
   * @iOS
   * @Android
   * @Harmony
   */
  currentScrollLeft: number;
  /**
   * Current scrolling top offset, in px.
   * @iOS
   * @Android
   * @Harmony
   */
  currentScrollTop: number;
  /**
   * Snap scrolling left offset, in px.
   * @iOS
   * @Android
   * @Harmony
   */
  targetScrollLeft: number;
  /**
   * Snap scrolling top offset, in px.
   * @iOS
   * @Android
   * @Harmony
   */
  targetScrollTop: number;
}

export interface ListLayoutCompleteInfo {
  /**
   * Connected to a setState.
   * @defaultValue -1
   * @iOS
   * @Android
   * @Harmony
   * @PC
   */
  'layout-id'?: number;

  /**
   * The diffResult of current layout change. If this diffResult is undefined, it means that the layout is triggered by a list-item update.
   * @iOS
   * @Android
   * @Harmony
   * @PC
   */
  diffResult?: {
    insertions: number[];
    removals: number[];
    // eslint-disable-next-line
    move_from: number[];
    // eslint-disable-next-line
    move_to: number[];
    // eslint-disable-next-line
    update_from: number[];
    // eslint-disable-next-line
    update_to: number[];
  };

  /**
   * Cell info of the list before layout.
   * @iOS
   * @Android
   * @Harmony
   * @PC
   */
  visibleItemBeforeUpdate?: ListItemInfo[];

  /**
   * Cell info of the list after layout.
   * @iOS
   * @Android
   * @Harmony
   * @PC
   */
  visibleItemAfterUpdate?: ListItemInfo[];

  /**
   * The scroll info after layout.
   * @iOS
   * @Android
   * @Harmony
   * @PC
   */
  scrollInfo: ListScrollInfo;
}

export interface ListScrollEvent extends BaseEvent<'scroll', ListScrollInfo> {}

export interface ListScrollToLowerEvent extends BaseEvent<'scrolltolower', ListScrollInfo> {}

export interface ListScrollToUpperEvent extends BaseEvent<'scrolltoupper', ListScrollInfo> {}

export interface ListScrollStateChangeEvent extends BaseEvent<'scrollstatechange', ListScrollStateInfo> {}

export interface ListSnapEvent extends BaseEvent<'snap', ListSnapInfo> {}

export interface ListLayoutCompleteEvent extends BaseEvent<'layoutcomplete', ListLayoutCompleteInfo> {}

/**
 * Animation types accepted by the staged list animation configuration.
 * `change` is reserved; the default animator does not currently animate it.
 * @Android 4.4
 * @iOS 4.4
 * @Harmony 4.4
 */
export type ListAnimationType = 'remove' | 'move' | 'add' | 'change';

/**
 * A single animation entry. Supported since Lynx 4.4.
 * @Android 4.4
 * @iOS 4.4
 * @Harmony 4.4
 */
export interface ListAnimationEntry {
  /**
   * The animation type for this entry.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   */
  type: ListAnimationType;
  /**
   * Duration in milliseconds. Negative values become zero; fractions are truncated.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   */
  duration: number;
}

/**
 * The legacy stage syntax remains supported for compatibility.
 * @Android 4.4
 * @iOS 4.4
 * @Harmony 4.4
 * @deprecated Use ListAnimationStage with type/duration entries instead.
 */
export interface ListAnimationLegacyStage {
  /**
   * Animation types that run concurrently in this stage.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   * @deprecated Use the type field of each ListAnimationEntry instead.
   */
  animations: ListAnimationType[];
  /**
   * A shared duration, or one duration per animation, in milliseconds.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   * @deprecated Use the duration field of each ListAnimationEntry instead.
   */
  durations: number | number[];
}

/**
 * A stage in the current syntax: a single entry or an array of concurrent entries.
 * @Android 4.4
 * @iOS 4.4
 * @Harmony 4.4
 */
export type ListAnimationStage = ListAnimationEntry | ListAnimationEntry[];

/**
 * Configuration for the new C++ list update animation implementation.
 * @Android 4.4
 * @iOS 4.4
 * @Harmony 4.4
 */
export interface ListUpdateAnimationConfig {
  /**
   * Whether to animate list updates.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   * @defaultValue false
   */
  enable?: boolean;
  /**
   * Stages run sequentially; entries within a stage run concurrently.
   * All stages must use the same syntax.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   * @defaultValue
   * ```ts
   * [
   *   { type: 'remove', duration: 120 },
   *   [{ type: 'move', duration: 250 }, { type: 'change', duration: 250 }],
   *   { type: 'add', duration: 120 },
   * ]
   * ```
   */
  stages?: ListAnimationStage[] | ListAnimationLegacyStage[];
}

/**
 * Animation lifecycle events are grouped by transaction and animation type.
 * @Android 4.4
 * @iOS 4.4
 * @Harmony 4.4
 */
export interface ListAnimationInfo {
  /**
   * Identifies the list update animation transaction.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   */
  transactionId: number;
  /**
   * The animation type within the transaction.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   */
  type: ListAnimationType;
}

/**
 * Progress details for an animation type within a transaction.
 * @Android 4.4
 * @iOS 4.4
 * @Harmony 4.4
 */
export interface ListAnimationUpdateInfo extends ListAnimationInfo {
  /**
   * Animation progress reported for this type.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   */
  progress: number;
}

/**
 * An animation type starts within a transaction.
 * @Android 4.4
 * @iOS 4.4
 * @Harmony 4.4
 */
export interface ListAnimationStartEvent extends BaseEvent<'listanimationstart', ListAnimationInfo> {}

/**
 * All participating items of an animation type finish normally.
 * @Android 4.4
 * @iOS 4.4
 * @Harmony 4.4
 */
export interface ListAnimationEndEvent extends BaseEvent<'listanimationend', ListAnimationInfo> {}

/**
 * A started, unfinished animation type is cancelled.
 * @Android 4.4
 * @iOS 4.4
 * @Harmony 4.4
 */
export interface ListAnimationCancelEvent extends BaseEvent<'listanimationcancel', ListAnimationInfo> {}

/**
 * Progress updates for an animation type within a transaction.
 * @Android 4.4
 * @iOS 4.4
 * @Harmony 4.4
 */
export interface ListAnimationUpdateEvent extends BaseEvent<'listanimationupdate', ListAnimationUpdateInfo> {}

export interface ListItemSnapAlignment {
  /**
   * Paging factor, 0.0 means align to the top, while 1.0 means align to the bottom.
   * @Android
   * @iOS
   * @Harmony
   */
  factor: number;

  /**
   * In addition to the parameter of factor, an offset for alignment can be set, in px.
   * @Android
   * @iOS
   * @Harmony
   */
  offset: number;

  /**
   * The maximum number of list items that one fling can snap across.
   * @defaultValue 1
   * @Android
   * @iOS
   * @Harmony
   */
  maxSnapCount?: number;
}

/**
 * list. A list does not support adaptive height and the 'height' property must be specified for the <list> tag in order to set its height.
 */
export interface ListProps extends StandardProps, ScrollbarProps {
  /**
   * Sets the scrolling direction and layout direction.
   * @Android 3.0
   * @iOS 3.1
   * @Harmony 3.0
   * @Web
   * @Clay 2.16
   * @defaultValue 'vertical'
   */
  'scroll-orientation'?: 'vertical' | 'horizontal';

  /**
   * The number of columns or rows for the list, and only effective when list-type is 'flow' or 'waterfall'.
   * @Android 1.4
   * @iOS 2.16
   * @Harmony 2.14
   * @Web
   * @ClayAndroid 2.14
   * @ClayIOS 2.16
   * @ClayMacOS 2.14
   * @ClayWindows 2.14
   * @ClayHarmony 2.14
   * @defaultValue 1
   */
  'span-count'?: number;

  /**
   * layout type of the list
   * @Android 1.4
   * @iOS 2.18
   * @Harmony 2.14
   * @Web
   * @ClayAndroid 2.14
   * @ClayIOS 2.8
   * @ClayMacOS 2.14
   * @ClayWindows 2.14
   * @ClayHarmony 2.14
   * @defaultValue  'single'
   */
  'list-type'?: 'single' | 'flow' | 'waterfall';

  /**
   * Wraps item indices in both scroll directions within a fixed scroll range.
   * Requires a C++ list with `list-type="single"`, `sticky={false}`, and
   * all items recyclable.
   * Otherwise the list keeps its regular layout.
   *
   * Provide enough distinct items to cover the viewport and both preload
   * buffers. Each item can occupy only one position at a time.
   * Circular lists skip `scrolltoupper` and `scrolltolower` events.
   * Use `smooth: false` with `scrollToPosition` in this mode.
   * @Android 4.7
   * @iOS 4.7
   * @Harmony 4.7
   * @defaultValue false
   */
  'enable-circular-layout'?: boolean;

  /**
   * Uses the target viewport to select which items to bind during a C++
   * waterfall list scroll.
   * @Android 4.6
   * @iOS 4.6
   * @Harmony 4.6
   * @defaultValue false
   */
  'experimental-optimize-waterfall-scroll-fill'?: boolean;

  /**
   * Whether to allow scrolling for a list.
   * @Android 1.6
   * @iOS 1.6
   * @Harmony 2.16
   * @Web
   * @ClayAndroid 2.16
   * @ClayIOS 2.8
   * @ClayMacOS 2.16
   * @ClayWindows 2.16
   * @ClayHarmony 2.16
   * @defaultValue true
   */
  'enable-scroll'?: boolean;

  /**
   * Indicates whether list can achieve nested scrolling with other scrollable containers. When enabled, the inner container scrolls first, followed by the outer container.
   * @Android 2.14
   * @iOS 2.16
   * @Harmony 2.16
   * @Clay 2.16
   * @defaultValue  false
   */
  'enable-nested-scroll'?: boolean;

  /**
   * Declared on the list to control whether the list as a whole is allowed to be sticky at the top or bottom.
   * @Android
   * @iOS
   * @Harmony
   * @Web
   * @Clay
   * @since 1.6
   * @defaultValue  false
   */
  sticky?: boolean;

  /**
   * The offset distance from the top or bottom of list for sticky positioning, in px.
   * @Android 2.3
   * @iOS 2.3
   * @Harmony 2.14
   * @Web
   * @ClayAndroid 2.14
   * @ClayIOS 2.8
   * @ClayMacOS 2.14
   * @ClayWindows 2.14
   * @ClayHarmony 2.14
   * @defaultValue  0
   */
  'sticky-offset'?: number;

  /**
   * Control whether list should produce bounces effect when scrolling past its content boundaries.
   * @iOS 1.5
   * @Harmony 3.4
   * @ClayAndroid 3.4
   * @ClayIOS 3.4
   * @ClayMacOS 3.4
   * @ClayWindows 3.4
   * @ClayHarmony 2.18
   * @defaultValue  true
   */
  bounces?: boolean;

  /**
   * Specifies the node position to which list automatically scrolls after rendering.
   * @Android 1.6
   * @iOS 1.6
   * @Harmony 2.14
   * @Web
   * @ClayAndroid 2.14
   * @ClayIOS 2.8
   * @ClayMacOS 2.14
   * @ClayWindows 2.14
   * @ClayHarmony 2.14
   * @defaultValue  0
   */
  'initial-scroll-index'?: number;

  /**
   * Controls whether the scroll event callback parameters include the position information of the currently rendering node.
   * @Android
   * @iOS
   * @Harmony
   * @Web
   * @Clay
   * @since 3.1
   * @defaultValue  false
   */
  'need-visible-item-info'?: boolean;

  /**
   * When scrolling down, when the number of remaining displayable child nodes at the bottom is first less than lower-threshold-item-count, a scrolltolower event is triggered. If lower-threshold-item-count is specified, lower-threshold is not effective.
   * @Android 1.5
   * @iOS 1.5
   * @Harmony 2.14
   * @Web
   * @ClayAndroid 2.14
   * @ClayIOS 2.8
   * @ClayMacOS 2.14
   * @ClayWindows 2.14
   * @ClayHarmony 2.14
   * @defaultValue  0
   */
  'lower-threshold-item-count'?: number;

  /**
   * When scrolling up, when the number of remaining displayable child nodes at the top is first less than upper-threshold-item-count, a scrolltoupper event is triggered. If upper-threshold-item-count is specified, upper-threshold is not effective.
   * @Android 1.5
   * @iOS 1.5
   * @Harmony 2.14
   * @Web
   * @ClayAndroid 2.14
   * @ClayIOS 2.8
   * @ClayMacOS 2.14
   * @ClayWindows 2.14
   * @ClayHarmony 2.14
   * @defaultValue  0
   */
  'upper-threshold-item-count'?: number;

  /**
   * Specify the callback frequency of the scroll event by passing in a value, which specifies how many milliseconds (ms) list will call the scroll callback event during scrolling.
   * @Android 3.4
   * @iOS 3.4
   * @Harmony 3.4
   * @Web
   * @ClayAndroid 3.4
   * @ClayIOS 3.4
   * @ClayMacOS 3.4
   * @ClayWindows 3.4
   * @ClayHarmony 2.14
   * @defaultValue  200
   */
  'scroll-event-throttle'?: number;

  /**
   * Enable the paging effect, and after each scroll, the list-item will stop at a specified position. For list-type:single only.
   * @Android 2.16
   * @iOS 2.16
   * @Harmony 2.18
   * @Web
   * @ClayAndroid 2.18
   * @ClayIOS 2.16
   */
  'item-snap'?: ListItemSnapAlignment;

  /**
   * Controls whether the layoutcomplete event includes the node layout information before and after this layout, and the list Diff information that triggered this layout, and the current list scroll state information.
   * @Android 1.5
   * @iOS 1.5
   * @Harmony 3.4
   * @ClayAndroid 3.4
   * @ClayIOS 3.4
   * @ClayMacOS 3.4
   * @ClayWindows 3.4
   * @ClayHarmony 2.15
   * @defaultValue  false
   */
  'need-layout-complete-info'?: boolean;

  /**
   * Used to mark the unique identifier for this data source update, which will be returned in the layoutcomplete event callback.
   * @Android 1.5
   * @iOS 1.5
   * @Harmony 3.4
   * @ClayAndroid 3.4
   * @ClayIOS 3.4
   * @ClayMacOS 3.4
   * @ClayWindows 3.4
   * @ClayHarmony 2.15
   * @defaultValue  -1
   */
  'layout-id'?: number;

  /**
   * This attribute controls the number of nodes outside list that are preloaded.
   * @Android 1.5
   * @iOS 1.5
   * @Harmony 3.4
   * @ClayAndroid 3.4
   * @ClayIOS 3.4
   * @ClayMacOS 3.4
   * @ClayWindows 3.4
   * @ClayHarmony 2.16
   * @defaultValue  0
   */
  'preload-buffer-count'?: number;

  /**
   * Determine the strategy to search the reference anchor for removed on-screen children. If set to TO_START or TO_END, we will update reference anchor child for all removed on-screen children before consuming diff info. And in list layout pass, if no valid anchor child can be found from all on screen children, we use the reference anchor child in layout.
   * @Android 4.0
   * @iOS 4.0
   * @Harmony 4.0
   * @Clay 4.0
   * @defaultValue ListSearchRefAnchorStrategy.NONE
   */
  'experimental-search-ref-anchor-strategy'?: ListSearchRefAnchorStrategy;

  /**
   * Whether to display the scroll bar of the list, with false on Harmony platform and true on other platforms.
   * @iOS 2.18
   * @Harmony 2.17
   * @ClayAndroid 2.17
   * @ClayIOS 2.8
   * @ClayMacOS 2.17
   * @ClayWindows 2.17
   * @ClayHarmony 2.17
   * @defaultValue undefined
   */
  'scroll-bar-enable'?: boolean;

  /**
   * Whether to using operation from c++ list to insert list-item's platform view. The default value is false, but we recommend to set it to true in the case with MOST_ON_TASM or MULTI_THREAD thread strategy.
   * @Android 3.5
   * @iOS 4.0
   * @Harmony 3.5
   * @ClayAndroid 3.5
   * @ClayIOS 4.0
   * @ClayMacOS 3.5
   * @ClayWindows 3.5
   * @ClayHarmony 3.5
   * @defaultValue false
   */
  'enable-insert-platform-view-operation'?: boolean;

  /**
   * When the content size of a component is smaller than the component itself, decide whether to enable scrolling.
   * @Harmony 3.4
   * @defaultValue false
   */
  'harmony-scroll-edge-effect'?: boolean;

  /**
   * Selects the new C++ list update animation implementation. The selection is
   * fixed by the first boolean value, or defaults to false before the first
   * props update finishes. Batch rendering and parallel element flushing are
   * not supported. Enable animations separately through the configuration.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   * @defaultValue false
   */
  'experimental-use-new-update-animation'?: boolean;

  /**
   * Configures the new list update animation implementation. Disabling it or
   * changing stages cancels pending and running animations; equivalent
   * configurations preserve them. Legacy animations/durations stages remain
   * supported alongside type/duration entries (since Lynx 4.4).
   * When omitted, update animations are disabled.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   * @defaultValue undefined
   */
  'experimental-new-update-animation'?: ListUpdateAnimationConfig;

  /**
   * Called when an animation type starts within a transaction.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   */
  bindlistanimationstart?: EventHandler<ListAnimationStartEvent>;

  /**
   * Called when all participating items of an animation type finish normally.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   */
  bindlistanimationend?: EventHandler<ListAnimationEndEvent>;

  /**
   * Called when a started, unfinished animation type is cancelled.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   */
  bindlistanimationcancel?: EventHandler<ListAnimationCancelEvent>;

  /**
   * Called with progress updates grouped by transaction and animation type.
   * @Android 4.4
   * @iOS 4.4
   * @Harmony 4.4
   */
  bindlistanimationupdate?: EventHandler<ListAnimationUpdateEvent>;

  /**
   * Scroll event.
   * @Android 1.3
   * @iOS 2.18
   * @Harmony 2.14
   * @Web
   * @ClayAndroid 2.14
   * @ClayIOS 2.8
   * @ClayMacOS 2.14
   * @ClayWindows 2.14
   * @ClayHarmony 2.14
   */
  bindscroll?: EventHandler<ListScrollEvent>;

  /**
   * Callback function for scrolling to the top.
   * @Android 1.3
   * @iOS 2.18
   * @Harmony 2.14
   * @Web
   * @ClayAndroid 2.14
   * @ClayIOS 2.8
   * @ClayMacOS 2.14
   * @ClayWindows 2.14
   * @ClayHarmony 2.14
   */
  bindscrolltoupper?: EventHandler<ListScrollToUpperEvent>;

  /**
   * Callback function for scrolling to the bottom.
   * @Android 1.3
   * @iOS 2.18
   * @Harmony 2.14
   * @Web
   * @ClayAndroid 2.14
   * @ClayIOS 2.8
   * @ClayMacOS 2.14
   * @ClayWindows 2.14
   * @ClayHarmony 2.14
   */
  bindscrolltolower?: EventHandler<ListScrollToLowerEvent>;

  /**
   * This callback function is triggered when the scrolling state of the list changes.
   * @Android 1.4
   * @iOS 2.18
   * @Harmony 2.16
   * @ClayAndroid 2.17
   * @ClayIOS 2.8
   * @ClayMacOS 2.17
   * @ClayWindows 2.17
   * @ClayHarmony 2.16
   */
  bindscrollstatechange?: EventHandler<ListScrollStateChangeEvent>;

  /**
   * This callback function will be triggered when the first screen of the list has finished rendering. On iOS, this callback function will be triggered when list has an update.
   * @Android 1.4
   * @iOS 1.6
   * @Harmony 2.14
   * @Web
   * @ClayAndroid 2.14
   * @ClayIOS 2.8
   * @ClayMacOS 2.14
   * @ClayWindows 2.14
   * @ClayHarmony 2.14
   */
  bindlayoutcomplete?: EventHandler<ListLayoutCompleteEvent>;

  /**
   * Snap callback
   * @Android 2.16
   * @iOS 2.16
   * @Harmony 2.18
   * @Web
   * @ClayAndroid 2.18
   * @ClayIOS 2.18
   */
  bindsnap?: EventHandler<ListSnapEvent>;
}

export interface ScrollToPositionParams {
  /**
   * Specify the index of the node to scroll to, with a value range of [0, itemCount).
   * @Android
   * @Web
   * @iOS
   * @Harmony
   * @PC
   */
  index: number;

  /**
   * Specify the alignment method when scrolling to a target position.
   *  "bottom": Scroll to make the node fully visible in the list and align the bottom of the node with the bottom of the list.
   *  "top": Scroll to make the node fully visible in the list and align the top of the node with the top of the list.
   *  "middle": Scroll to make the node fully visible in the list and align the center of the node with the center of the list. This is only supported in LynxSDK 2.12 and above.
   * @defaultValue 'top'
   * @Android
   * @Web
   * @iOS
   * @Harmony
   * @PC
   */
  alignTo?: 'bottom' | 'top' | 'middle';

  /**
   * Align the node with alignTo, and then move the node downward by a length of offset.
   * @defaultValue 0
   * @Android
   * @Web
   * @iOS
   * @Harmony
   * @PC
   */
  offset?: number;

  /**
   * Specify the unique identifier of the node to scroll to. If `item-key` is specified, `index` will be ignored.
   * @Android 3.6
   * @Web
   * @iOS 3.6
   * @Harmony 3.6
   */
  itemKey?: string;

  /**
   * Enable scroll animation during scroll.
   * @defaultValue  false
   * @Android
   * @Web
   * @iOS
   * @Harmony
   * @PC
   */
  smooth?: boolean;
}

/**
 * Scroll the list to the specified position.
 * @Android 1.3
 * @iOS 2.18
 * @Harmony 2.14
 * @Web
 * @ClayAndroid 2.14
 * @ClayIOS 2.8
 * @ClayMacOS 2.14
 * @ClayWindows 2.14
 * @ClayHarmony 2.14
 */
export interface ScrollToPositionMethod extends BaseMethod {
  method: 'scrollToPosition';

  params: ScrollToPositionParams;
}

/**
 * Automatic scrolling.
 * @Android 2.8
 * @iOS 2.18
 * @Harmony 2.16
 * @Web
 * @ClayAndroid 3.1
 * @ClayIOS 2.8
 */
export interface AutoScrollMethod extends BaseMethod {
  method: 'autoScroll';
  params: {
    /**
     * Start/stop automatic scrolling.
     * @defaultValue false
     * @Android
     * @Web
     * @iOS
     * @Harmony
     */
    start?: boolean;

    /**
     *  The distance of each second's scrolling, which supports positive and negative values. The unit of distance can be "px", "rpx", "ppx", or null (for iOS, the value must be greater than 1/screen.scale px).
     * @Android
     * @Web
     * @iOS
     * @Harmony
     */
    rate: string;

    /**
     * Whether to stop automatically when sliding to the bottom.
     * @defaultValue true
     * @Android
     * @Web
     * @iOS
     * @Harmony
     */
    autoStop?: boolean;
  };
}

/**
 * Get the info of the currently displayed list item.
 * @Android 1.4
 * @iOS 2.18
 * @Harmony 2.16
 * @Web
 * @ClayAndroid 2.15
 * @ClayIOS 2.8
 * @ClayMacOS 2.15
 * @ClayWindows 2.15
 * @ClayHarmony 2.15
 */
export interface GetVisibleCellsMethod extends BaseMethod {
  method: 'getVisibleCells';
}

/**
 * Get scroll info
 * @Android 2.13
 * @iOS 2.18
 * @Harmony 4.0
 * @ClayAndroid 3.1
 * @ClayIOS 2.16
 */
export interface GetScrollInfoMethod extends BaseMethod {
  method: 'getScrollInfo';
  success?: Callback<{
    /**
     * Content offset on X-axis, in PX
     * @Android
     * @iOS
     * @Harmony
     * @PC
     */
    scrollX: number;
    /**
     * Content offset on Y-axis, in PX
     * @Android
     * @iOS
     * @Harmony
     * @PC
     */
    scrollY: number;
    /**
     * Content size along orientation, in PX (legacy iOS behavior)
     * @iOS
     */
    scrollRange?: number;
    /**
     * Total scrollable range (max scroll offset) along orientation, in PX
     * @Android
     * @iOS
     * @Harmony
     * @PC
     */
    maxScrollOffset?: number;
  }>;
}

/**
 * Scroll the list by the specified offset along its configured orientation.
 * @Android 1.4
 * @iOS 2.18
 * @Harmony 3.1
 * @Web
 * @ClayAndroid 4.4
 * @ClayIOS 4.4
 * @ClayMacOS 4.4
 * @ClayWindows 4.4
 * @ClayHarmony 4.4
 */
export interface ScrollByMethod extends BaseMethod {
  method: 'scrollBy';

  params: {
    /**
     * Offset to scroll, in px.
     * @Android
     * @Web
     * @iOS
     * @Harmony
     * @PC
     */
    offset: number;
  };
}

export type ListUIMethods =
  | ScrollToPositionMethod
  | AutoScrollMethod
  | GetVisibleCellsMethod
  | GetScrollInfoMethod
  | ScrollByMethod;
