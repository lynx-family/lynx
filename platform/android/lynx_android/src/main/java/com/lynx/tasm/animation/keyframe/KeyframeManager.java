// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.animation.keyframe;

import android.text.TextUtils;
import android.view.View;
import androidx.annotation.Nullable;
import androidx.annotation.RestrictTo;
import com.lynx.tasm.animation.AnimationInfo;
import com.lynx.tasm.animation.keyframe.LynxKeyframeAnimator.Routed;
import com.lynx.tasm.behavior.PropertyIDConstants;
import com.lynx.tasm.behavior.PropsConstants;
import com.lynx.tasm.behavior.StyleConstants;
import com.lynx.tasm.behavior.StylesDiffMap;
import com.lynx.tasm.behavior.ui.LynxUI;
import com.lynx.tasm.utils.UIThreadUtils;
import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.HashMap;

// Some acronyms are used as the letters are so long.
// kf is keyframe, opa is opacity, tran is translation or transform
// rot is rotation, sca is scale, bColor is backgroundColor

public class KeyframeManager {
  private WeakReference<LynxUI> mUI;
  private AnimationInfo[] mInfos;
  private HashMap<String, LynxKeyframeAnimator> mAnimators;

  private ArrayList<Routed> mRouted;
  private float[] mOpacity, mTransform;
  private View mRoutedView;
  private boolean mDetached;

  /** @hide */
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public interface Playback {
    int RELEASE = 0, START = 1, END = 2, CANCEL = 3, ITERATION = 4;
    boolean claim(int event, boolean active);
  }

  public boolean hasRoutedFrames() {
    return mRouted != null && !mRouted.isEmpty();
  }

  public float[] routedValue(boolean transform) {
    return transform ? mTransform : mOpacity;
  }

  private Routed find(long id) {
    if (mRouted != null) {
      for (int i = 0; i < mRouted.size(); i++) {
        if (mRouted.get(i).id == id) {
          return mRouted.get(i);
        }
      }
    }
    return null;
  }

  // cspell:ignore ANIMATIONITERATIONCOUNT ANIMATIONPLAYSTATE
  public boolean applyKeyframe(long id, long generation, String name, float[] opacity,
      float[] transform, long duration, long delay, int iterations, int direction, int fill,
      boolean paused, double localTime, Playback playback) {
    LynxUI<?> ui = getUI();
    if (!UIThreadUtils.isOnUiThread() || ui == null || ui.getView() == null
        || ui.isDetachedWithView()) {
      return false;
    }
    Routed frame = find(id);
    boolean reuse = opacity == null && transform == null;
    if (frame == null) {
      if (reuse) {
        return false;
      }
      frame = LynxKeyframeAnimator.createPlatformAnimation(ui, id, this);
    } else if (generation <= frame.generation) {
      return false;
    }
    if (!reuse && !frame.prepare(opacity, transform)) {
      return false;
    }
    if (mRouted == null) {
      mRouted = new ArrayList<>();
    }
    // Core resubmits retained effects in CSS declaration order.
    mRouted.remove(frame);
    mRoutedView = ui.getView();
    mRouted.add(frame);
    AnimationInfo info = new AnimationInfo(name, duration, delay, 0, 0, 0, 0, 0, 0,
        iterations < 0 ? (int) StyleConstants.ANIMATIONITERATIONCOUNT_INFINITE - 1 : iterations - 1,
        fill, direction,
        paused ? StyleConstants.ANIMATIONPLAYSTATE_PAUSED
               : StyleConstants.ANIMATIONPLAYSTATE_RUNNING);
    frame.apply(info, generation, localTime, playback, reuse);
    render();
    return true;
  }

  public void stopKeyframe(long id, long generation, boolean cancel) {
    if (!UIThreadUtils.isOnUiThread()) {
      UIThreadUtils.runOnUiThreadImmediately(() -> stopKeyframe(id, generation, cancel));
      return;
    }
    Routed frame = find(id);
    if (frame == null || frame.generation > generation) {
      return;
    }
    mRouted.remove(frame);
    frame.release(cancel);
    render();
  }

  // A list cell can get a play-state-only update after recycling. Keep the
  // prepared holders for this sign, never a playback handle or a View.
  public void releaseRouted(boolean keepTracks) {
    if (!hasRoutedFrames()) {
      return;
    }
    if (!UIThreadUtils.isOnUiThread()) {
      UIThreadUtils.runOnUiThreadImmediately(() -> releaseRouted(keepTracks));
      return;
    }
    for (Routed frame : mRouted) {
      frame.release(false);
    }
    if (!keepTracks) {
      mRouted.clear();
    }
    render();
    mRoutedView = null;
    mOpacity = mTransform = null;
  }
  /** @endhide */ // cspell:ignore endhide

