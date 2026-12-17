// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.render;

import android.graphics.Canvas;
import android.graphics.Matrix;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.view.View;
import com.lynx.BuildConfig;
import com.lynx.tasm.behavior.ui.scroll.AndroidScrollView;
import java.util.Arrays;

// The display list describes clips before the host's CSS transform. Keep
// rounded paths in their own coordinate spaces and move only their origins.
final class ScrollClip {
  final Rect bounds = new Rect();
  boolean decorationsOnly;
  int saveCount;

  private Matrix transform;
  private Matrix inverse;
  private RectF local;
  private boolean transformClip;
  private Shapes shapes;
  private float[] origins;
  private boolean clipCorners;

  // Adjacent paint layers often share all their viewports, but have different
  // origins, transforms and lifetimes. Only share immutable local geometry.
  static final class Shapes {
    private static final int STRIDE = 10; // width, height and four (rx, ry) pairs.
    private final float[] values;
    private final Path[] paths;

    private Shapes(float[] values, Path[] paths) {
      this.values = values;
      this.paths = paths;
    }

    int count() {
      return paths.length;
    }

    static Shapes obtain(Shapes last, float[] clips, int count) {
      if (!BuildConfig.enable_web_positioning) {
        return null;
      }
      if (last != null && last.count() == count) {
        int i = 0;
        while (i < last.values.length && last.values[i] == clips[2 * count + i]) {
          ++i;
        }
        if (i == last.values.length) {
          return last;
        }
      }
      return new Shapes(
          Arrays.copyOfRange(clips, 2 * count, (2 + STRIDE) * count), new Path[count]);
    }

    // A path is only needed once a visible clip actually reaches a corner.
    Path path(int index) {
      if (!BuildConfig.enable_web_positioning) {
        return null;
      }
      if (paths[index] == null) {
        int offset = STRIDE * index;
        Path path = new Path();
        path.addRoundRect(new RectF(0, 0, values[offset], values[offset + 1]),
            Arrays.copyOfRange(values, offset + 2, offset + STRIDE), Path.Direction.CW);
        paths[index] = path;
      }
      return paths[index];
    }

    boolean overlapsCorner(int index, float x, float y, Rect bounds) {
      if (!BuildConfig.enable_web_positioning) {
        return false;
      }
      int offset = STRIDE * index;
      float left = bounds.left - x;
      float top = bounds.top - y;
      float right = x + values[offset] - bounds.right;
      float bottom = y + values[offset + 1] - bounds.bottom;
      // The native bounding clip already handles the straight edges.
      return (left < values[offset + 2] && top < values[offset + 3])
          || (right < values[offset + 4] && top < values[offset + 5])
          || (right < values[offset + 6] && bottom < values[offset + 7])
          || (left < values[offset + 8] && bottom < values[offset + 9]);
    }
  }

  boolean hasShapes(int count) {
    return BuildConfig.enable_web_positioning && shapes != null && shapes.count() == count;
  }

  boolean needsCanvas(View host) {
    // AndroidScrollView stores setClipBounds for its own overflow
    // handling. A projected outer viewport needs a separate canvas clip.
    return BuildConfig.enable_web_positioning
        && (decorationsOnly || clipCorners || transformClip || host instanceof AndroidScrollView);
  }

  void clipCanvas(Canvas canvas, View host) {
    if (!BuildConfig.enable_web_positioning) {
      return;
    }
    // Android starts onDraw in content coordinates for scrolling hosts.
    int scrollX = host != null ? host.getScrollX() : 0;
    int scrollY = host != null ? host.getScrollY() : 0;
    canvas.translate(scrollX, scrollY);
    if (transformClip) {
      canvas.concat(inverse);
      canvas.clipRect(local);
    } else {
      canvas.clipRect(bounds);
    }
    if (clipCorners) {
      for (int i = 0; i < shapes.count(); i++) {
        float x = origins[2 * i], y = origins[2 * i + 1];
        if (transformClip || shapes.overlapsCorner(i, x, y, bounds)) {
          canvas.translate(x, y);
          canvas.clipPath(shapes.path(i));
          canvas.translate(-x, -y);
        }
      }
    }
    if (transformClip) {
      canvas.concat(transform);
    }
    canvas.translate(-scrollX, -scrollY);
  }

  // Called after intersecting with the native frame clip, if present. Do
  // not assume other hosts contain their shadows or overflowing children.
  void resolveCorners() {
    if (!BuildConfig.enable_web_positioning) {
      return;
    }
    clipCorners = false;
    if (shapes == null || bounds.isEmpty()) {
      return;
    }
    for (int i = 0; i < shapes.count(); i++) {
      if (transformClip || shapes.overlapsCorner(i, origins[2 * i], origins[2 * i + 1], bounds)) {
        clipCorners = true;
        return;
      }
    }
  }

  void update(View view, int left, int top, int right, int bottom, float[] clips, int count,
      Shapes newShapes) {
    if (!BuildConfig.enable_web_positioning) {
      return;
    }
    // Origins are transient and the JNI buffer is shared by all layers.
    if (count == 0) {
      shapes = null;
    } else {
      if (newShapes != null) {
        shapes = newShapes;
      }
      if (origins == null || origins.length < 2 * count) {
        origins = new float[2 * count];
      }
      System.arraycopy(clips, 0, origins, 0, 2 * count);
    }
    transformClip = false;
    Matrix animation = android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.Q
        ? view.getAnimationMatrix()
        : null;
    if (right <= left || bottom <= top
        || (view.getMatrix().isIdentity() && (animation == null || animation.isIdentity()))) {
      bounds.set(left, top, Math.max(left, right), Math.max(top, bottom));
      return;
    }
    if (inverse == null) {
      transform = new Matrix();
      inverse = new Matrix();
      local = new RectF();
    }
    transform.set(view.getMatrix());
    if (animation != null) {
      transform.postConcat(animation);
    }
    if (!transform.invert(inverse)) {
      bounds.setEmpty();
      return;
    }
    transformClip = shapes != null || !inverse.rectStaysRect();
    local.set(left, top, right, bottom);
    inverse.mapRect(local);
    local.roundOut(bounds);
    local.set(left, top, right, bottom);
  }
}
