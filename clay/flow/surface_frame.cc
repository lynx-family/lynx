// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/flow/surface_frame.h"

#include <limits>
#include <utility>

#include "base/trace/native/trace_event.h"
#include "clay/fml/logging.h"

namespace clay {

SurfaceFrame::SurfaceFrame(clay::GrSurfacePtr surface,
                           FramebufferInfo framebuffer_info,
                           const EncodeCallback& encode_callback,
                           const SubmitCallback& submit_callback,
                           skity::Vec2 frame_size,
                           std::unique_ptr<GLContextResult> context_result)
    : surface_(std::move(surface)),
      framebuffer_info_(std::move(framebuffer_info)),
      encode_callback_(encode_callback),
      submit_callback_(submit_callback),
      context_result_(std::move(context_result)) {
  FML_DCHECK(submit_callback_);
  if (surface_) {
    [[maybe_unused]] bool clear = !framebuffer_info_.supports_partial_repaint;
    canvas_ = SURFACE_GET_CANVAS(surface_, clear);
  }
}

clay::GrCanvas* SurfaceFrame::GetCanvas() { return canvas_; }

clay::GrSurfacePtr SurfaceFrame::GetSurface() const { return surface_; }

bool SurfaceFrame::Prepare(std::optional<skity::Rect> damage) {
  if (prepare_result_) return *prepare_result_;
  const auto& target = framebuffer_info_.back_buffer_ready;
  auto ready = target ? target->lock() : nullptr;
  if (!target || ready) {
    // With no damage hint Windows skips binding. Otherwise this call must
    // confirm the acquired back buffer, even if the last frame succeeded.
    if (ready) *ready = !damage.has_value();
    if (prepared_callback_) prepared_callback_(damage);
  }
  prepare_result_ = !target || (ready && *ready);
  return *prepare_result_;
}

bool SurfaceFrame::Encode() {
  TRACE_EVENT("clay", "SurfaceFrame::Encode");
  if (encoded_ || !prepare_result_.value_or(true)) {
    return false;
  }

  encoded_ = PerformEncode();

  return encoded_;
}

std::pair<SurfaceFrame::SubmitCallback, SurfaceFrame::SubmitInfo>
SurfaceFrame::PrepareSubmit() {
  if (!encoded_ && !Encode()) {
    return {nullptr, {}};
  }

  return {[submitted = submitted_,
           submit_callback = submit_callback_](const SubmitInfo& info) {
            if (*submitted) {
              FML_LOG(ERROR) << "Surface frame already submitted.";
              return false;
            }
            *submitted = true;
            return submit_callback(info);
          },
          submit_info_};
}

bool SurfaceFrame::Submit() {
  auto [submit_callback, submit_info] = PrepareSubmit();
  if (submit_callback == nullptr) {
    return false;
  }
  return submit_callback(std::move(submit_info));
}

bool SurfaceFrame::PerformEncode() {
  if (encode_callback_ == nullptr) {
    return false;
  }

  if (encode_callback_(*this, GetCanvas())) {
    return true;
  }
  return false;
}

}  // namespace clay
