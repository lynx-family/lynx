// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.behavior.ui;

import android.os.Bundle;
import android.view.View;
import android.view.ViewGroup;
import android.view.accessibility.AccessibilityEvent;
import androidx.annotation.Nullable;
import androidx.core.view.AccessibilityDelegateCompat;
import androidx.core.view.ViewCompat;
import androidx.core.view.accessibility.AccessibilityNodeInfoCompat;
import androidx.core.view.accessibility.AccessibilityNodeProviderCompat;

final class PlatformAccessibilityIdDelegate extends AccessibilityDelegateCompat {
  private static final AccessibilityDelegateCompat DEFAULT_DELEGATE =
      new AccessibilityDelegateCompat();
  private final AccessibilityDelegateCompat mOriginal;
  private String mId;

  private PlatformAccessibilityIdDelegate(AccessibilityDelegateCompat original, String id) {
    mOriginal = original;
    mId = id;
  }

  static void setId(View host, @Nullable String id) {
    AccessibilityDelegateCompat current = ViewCompat.getAccessibilityDelegate(host);
    if (current instanceof PlatformAccessibilityIdDelegate) {
      PlatformAccessibilityIdDelegate delegate = (PlatformAccessibilityIdDelegate) current;
      if (id != null) {
        delegate.mId = id;
      } else if (delegate.mOriginal == DEFAULT_DELEGATE) {
        host.setAccessibilityDelegate(null);
      } else {
        ViewCompat.setAccessibilityDelegate(host, delegate.mOriginal);
      }
    } else if (id != null) {
      ViewCompat.setAccessibilityDelegate(host,
          new PlatformAccessibilityIdDelegate(current != null ? current : DEFAULT_DELEGATE, id));
    }
  }

  @Override
  public void onInitializeAccessibilityNodeInfo(View host, AccessibilityNodeInfoCompat info) {
    mOriginal.onInitializeAccessibilityNodeInfo(host, info);
    info.setViewIdResourceName(mId);
  }

  @Override
  public AccessibilityNodeProviderCompat getAccessibilityNodeProvider(View host) {
    return mOriginal.getAccessibilityNodeProvider(host);
  }

  @Override
  public boolean performAccessibilityAction(View host, int action, Bundle args) {
    return mOriginal.performAccessibilityAction(host, action, args);
  }

  @Override
  public boolean dispatchPopulateAccessibilityEvent(View host, AccessibilityEvent event) {
    return mOriginal.dispatchPopulateAccessibilityEvent(host, event);
  }

  @Override
  public void onInitializeAccessibilityEvent(View host, AccessibilityEvent event) {
    mOriginal.onInitializeAccessibilityEvent(host, event);
  }

  @Override
  public void onPopulateAccessibilityEvent(View host, AccessibilityEvent event) {
    mOriginal.onPopulateAccessibilityEvent(host, event);
  }

  @Override
  public boolean onRequestSendAccessibilityEvent(
      ViewGroup host, View child, AccessibilityEvent event) {
    return mOriginal.onRequestSendAccessibilityEvent(host, child, event);
  }

  @Override
  public void sendAccessibilityEvent(View host, int eventType) {
    mOriginal.sendAccessibilityEvent(host, eventType);
  }

  @Override
  public void sendAccessibilityEventUnchecked(View host, AccessibilityEvent event) {
    mOriginal.sendAccessibilityEventUnchecked(host, event);
  }
}
