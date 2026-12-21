// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.accessibility;

import static com.lynx.tasm.behavior.ui.accessibility.LynxAccessibilityWrapper.ACCESSIBILITY_ELEMENT_DEFAULT;
import static com.lynx.tasm.behavior.ui.accessibility.LynxAccessibilityWrapper.ACCESSIBILITY_ELEMENT_FALSE;
import static com.lynx.tasm.behavior.ui.accessibility.LynxAccessibilityWrapper.ACCESSIBILITY_ELEMENT_TRUE;

import android.os.Build;
import android.view.View;
import android.view.accessibility.AccessibilityEvent;
import androidx.annotation.Nullable;
import androidx.annotation.RestrictTo;
import androidx.core.util.ObjectsCompat;
import androidx.core.view.ViewCompat;
import com.lynx.react.bridge.ReadableArray;
import com.lynx.react.bridge.ReadableMap;
import com.lynx.react.bridge.ReadableType;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.PropsConstants;
import com.lynx.tasm.behavior.ui.PropBundle;
import com.lynx.tasm.event.EventsListener;
import java.util.ArrayList;
import java.util.Map;

/**
 * Stores the accessibility properties and event bindings that the delegate reads when a
 * renderer has no LynxUI host.
 */
@RestrictTo(RestrictTo.Scope.LIBRARY)
public final class RendererAccessibilityNode implements ILynxAccessibilityNodeHost {
  private final LynxContext mContext;
  private final View mView;
  private final int mSign;
  private final LynxAccessibilityHelper mHelper;
  private final CustomAccessibilityDelegateCompat mDelegate;

  private String mStatus;
  private LynxAccessibilityHelper.LynxAccessibilityTraits mTraits =
      LynxAccessibilityHelper.LynxAccessibilityTraits.NONE;
  private String mRoleDescription;
  private ArrayList<String> mActions;
  private Map<String, EventsListener> mEvents;

  private String mLabel;
  private int mElementStatus = ACCESSIBILITY_ELEMENT_DEFAULT;
  private boolean mElementsHidden;

  private String mAccessibilityId = "";
  private boolean mConsumeHoverEvent;

  /**
   * Installs a delegate on the host View when View-based accessibility is active.
   * If the View already has a delegate, keeps it and returns {@code null}.
   */
  @Nullable
  public static RendererAccessibilityNode attach(LynxContext context, View view, int sign) {
    LynxAccessibilityWrapper wrapper =
        context != null ? context.getLynxAccessibilityWrapper() : null;
    if (wrapper == null || !wrapper.shouldCreateNoFlattenUI() || view == null
        || ViewCompat.hasAccessibilityDelegate(view)) {
      return null;
    }
    return new RendererAccessibilityNode(context, view, sign, wrapper.getLynxAccessibilityHelper());
  }

  private RendererAccessibilityNode(
      LynxContext context, View view, int sign, LynxAccessibilityHelper helper) {
    mContext = context;
    mView = view;
    mSign = sign;
    mHelper = helper;
    mDelegate = new CustomAccessibilityDelegateCompat(this);
    ViewCompat.setAccessibilityDelegate(view, mDelegate);
  }

  /**
   * Updates only the properties in this bundle. An event array replaces all bindings.
   * Omitting the array preserves the existing bindings.
   */
  public void updateAttributes(PropBundle bundle) {
    ReadableMap props = bundle.getProps();

    // The View maintains its own heading flag and state description.
    if (props.hasKey(PropsConstants.ACCESSIBILITY_HEADING)) {
      ViewCompat.setAccessibilityHeading(
          mView, props.getBoolean(PropsConstants.ACCESSIBILITY_HEADING, false));
    }
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
        && props.hasKey(PropsConstants.ACCESSIBILITY_VALUE)) {
      mView.setStateDescription(props.getString(PropsConstants.ACCESSIBILITY_VALUE, null));
    }

    // The delegate reads these properties when building the node info. Track changes so we can
    // notify accessibility services once at the end of the update.
    boolean delegateStateChanged = false;
    if (props.hasKey(PropsConstants.ACCESSIBILITY_STATUS)) {
      String status = props.getString(PropsConstants.ACCESSIBILITY_STATUS, null);
      delegateStateChanged |= !ObjectsCompat.equals(mStatus, status);
      mStatus = status;
    }
    if (props.hasKey(PropsConstants.ACCESSIBILITY_TRAITS)) {
      LynxAccessibilityHelper.LynxAccessibilityTraits traits =
          LynxAccessibilityHelper.LynxAccessibilityTraits.fromValue(
              props.getString(PropsConstants.ACCESSIBILITY_TRAITS, null));
      delegateStateChanged |= mTraits != traits;
      mTraits = traits;
    }
    if (props.hasKey(PropsConstants.ACCESSIBILITY_ROLE_DESCRIPTION)) {
      String roleDescription = props.getString(PropsConstants.ACCESSIBILITY_ROLE_DESCRIPTION, null);
      delegateStateChanged |= !ObjectsCompat.equals(mRoleDescription, roleDescription);
      mRoleDescription = roleDescription;
    }
    if (props.hasKey(PropsConstants.ACCESSIBILITY_ACTIONS)) {
      ArrayList<String> actions =
          readActions(props.getArray(PropsConstants.ACCESSIBILITY_ACTIONS, null));
      delegateStateChanged |= !ObjectsCompat.equals(mActions, actions);
      mActions = actions;
    }
    ReadableArray events = bundle.getEventHandlers();
    if (events != null) {
      // Both tap and click handlers make the node clickable. Switching between them does not
      // require a notification.
      boolean wasClickable = mDelegate.isClickableHost();
      mEvents = EventsListener.convertEventListeners(events);
      delegateStateChanged |= wasClickable != mDelegate.isClickableHost();
    }