  // Only the last visible CSS declaration owns a property, independent of
  // the order in which Android invokes the individual animators.
  void updateProperty(boolean transform) {
    if (!mDetached) {
      render(transform);
    }
  }

  void render() {
    render(false);
    render(true);
    if (mRouted.isEmpty()) {
      mRoutedView = null;
    }
  }

  private void render(boolean transform) {
    LynxUI<?> ui = getUI();
    if (ui == null || mRoutedView == null) {
      return;
    }
    float[] value = null;
    for (int i = mRouted.size() - 1; i >= 0 && value == null; i--) {
      Routed frame = mRouted.get(i);
      value = transform ? frame.transform : frame.opacity;
    }
    if (value == null && routedValue(transform) == null) {
      return;
    }
    if (transform) {
      mTransform = value;
    } else {
      mOpacity = value;
    }
    ui.renderRoutedProperty(mRoutedView, transform);
  }

  public static boolean hasKeyframeAnimation(StylesDiffMap map) {
    return map.hasKey(PropsConstants.ANIMATION) || map.hasKey(PropertyIDConstants.Animation);
  }

  public KeyframeManager(LynxUI ui) {
    mUI = new WeakReference<>(ui);
    mAnimators = new HashMap<>();
  }

  @Nullable
  LynxUI getUI() {
    return mUI == null ? null : mUI.get();
  }

  @Nullable
  View getView() {
    return getUI().getView();
  }

  public void setAnimations(AnimationInfo[] infos) {
    mInfos = infos;
  }

  public void setAnimation(AnimationInfo info) {
    mInfos = new AnimationInfo[] {info};
  }

  public void notifyAnimationUpdated() {
    if (mInfos == null || (getUI().getHeight() == 0 && getUI().getWidth() == 0)) {
      return;
    }
    HashMap<String, LynxKeyframeAnimator> animators = new HashMap<>();
    for (AnimationInfo info : mInfos) {
      if (info == null || TextUtils.isEmpty(info.getName())) {
        continue;
      }
      LynxKeyframeAnimator animator = (mAnimators != null ? mAnimators.get(info.getName()) : null);
      if (animator == null) {
        animator = new LynxKeyframeAnimator(getView(), getUI());
      } else {
        mAnimators.remove(info.getName());
      }
      animators.put(info.getName(), animator);
    }

    // Should destroy all animators that be removed by user firstly, then apply info to other
    // animators.
    if (mAnimators != null) {
      for (LynxKeyframeAnimator animator : mAnimators.values()) {
        animator.destroy();
      }
    }

    // Should ensure that animators apply info in order
    for (AnimationInfo info : mInfos) {
      if (info == null || TextUtils.isEmpty(info.getName())) {
        continue;
      }
      animators.get(info.getName()).apply(info);
    }

    mAnimators = animators;
  }

  public void endAllAnimation() {
    if (mAnimators == null) {
      return;
    }
    for (LynxKeyframeAnimator animator : mAnimators.values()) {
      animator.destroy();
    }
    mAnimators = null;
    mInfos = null;
  }

  public void notifyPropertyUpdated(String name, Object value) {
    if (mAnimators == null) {
      return;
    }
    for (LynxKeyframeAnimator animator : mAnimators.values()) {
      animator.notifyPropertyUpdated(name, value);
    }
  }

  public boolean hasAnimationRunning() {
    if (mRouted != null) {
      for (int i = 0; i < mRouted.size(); ++i) {
        if (mRouted.get(i).running()) {
          return true;
        }
      }
    }
    if (mAnimators != null) {
      for (LynxKeyframeAnimator animator : mAnimators.values()) {
        if (animator.isRunning()) {
          return true;
        }
      }
    }
    return false;
  }

  public void onAttach() {
    if (mDetached) {
      mDetached = false;
      if (hasRoutedFrames()) {
        render();
      }
    }
    if (mAnimators == null) {
      return;
    }
    for (LynxKeyframeAnimator animator : mAnimators.values()) {
      animator.onAttach();
    }
  }

  public void detachFromUI() {
    releaseRouted(false);
    mUI = null;
    if (mAnimators == null) {
      return;
    }
    for (LynxKeyframeAnimator animator : mAnimators.values()) {
      animator.detachFromUI();
    }
  }

  public void attachToUI(LynxUI ui) {
    mUI = new WeakReference<>(ui);
    if (mAnimators == null) {
      return;
    }
    for (LynxKeyframeAnimator animator : mAnimators.values()) {
      animator.attachToUI(ui);
    }
  }

  public void onDetach() {
    mDetached = true;
    if (mAnimators == null) {
      return;
    }
    for (LynxKeyframeAnimator animator : mAnimators.values()) {
      animator.onDetach();
    }
  }

  public void onDestroy() {
    releaseRouted(false);
    endAllAnimation();
  }
}
