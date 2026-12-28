// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.behavior.ui.frame;

import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.Message;
import androidx.annotation.Nullable;
import androidx.annotation.UiThread;
import com.lynx.tasm.LynxTemplateRender;
import com.lynx.tasm.LynxViewBuilder;
import com.lynx.tasm.ThreadStrategyForRendering;
import com.lynx.tasm.behavior.LynxContext;
import java.util.ArrayList;
import java.util.HashSet;

@UiThread
final class FrameManager {
  private static final String KEY = FrameManager.class.getName();
  private static final Handler sMainHandler = new Handler(Looper.getMainLooper());
  @Nullable private Batch mBatch;

  static FrameManager getOrCreateFrameManager(LynxContext context) {
    FrameManager manager = context.getSharedData(KEY, FrameManager.class);
    if (manager == null) {
      manager = new FrameManager();
      context.putSharedData(KEY, manager);
    }
    return manager;
  }

  Batch configure(LynxViewBuilder builder) {
    builder.setThreadStrategyForRendering(ThreadStrategyForRendering.MOST_ON_TASM);
    builder.setEnableMultiAsyncThread(true);
    if (mBatch == null) {
      mBatch = new Batch();
      // Collect children created in this UI turn, regardless of the host's engine thread.
      // A frame without a bundle has no renderer yet and cannot delay the batch.
      postAsync(() -> {
        Batch batch = mBatch;
        mBatch = null;
        batch.finishLoading();
      });
    }
    return mBatch;
  }

  private static void postAsync(Runnable task) {
    Message message = Message.obtain(sMainHandler, task);
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP_MR1) {
      message.setAsynchronous(true);
    }
    message.sendToTarget();
  }

  static final class Batch {
    private final ArrayList<LynxFrameView> mFrames = new ArrayList<>();
    private HashSet<LynxFrameView> mPending;

    boolean add(LynxFrameView frame, LynxTemplateRender render) {
      // An engine without a task runner cannot signal completion.
      if (render.getEngineProxy() == null) {
        return false;
      }
      render.setEnableUIFlush(false);
      mFrames.add(frame);
      return true;
    }

    private void finishLoading() {
      // The host can deliver the viewport after the bundle. Enqueue markers
      // after both operations on each child's shared engine and layout runner.
      mPending = new HashSet<>(mFrames);
      for (LynxFrameView frame : mFrames) {
        // A hidden frame may have no layout. Do not wait for another UI turn.
        frame.loadPendingBundle();
        frame.runOnTasmThread(() -> ready(frame));
      }
    }

    void cancel(LynxFrameView frame) {
      if (mPending == null) {
        mFrames.remove(frame);
      } else {
        ready(frame);
      }
    }

    private synchronized void ready(LynxFrameView frame) {
      if (mPending.remove(frame) && mPending.isEmpty()) {
        postAsync(this::flush);
      }
    }

    private void flush() {
      for (LynxFrameView frame : mFrames) {
        frame.processRender();
      }
    }
  }
}