    // Keep the label and accessibility importance in sync between the View and the delegate.
    if (props.hasKey(PropsConstants.ACCESSIBILITY_LABEL)) {
      mLabel = props.getString(PropsConstants.ACCESSIBILITY_LABEL, null);
      mView.setContentDescription(mLabel);
    }
    if (props.hasKey(PropsConstants.ACCESSIBILITY_ELEMENT)) {
      mElementStatus = props.isNull(PropsConstants.ACCESSIBILITY_ELEMENT)
          ? ACCESSIBILITY_ELEMENT_DEFAULT
          : (props.getBoolean(PropsConstants.ACCESSIBILITY_ELEMENT, false)
                  ? ACCESSIBILITY_ELEMENT_TRUE
                  : ACCESSIBILITY_ELEMENT_FALSE);
    }
    if (props.hasKey(PropsConstants.ACCESSIBILITY_ELEMENTS_HIDDEN)) {
      mElementsHidden = props.getBoolean(PropsConstants.ACCESSIBILITY_ELEMENTS_HIDDEN, false);
    }
    if (props.hasKey(PropsConstants.ACCESSIBILITY_ELEMENT)
        || props.hasKey(PropsConstants.ACCESSIBILITY_ELEMENTS_HIDDEN)) {
      // Either property can change independently. Hiding the subtree takes precedence over
      // accessibility-element on this node.
      applyImportance();
    }

    // Only the focus and hover callbacks read a11y-id and android-consume-hover-event,
    // so changes to these properties do not require a node refresh.
    if (props.hasKey(PropsConstants.ACCESSIBILITY_ID)) {
      mAccessibilityId = props.getString(PropsConstants.ACCESSIBILITY_ID, "");
    }
    if (props.hasKey(PropsConstants.CONSUME_HOVER_EVENT)) {
      mConsumeHoverEvent = props.getBoolean(PropsConstants.CONSUME_HOVER_EVENT, false);
    }

    // If the View is attached, send one content change event for all changes to delegate state.
    if (delegateStateChanged && ViewCompat.isAttachedToWindow(mView)) {
      mView.sendAccessibilityEvent(AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED);
    }
  }

  private void applyImportance() {
    int importance = ViewCompat.IMPORTANT_FOR_ACCESSIBILITY_AUTO;
    if (mElementsHidden) {
      importance = ViewCompat.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS;
    } else if (isImportantForAccessibility()) {
      importance = ViewCompat.IMPORTANT_FOR_ACCESSIBILITY_YES;
    } else if (mElementStatus == ACCESSIBILITY_ELEMENT_FALSE) {
      importance = ViewCompat.IMPORTANT_FOR_ACCESSIBILITY_NO;
    }
    ViewCompat.setImportantForAccessibility(mView, importance);
  }

  private static ArrayList<String> readActions(ReadableArray actions) {
    if (actions == null) {
      return null;
    }
    ArrayList<String> names = new ArrayList<>();
    for (int i = 0; i < actions.size(); ++i) {
      if (actions.getType(i) == ReadableType.String) {
        names.add(actions.getString(i));
      }
    }
    return names.isEmpty() ? null : names;
  }

  /** Removes this node's delegate only if the host has not replaced it. */
  public void detach() {
    if (ViewCompat.getAccessibilityDelegate(mView) == mDelegate) {
      mView.setAccessibilityDelegate(null);
    }
  }

  /** Returns the current value of {@code android-consume-hover-event}. */
  public boolean consumesHoverEvent() {
    return mConsumeHoverEvent;
  }

  @Override
  public View getView() {
    return mView;
  }

  @Override
  public LynxContext getLynxContext() {
    return mContext;
  }

  @Override
  public int getSign() {
    return mSign;
  }

  @Override
  public CharSequence getAccessibilityLabel() {
    return mLabel;
  }

  @Override
  public String getAccessibilityStatus() {
    return mStatus;
  }

  @Override
  public ArrayList<String> getAccessibilityActions() {
    return mActions;
  }

  @Override
  public LynxAccessibilityHelper.LynxAccessibilityTraits getAccessibilityTraits() {
    return mTraits;
  }

  @Override
  public String getAccessibilityRoleDescription() {
    return mRoleDescription;
  }

  @Override
  public Map<String, EventsListener> getEvents() {
    return mEvents;
  }

  @Override
  public boolean isImportantForAccessibility() {
    return !mElementsHidden && mHelper.isImportantForAccessibility(mElementStatus);
  }

  @Override
  public void onAccessibilityFocused() {
    LynxAccessibilityWrapper.sendActiveElement(mContext, mSign, mAccessibilityId);
  }
}
