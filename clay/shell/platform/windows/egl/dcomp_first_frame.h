// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_SHELL_PLATFORM_WINDOWS_EGL_DCOMP_FIRST_FRAME_H_
#define CLAY_SHELL_PLATFORM_WINDOWS_EGL_DCOMP_FIRST_FRAME_H_

#include <windows.h>

#include <functional>
#include <memory>

namespace clay::egl {

// Owned by one surface. Begin, Reset and completion run on the surface's
// rendering sequence (or Reset after that sequence has stopped).
class DCompFirstFrame {
 public:
  using Task = std::function<void()>;
  using Post = std::function<void(Task)>;

  DCompFirstFrame();
  ~DCompFirstFrame();
  DCompFirstFrame(const DCompFirstFrame&) = delete;
  DCompFirstFrame& operator=(const DCompFirstFrame&) = delete;

  // post must enqueue work, never run it inline on the Windows wait thread.
  HRESULT Begin(const std::function<HRESULT(HANDLE)>& enqueue, Post post,
                std::function<HRESULT()> commit, Task request_redraw);
  bool IsCommitted() const;
  bool DeferDrawIfPending();
  void Reset();

 private:
  struct Generation;
  struct Registration;
  std::shared_ptr<Generation> generation_;
};

// Retains a prepared backbuffer on WAS_STILL_DRAWING. All attempts, including
// deferred ones, are serialized on Raster. Reset discards the old generation.
class DCompPresentRetry {
 public:
  using PostLater =
      std::function<void(unsigned delay_ms, DCompFirstFrame::Task)>;
  void Schedule(std::function<HRESULT()> attempt, PostLater later,
                DCompFirstFrame::Task redraw);
  bool DeferDrawIfPending();
  void Reset() { pending_.reset(); }

 private:
  struct Pending;
  static void Post(const std::shared_ptr<Pending>& pending);
  std::shared_ptr<Pending> pending_;
};

}  // namespace clay::egl

#endif  // CLAY_SHELL_PLATFORM_WINDOWS_EGL_DCOMP_FIRST_FRAME_H_
