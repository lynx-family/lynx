// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.accessibility;

import android.view.View;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.event.EventsListener;
import java.util.ArrayList;
import java.util.Map;

/**
 * Provides the host view, accessibility semantics, and callbacks used by
 * {@link CustomAccessibilityDelegateCompat} across different host implementations.
 */
interface ILynxAccessibilityNodeHost {
  /**
   * Return the Android view hosting the accessibility delegate.
   *
   * @return the host view, or {@code null} when the view is unavailable
   */
  View getView();

  /**
   * Return the context used to access accessibility helpers and dispatch Lynx events.
   *
   * @return the host's Lynx context, or {@code null} when the context is unavailable
   */
  LynxContext getLynxContext();

  /**
   * Return the Lynx node identifier used as the target of frontend events.
   *
   * @return the host's node identifier, or {@code -1} when the host is unavailable
   */
  int getSign();

  /**
   * Return the host's accessibility-label, used as node text and in the content description.
   *
   * @return the accessibility label, or {@code null} when no label is available
   */
  CharSequence getAccessibilityLabel();

  /**
   * Return the host's accessibility-status, prepended to the label in the content description.
   *
   * @return the accessibility status text, or {@code null} when no status is available
   */
  String getAccessibilityStatus();

  /**
   * Return the ordered custom action labels from accessibility-actions. The delegate assigns action
   * IDs by list order and reports the selected label in accessibilityaction event detail.name.
   *
   * @return the custom action labels, or {@code null} when no action list is available
   */
  ArrayList<String> getAccessibilityActions();

  /**
   * Return the accessibility-traits used to derive the node's default Android view class name.
   *
   * @return the host's traits, or {@link LynxAccessibilityHelper.LynxAccessibilityTraits#NONE} when
   *     unset or the host is unavailable
   */
  LynxAccessibilityHelper.LynxAccessibilityTraits getAccessibilityTraits();

  /**
   * Return the host's accessibility-role-description. The delegate maps supported role names to
   * Android widget class names and uses other values as custom role descriptions.
   *
   * @return the role name or description, or {@code null} when no role description is available
   */
  String getAccessibilityRoleDescription();

  /**
   * Return the host's bound event listeners keyed by event name. The delegate checks tap and click
   * entries when exposing and dispatching accessibility clicks.
   *
   * @return the event listener map, or {@code null} when no event bindings are available
   */
  Map<String, EventsListener> getEvents();

  /**
   * Resolve whether the host is an accessibility element, considering its accessibility-element
   * setting and any host-specific focus restrictions.
   *
   * @return whether the node should be exposed as focusable to screen readers
   */
  boolean isImportantForAccessibility();

  /**
   * Handle an accessibility-focus action for the host, including any required frontend
   * notification.
   */
  void onAccessibilityFocused();
}
