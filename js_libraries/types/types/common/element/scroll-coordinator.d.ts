import { BaseEvent, BaseMethod, Callback } from '../events';
import { StandardProps } from '../props';

export interface ScrollCoordinatorOffset {
  /**
   * The absolute value of the header scroll offset, in px
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  offset: number;
  /**
   * The absolute value of the scrollable distance (header height - toolbar height), in px
   * @Android
   * @iOS
   * @Harmony
   * @PC
   */
  height: number;
}

export interface ScrollCoordinatorProps extends StandardProps {
  /**
   * Initial support was backported; component registration differs across later release branches.
   * Comma-separated native scroll-view names to exclude from nested-scroll discovery.
   * @iOS 3.7
   * @defaultValue Unset; no scroll-view names are excluded by this attribute.
   */
  'ios-scroll-exclude'?: string;
  /**
   * Initial support was backported; component registration differs across later release branches.
   * Minimum nested scroll-view height as a fraction of the available slot height when selecting the scroll view to coordinate.
   * @iOS 3.7
   * @defaultValue 0.5
   */
  'ios-scroll-view-filter'?: number;
  /**
   * When the user taps the status bar, the scroll view beneath the touch which is closest to the status bar will be scrolled to top. iOS feature only.
   * @iOS 3.9
   * @ClayIOS 4.0
   * @defaultValue false
   */
  'ios-scrolls-to-top'?: boolean;
  /**
   * This property controls whether the header hierarchy higher than the slot, when header is overflow, it will be displayed on top of the slot. Otherwise, it will be displayed below the slot. It is better to set this property explicitly, rather than use the default value.
   * @Android 3.9
   * @iOS 3.9
   * @Harmony 3.9
   * @ClayAndroid 3.9
   * @ClayIOS 3.9
   * @defaultValue false
   */
  'header-over-slot'?: boolean;
  /**
   * Set whether the coordinator can scroll vertically.
   * @Android 3.9
   * @iOS 3.9
   * @Harmony 3.9
   * @ClayAndroid 3.9
   * @ClayIOS 3.9
   * @defaultValue true
   */
  'enable-scroll'?: boolean;
  /**
   * Enable the bounce effect when the coordinator scrolls past its boundary.
   * @iOS 3.9
   * @Harmony 3.9
   * @ClayIOS 4.0
   * @defaultValue true
   */
  bounces?: boolean;
  /**
   * Set whether the scrollbar is visible during coordinator scrolling.
   * @iOS 3.9
   * @Harmony 3.9
   * @ClayIOS 4.0
   * @defaultValue false
   */
  'enable-scroll-bar'?: boolean;
  /**
   * Adapt the Android coordinator offset when the active slot is empty or is shorter than the app bar and cannot scroll vertically.
   * @defaultValue false
   * @Android
   */
  'android-adapt-to-empty-slot'?: boolean;
  /**
   * Android foldview is based on CoordinateLayout, but it only implements NestedScrollingParent, so it not support to nested scroll as child in other scrolling widget, set this property true to make it work.
   * @Android 3.9
   * @defaultValue false
   */
  'android-nested-scroll-as-child'?: boolean;
  /**
   * Whether to force the nested-vertical-scroll-behavior invalid of foldview on iOS, the setting is ineffective for other platforms
   * @iOS 3.9
   * @ClayIOS 4.0
   * @defaultValue false
   */
  'ios-force-scroll-detach'?: boolean;
  /**
   * The event response granularity of bindoffset, once the scroll distance exceeds the scrollable distance of granularity, it may trigger. It defaults to 0.01, but it doesn't necessarily trigger every 0.01.
   * @Android 3.9
   * @iOS 3.9
   * @Harmony 3.9
   * @ClayAndroid 3.9
   * @ClayIOS 3.9
   * @defaultValue 0.01
   */
  granularity?: number;
  /**
   * The pull-to-refresh mode of foldview, none (none, default value), page (category pull-to-refresh), fold (overall pull-to-refresh)
   * @iOS 3.9
   * @ClayIOS 4.0
   * @defaultValue 'none'
   */
  'refresh-mode'?: 'none' | 'page' | 'fold';
  /**
   * Callback for folding progress
   * @Android 3.9
   * @iOS 3.9
   * @Harmony 3.9
   * @ClayAndroid 3.9
   * @ClayIOS 3.9
   */
  bindoffset?: (e: ScrollCoordinatorOffsetEvent) => void;
}

export type ScrollCoordinatorOffsetEvent = BaseEvent<'bindoffset', ScrollCoordinatorOffset>;

export interface ScrollCoordinatorHeaderProps extends StandardProps {
  /**
   * Keep gestures in the header with its children instead of allowing the parent to intercept them.
   * @Android 3.9
   * @defaultValue false
   * @deprecated Use experimental-consume-gesture instead.
   */
  'android-consume-gesture'?: boolean;
  /**
   * Allow header children to consume gestures before the parent.
   * Vertical scrolling children hand remaining scroll to the parent at their boundary.
   * Currently defaults to false to limit rollout impact on Android and Harmony.
   * This flag is planned to default to true and then be removed.
   * @Android 4.4
   * @Harmony 4.4
   * @defaultValue false
   */
  'experimental-consume-gesture'?: boolean;
}

export interface ScrollCoordinatorSlotProps extends StandardProps {}

export interface ScrollCoordinatorSlotDragProps extends StandardProps {
  /**
   * Whether to allow drag-ng to respond to up and down dragging gestures
   * @Android 2.0
   * @iOS 2.5
   * @ClayAndroid 2.0
   * @ClayIOS 2.8
   * @defaultValue true
   */
  'enable-drag'?: boolean;
}

export interface ScrollCoordinatorToolbarProps extends StandardProps {}

/**
 * @Android 3.9
 * @iOS 3.9
 * @Harmony 3.9
 * @ClayAndroid 3.9
 * @ClayIOS 3.9
 */
export interface ScrollCoordinatorSetFoldExpandedMethod extends BaseMethod {
  method: 'setFoldExpanded';
  params: {
    /**
     * Offset, supports px and rpx
     * @Android
     * @iOS
     * @Harmony
     * @PC
     */
    offset: string;
    /**
     * Whether folding requires animation
     * @Android
     * @iOS
     * @Harmony
     * @PC
     */
    smooth: boolean;
  };
}

/**
 * Gets the current scroll offset and fold range.
 * @Android
 * @iOS
 * @Harmony
 */
export interface ScrollCoordinatorGetScrollInfoMethod extends BaseMethod {
  method: 'getScrollInfo';
  success?: Callback<{
    scrollX: number;
    scrollY: number;
    scrollRange: number;
  }>;
}

export type ScrollCoordinatorUIMethods = ScrollCoordinatorSetFoldExpandedMethod | ScrollCoordinatorGetScrollInfoMethod;
