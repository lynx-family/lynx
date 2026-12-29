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
import com.lynx.tasm.animation.transition.TransitionAnimationManager;
import com.lynx.tasm.behavior.PropertyIDConstants;
import com.lynx.tasm.behavior.PropsConstants;
import com.lynx.tasm.behavior.StylesDiffMap;
import com.lynx.tasm.behavior.ui.LynxUI;
import com.lynx.tasm.behavior.ui.UIShadowProxy;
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

  // Core resubmits every routed effect in declaration order, including on reorder.
  private final ArrayList<Routed> mRouted = new ArrayList<>();
  private boolean mHasOpacity, mHasTransform, mRoutedSuspended;

  /** @hide */
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public interface Playback {
    long currentTime();
    boolean claim(String event);
    void release();
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public boolean hasRoutedOpacity() {
    return mHasOpacity;
  }

  private Routed find(long id) {
    for (Routed effect : mRouted) {
      if (effect.id == id) {
        return effect;
      }
    }
    return null;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void applyRouted(long id, long generation, AnimationInfo info, float[] alpha,
      float[] transform, boolean reuse, Playback clock) {
    Routed effect = find(id);
    if ((effect != null && generation <= effect.generation) || (reuse && effect == null)) {
      clock.release();
      return;
    }
    if (effect == null) {
      effect = LynxKeyframeAnimator.createRouted(this, id);
    }
    if ((!mRoutedSuspended && !effect.ownsView())
        || (!reuse && !effect.prepare(alpha, transform))) {
      clock.release();
      stopRouted(id, generation, false);
      return;
    }
    mRouted.remove(effect);
    mRouted.add(effect);
    effect.generation = generation;
    effect.apply(info, clock, reuse, mRoutedSuspended);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void stopRouted(long id, long generation, boolean cancel) {
    Routed effect = find(id);
    if (effect != null && generation >= effect.generation) {
      mRouted.remove(effect);
      effect.stop(cancel);
      render();
    }
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void disposeRouted() {
    if (mRouted.isEmpty()) {
      return;
    }
    for (Routed effect : mRouted) {
      effect.stop(false);
    }
    mRouted.clear();
    render();
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void suspendRouted() {
    if (mRoutedSuspended) {
      return;
    }
    mRoutedSuspended = true;
    for (Routed effect : mRouted) {
      effect.suspend();
    }
    // The old View is still available, even if LynxUI is already marked detached.
    if (mHasOpacity || mHasTransform) {
      render(true);
    }
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public void resumeRouted() {
    LynxUI ui = getUI();
    if (!mRoutedSuspended || ui == null || ui.getView() == null || ui.isDetachedWithView()) {
      return;
    }
    mRoutedSuspended = false;
    for (int i = 0; i < mRouted.size(); ++i) {
      mRouted.get(i).resume(ui.getView());
    }
    render();
  }
  /** @endhide */ // cspell:ignore endhide

  void render() {
    render(false);
  }

  private void render(boolean clear) {
    LynxUI ui = getUI();
    if (ui == null || ui.getView() == null || (!clear && ui.isDetachedWithView())) {
      return;
    }
    float[] alpha = null, transform = null;
    for (int i = mRoutedSuspended ? -1 : mRouted.size() - 1;
         i >= 0 && (alpha == null || transform == null); --i) {
      Routed effect = mRouted.get(i);
      if (alpha == null) {
        alpha = effect.opacity();
      }
      if (transform == null) {
        transform = effect.transform();
      }
    }
    View view = ui.getView();
    if (alpha != null) {
      view.setAlpha(alpha[0]);
    } else if (mHasOpacity) {
      TransitionAnimationManager transitions = ui.getTransitionAnimator();
      view.setAlpha(transitions == null ? ui.getAlpha() : transitions.routedOpacity(ui.getAlpha()));
    }
    if (transform != null || mHasTransform) {
      ui.getBackgroundManager().setRoutedTransform(view, transform);
    }
    mHasOpacity = alpha != null;
    mHasTransform = transform != null;
    if (ui.getParent() instanceof UIShadowProxy) {
      ((UIShadowProxy) ui.getParent()).notifyAnimating();
    }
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
    return mUI.get();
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
    for (Routed effect : mRouted) {
      if (effect.running()) {
        return true;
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
    if (mAnimators == null) {
      return;
    }
    for (LynxKeyframeAnimator animator : mAnimators.values()) {
      animator.onAttach();
    }
  }

  public void detachFromUI() {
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
    if (mAnimators == null) {
      return;
    }
    for (LynxKeyframeAnimator animator : mAnimators.values()) {
      animator.onDetach();
    }
  }

  public void onDestroy() {
    endAllAnimation();
  }
}
