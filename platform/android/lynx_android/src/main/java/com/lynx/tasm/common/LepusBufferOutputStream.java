// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.tasm.common;

import com.lynx.tasm.TemplateData;
import com.lynx.tasm.base.CleanupReference;
import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.List;

/** Holds the native copies referenced by one encoded message. */
final class LepusBufferOutputStream extends ByteArrayOutputStream {
  private List<TemplateData> mCopies;
  private boolean mFinished;

  private void checkNotFinished() {
    if (mFinished) {
      throw new IllegalStateException("Encoding has finished");
    }
  }

  /** Copies the flushed native value and keeps it alive for the encoded buffer. */
  long copyNativeData(TemplateData data) {
    checkNotFinished();
    TemplateData copy = data.copyForLepusBuffer();
    if (copy == null) {
      return 0;
    }
    try {
      if (mCopies == null) {
        mCopies = new ArrayList<>();
      }
      mCopies.add(copy);
      return copy.getNativePtr();
    } catch (RuntimeException | Error e) {
      copy.recycle();
      throw e;
    }
  }

  /** Transfers the encoded bytes and their native copies to the returned buffer. */
  ByteBuffer toByteBuffer() {
    checkNotFinished();
    ByteBuffer buffer = ByteBuffer.allocateDirect(size());
    buffer.put(buf, 0, size());
    if (mCopies != null) {
      final List<TemplateData> copies = mCopies;
      new CleanupReference(buffer, () -> releaseCopies(copies), false);
      mCopies = null;
    }
    mFinished = true;
    return buffer;
  }

  /** Releases native copies still owned by the stream when encoding ends. */
  void release() {
    mFinished = true;
    if (mCopies != null) {
      releaseCopies(mCopies);
      mCopies = null;
    }
  }

  private static void releaseCopies(List<TemplateData> copies) {
    for (int i = 0; i < copies.size(); i++) {
      copies.get(i).recycle();
    }
  }
}
