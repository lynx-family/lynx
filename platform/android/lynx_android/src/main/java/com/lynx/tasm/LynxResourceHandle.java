// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm;

import android.content.Context;
import android.content.res.AssetManager;
import androidx.annotation.NonNull;
import com.lynx.tasm.base.CalledByNative;
import com.lynx.tasm.base.CalledByNativeUnchecked;
import com.lynx.tasm.base.CleanupReference;
import com.lynx.tasm.service.security.ILynxSecurityService;
import com.lynx.tasm.service.security.ILynxSecurityTarget;
import com.lynx.tasm.service.security.SecurityResult;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;

/**
 * @apidoc
 * @brief Describes one immutable resource snapshot that can be consumed by Lynx. Invalidating
 *     this Java object releases its ownership without interrupting native consumers that already
 *     retained the snapshot.
 */
public final class LynxResourceHandle {
  private static final String ASSETS_SCHEME = "assets://";
  private static final String LYNX_ASSETS_SCHEME = "lynx_assets://";

  private final String sourcePath;
  private final long nativePtr;
  private final CleanupReference cleanupReference;

  private LynxResourceHandle(String sourcePath) {
    this(sourcePath,
        nativeCreateFromFilePath(
            sourcePath == null ? null : sourcePath.getBytes(StandardCharsets.UTF_8)));
  }

  private LynxResourceHandle(String sourcePath, long ptr) {
    this.sourcePath = sourcePath;
    nativePtr = ptr;
    // Capture only the holder pointer, not this handle. Invalidation releases the
    // snapshot; GC releases the holder after all JNI calls on this object finish.
    cleanupReference = new CleanupReference(this, () -> nativeRelease(ptr), false);
  }

  // Independent ownership of exactly the same immutable snapshot, without a file reread.
  LynxResourceHandle retain() {
    return new LynxResourceHandle(sourcePath, nativeRetain());
  }

  // Debug-only byte export (e.g., DevTool page reload). Production paths consume the native
  // snapshot directly without copying into the Java heap.
  byte[] readAllBytes() {
    return nativeReadAllBytes();
  }

  /**
   * @apidoc
   * @brief Creates a reusable resource handle for an absolute local file path.
   * @param filePath An absolute local filesystem path. URI-form and relative paths are not
   *     supported.
   * @return A resource handle that synchronously caches the file bytes or read failure during this
   *     call. Create a new handle to retry a failed read.
   * @throws IllegalArgumentException If `filePath` is null, empty, relative, or URI-form.
   */
  @NonNull
  public static LynxResourceHandle fromFilePath(@NonNull String filePath) {
    return new LynxResourceHandle(filePath);
  }

  /**
   * @apidoc
   * @brief Creates a reusable resource handle for an asset packaged in the application.
   * @param context The context used to open the application's assets.
   * @param assetPath A path relative to the application's assets root. An `assets://` or
   *     `lynx_assets://` prefix is removed before the asset is opened.
   * @return A resource handle that synchronously caches the asset bytes during this call. Create a
   *     new handle to retry a failed read.
   * @throws IllegalArgumentException If `context` or `assetPath` is null, `assetPath` is empty or
   *     absolute, or the asset cannot be read.
   */
  @NonNull
  public static LynxResourceHandle fromAssets(@NonNull Context context, @NonNull String assetPath) {
    if (context == null) {
      throw new IllegalArgumentException("Context must not be null");
    }
    return new LynxResourceHandle(assetPath,
        nativeCreateFromAssets(
            context.getAssets(), normalizeAssetPath(assetPath).getBytes(StandardCharsets.UTF_8)));
  }

  private static String normalizeAssetPath(String assetPath) {
    if (assetPath == null || assetPath.isEmpty()) {
      throw new IllegalArgumentException("Asset path must not be empty");
    }
    String path = assetPath;
    if (path.startsWith(LYNX_ASSETS_SCHEME)) {
      path = path.substring(LYNX_ASSETS_SCHEME.length());
    } else if (path.startsWith(ASSETS_SCHEME)) {
      path = path.substring(ASSETS_SCHEME.length());
    }
    if (path.isEmpty()) {
      throw new IllegalArgumentException("Asset path must not be empty");
    }
    if (path.startsWith("/")) {
      throw new IllegalArgumentException("Asset path must be relative to the assets root");
    }
    return path;
  }

  /**
   * @apidoc
   * @brief Returns the source path described by this handle.
   * @return The absolute local file path supplied to `fromFilePath`, or the asset path supplied to
   *     `fromAssets`.
   */
  @NonNull
  public String getFilePath() {
    return sourcePath;
  }

  /**
   * @apidoc
   * @brief Returns the immutable snapshot size in bytes.
   * @return The byte length, or `-1` when the data is unavailable or this handle has been
   *     invalidated.
   */
  public long getSize() {
    return nativeGetSize();
  }

  /**
   * @apidoc
   * @brief Returns whether this handle still owns a native resource description.
   * @return `true` until `invalidate` is called; otherwise `false`.
   */
  public boolean isValid() {
    return nativeIsValid();
  }

  /**
   * @apidoc
   * @brief Invalidates this handle's native ownership. Calling this method more than once is safe.
   */
  public void invalidate() {
    nativeInvalidate();
  }

  @CalledByNative
  private long getNativePtr() {
    return nativePtr;
  }

  @CalledByNativeUnchecked
  private static byte[] verifyResourceHandle(
      ILynxSecurityService service, ILynxSecurityTarget target, ByteBuffer buffer, String url) {
    if (service == null) {
      return null;
    }
    // A security delegate can retain the buffer (or a slice) in its verification
    // result. Give Java ownership independent of the native snapshot's lifetime.
    ByteBuffer ownedBuffer = ByteBuffer.allocateDirect(buffer.remaining());
    ownedBuffer.put(buffer).flip();
    SecurityResult result = service.verifyTASM(target, null, ownedBuffer.asReadOnlyBuffer(), url,
        ILynxSecurityService.LynxTasmType.TYPE_TEMPLATE);
    if (result != null && result.isVerified()) {
      return null;
    }
    String message =
        "template verify failed: " + (result == null ? "No policy result" : result.getErrorMsg());
    return message.getBytes(StandardCharsets.UTF_8);
  }

  private static native long nativeCreateFromFilePath(byte[] filePath);
  private static native long nativeCreateFromAssets(AssetManager assetManager, byte[] assetPath);
  private native long nativeGetSize();
  private native boolean nativeIsValid();
  private native void nativeInvalidate();
  private native byte[] nativeReadAllBytes();
  private native long nativeRetain();
  private static native void nativeRelease(long nativePtr);
}
