// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/lynx_adaptor/recorded_display_list_builder.h"

#include <utility>

#include "skity/graphic/paint.hpp"
#include "skity/recorder/picture_recorder.hpp"
#include "skity/render/canvas.hpp"

namespace lynx::tasm {
namespace {

template <typename Box>
skity::RRect ToRRect(const Box& box, const skity::Rect& bounds) {
  const auto rect = skity::Rect::MakeXYWH(bounds.Left() + box.x,
                                          bounds.Top() + box.y, box.w, box.h);
  if (!box.has_radii) {
    return skity::RRect::MakeRect(rect);
  }
  const auto& r = box.radii;
  const skity::Vec2 radii[] = {
      {r[0], r[1]}, {r[2], r[3]}, {r[4], r[5]}, {r[6], r[7]}};
  skity::RRect result;
  result.SetRectRadii(rect, radii);
  return result;
}

struct Scope {
  skity::Rect bounds;
  size_t clip_depth;
};

}  // namespace

class SkityContentRecorder {
 public:
  explicit SkityContentRecorder(const fml::RefPtr<clay::GPUUnrefQueue>& queue)
      : queue_(queue) {}

  bool Record(const DisplayListItem& item) {
    const auto& op = item.payload;
    switch (item.type) {
      case DisplayListOpType::kBegin: {
        auto bounds = skity::Rect::MakeWH(op.begin.w, op.begin.h);
        if (scopes_.empty()) {
          root_bounds_ = bounds;
        } else {
          const auto& parent = scopes_.back().bounds;
          bounds = bounds.MakeOffset(parent.Left() + op.begin.x,
                                     parent.Top() + op.begin.y);
        }
        scopes_.push_back({bounds, clips_.size()});
        return true;
      }
      case DisplayListOpType::kEnd:
        if (scopes_.empty()) return false;
        while (clips_.size() > scopes_.back().clip_depth) {
          if (canvas_) canvas_->Restore();
          clips_.pop_back();
        }
        scopes_.pop_back();
        return true;
      case DisplayListOpType::kRecordBox:
        boxes_.push_back(op.record_box);
        return true;
      case DisplayListOpType::kClipRect:
        if (scopes_.empty()) return false;
        clips_.push_back(ToRRect(op.clip_rect, scopes_.back().bounds));
        if (canvas_) ApplyClip(clips_.back());
        return true;
      case DisplayListOpType::kFill: {
        if (scopes_.empty()) return false;
        const auto& bounds = scopes_.back().bounds;
        const auto index = op.fill.clip_index;
        if (index == -1) {
          Fill(skity::RRect::MakeRect(bounds), op.fill.color);
        } else if (static_cast<size_t>(index) < boxes_.size()) {
          Fill(ToRRect(boxes_[index], bounds), op.fill.color);
        } else {
          return false;
        }
        return true;
      }
      default:
        return false;
    }
  }

  std::unique_ptr<clay::Picture> FinishPicture() {
    if (!canvas_) return nullptr;
    canvas_->RestoreToCount(1);
    canvas_ = nullptr;
    auto picture = fml::MakeRefCounted<clay::PictureSkity>(
        clay::DynamicOps{}, recorder_->FinishRecording());
    recorder_.reset();
    return std::make_unique<clay::Picture>(
        clay::GPUObject(std::move(picture), queue_));
  }

  const auto& Clips() const { return clips_; }
  const auto& RootBounds() const { return root_bounds_; }
  bool Complete() const { return scopes_.empty(); }

 private:
  void ApplyClip(const skity::RRect& clip) {
    canvas_->Save();
    canvas_->ClipRRect(clip);
  }

  void Fill(const skity::RRect& box, uint32_t color) {
    if (box.IsEmpty() || (color >> 24) == 0) return;
    if (!canvas_) {
      recorder_ = std::make_unique<skity::PictureRecorder>();
      skity::DisplayListBuildOptions options;
      options.build_rtree = true;
      // Overflow can scroll into view. Only explicit clips limit recording.
      recorder_->BeginRecording(skity::Rect::MakeLTRB(-1e9f, -1e9f, 1e9f, 1e9f),
                                options);
      canvas_ = recorder_->GetRecordingCanvas();
      for (const auto& clip : clips_) ApplyClip(clip);
    }
    skity::Paint paint;
    paint.SetColor(color);
    paint.SetAntiAlias(true);
    paint.SetStyle(skity::Paint::kFill_Style);
    canvas_->DrawRRect(box, paint);
  }

  fml::RefPtr<clay::GPUUnrefQueue> queue_;
  std::unique_ptr<skity::PictureRecorder> recorder_;
  skity::Canvas* canvas_ = nullptr;
  skity::Rect root_bounds_;
  std::vector<Scope> scopes_;
  std::vector<skity::RRect> clips_;
  std::vector<decltype(DisplayListItem::payload.record_box)> boxes_;
};

RecordedDisplayListBuilder::RecordedDisplayListBuilder(
    const fml::RefPtr<clay::GPUUnrefQueue>& queue)
    : recorder_(std::make_unique<SkityContentRecorder>(queue)) {}

RecordedDisplayListBuilder::~RecordedDisplayListBuilder() = default;

void RecordedDisplayListBuilder::Record(const DisplayListItem& item) {
  if (!valid_) return;
  if (item.type == DisplayListOpType::kDrawView) {
    Flush();
    const auto& view = item.payload.draw_view;
    items_.emplace_back(
        Child{view.view_id, view.offset_x, view.offset_y, recorder_->Clips()});
  } else {
    valid_ = recorder_->Record(item);
  }
}

void RecordedDisplayListBuilder::Flush() {
  if (auto picture = recorder_->FinishPicture()) {
    items_.emplace_back(std::move(picture));
  }
}

void RecordedDisplayListBuilder::Finish(bool clip_bounds) {
  valid_ = valid_ && recorder_->Complete();
  if (valid_) {
    Flush();
    // Fragment decides root clipping only after drawing the entire subtree.
    if (clip_bounds)
      root_clip_ = skity::RRect::MakeRect(recorder_->RootBounds());
  } else {
    items_.clear();
  }
  recorder_.reset();
}

}  // namespace lynx::tasm
