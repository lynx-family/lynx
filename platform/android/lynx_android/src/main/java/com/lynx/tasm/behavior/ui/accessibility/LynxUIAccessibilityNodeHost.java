// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.accessibility;

import android.view.View;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.behavior.ui.LynxUI;
import com.lynx.tasm.event.EventsListener;
import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.Map;

final class LynxUIAccessibilityNodeHost implements ILynxAccessibilityNodeHost {
  private final WeakReference<LynxUI> mWeakUI;

  LynxUIAccessibilityNodeHost(LynxUI ui) {
    mWeakUI = new WeakReference<>(ui);
  }

  LynxUI getLynxUI() {
    return mWeakUI.get();
  }

  @Override
  public View getView() {
    LynxUI ui = mWeakUI.get();
    return ui != null ? ui.getView() : null;
  }

  @Override
  public LynxContext getLynxContext() {
    LynxUI ui = mWeakUI.get();
    return ui != null ? ui.getLynxContext() : null;
  }

  @Override
  public int getSign() {
    LynxUI ui = mWeakUI.get();
    return ui != null ? ui.getSign() : -1;
  }

  @Override
  public CharSequence getAccessibilityLabel() {
    LynxUI ui = mWeakUI.get();
    return ui != null ? ui.getAccessibilityLabel() : null;
  }

  @Override
  public String getAccessibilityStatus() {
    LynxUI ui = mWeakUI.get();
    return ui != null ? ui.getAccessibilityStatus() : null;
  }

  @Override
  public ArrayList<String> getAccessibilityActions() {
    LynxUI ui = mWeakUI.get();
    return ui != null ? ui.getAccessibilityActions() : null;
  }

  @Override
  public LynxAccessibilityHelper.LynxAccessibilityTraits getAccessibilityTraits() {
    LynxUI ui = mWeakUI.get();
    return ui != null ? ui.getAccessibilityTraits()
                      : LynxAccessibilityHelper.LynxAccessibilityTraits.NONE;
  }

  @Override
  public String getAccessibilityRoleDescription() {
    LynxUI ui = mWeakUI.get();
    return ui != null ? ui.getAccessibilityRoleDescription() : null;
  }

  @Override
  public Map<String, EventsListener> getEvents() {
    LynxUI ui = mWeakUI.get();
    return ui != null ? ui.getEvents() : null;
  }

  @Override
  public boolean isImportantForAccessibility() {
    LynxContext context = getLynxContext();
    LynxAccessibilityWrapper wrapper =
        context != null ? context.getLynxAccessibilityWrapper() : null;
    LynxAccessibilityHelper helper = wrapper != null ? wrapper.getLynxAccessibilityHelper() : null;
    return helper != null && helper.isImportantForAccessibility(mWeakUI.get());
  }

  @Override
  public void onAccessibilityFocused() {
    LynxContext context = getLynxContext();
    LynxAccessibilityWrapper wrapper =
        context != null ? context.getLynxAccessibilityWrapper() : null;
    if (wrapper != null) {
      wrapper.onAccessibilityFocused(-1, mWeakUI.get());
    }
  }
}
