// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "lynx_clay/box_recorder_clay.h"

#include <cstddef>
#include <cstdint>

#include "clay/gfx/graphics_canvas.h"
#include "clay/gfx/paint_recorder.h"
#include "gfx/public/display_list_reader.h"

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

class BoxRecorder {
 public:
  explicit BoxRecorder(const fml::RefPtr<clay::GPUUnrefQueue>& queue)
      : recorder_(queue) {}

  bool Record(const DisplayList& list, RecordedContentClay& content) {
    std::vector<Scope> scopes;
    // RecordBox indices span the list. Borrow the geometry until its fill
    // supplies the local origin, without copying every set of corner radii.
    std::vector<const DisplayListItem*> boxes;
    DisplayListReader reader(list);
    while (reader.HasNext()) {
      const auto& item = reader.Next();
      const auto& op = item.payload;
      switch (item.type) {
        case DisplayListOpType::kBegin: {
          // The parent DrawView already positions the owning renderer.
          auto bounds = skity::Rect::MakeWH(op.begin.w, op.begin.h);
          if (!scopes.empty()) {
            const auto& parent = scopes.back().bounds;
            bounds = bounds.MakeOffset(parent.Left() + op.begin.x,
                                       parent.Top() + op.begin.y);
          }
          scopes.push_back({bounds, clips_.size()});
          if (scopes.size() == 1 && list.RootNeedClipBounds()) {
            Clip(skity::RRect::MakeRect(bounds));
          }
          break;
        }
        case DisplayListOpType::kEnd:
          if (scopes.empty()) {
            return false;
          }
          while (clips_.size() > scopes.back().clip_depth) {
            if (recorder_.IsRecording()) {
              recorder_.Canvas()->Restore();
            }
            clips_.pop_back();
          }
          scopes.pop_back();
          break;
        case DisplayListOpType::kRecordBox:
          boxes.push_back(&item);
          break;
        case DisplayListOpType::kClipRect: {
          if (scopes.empty()) {
            return false;
          }
          const auto& bounds = scopes.back().bounds;
          Clip(ToRRect(op.clip_rect, bounds));
          break;
        }
        case DisplayListOpType::kFill: {
          if (scopes.empty()) {
            return false;
          }
          const auto& bounds = scopes.back().bounds;
          const auto index = op.fill.clip_index;
          if (index == -1) {
            Fill(skity::RRect::MakeRect(bounds), op.fill.color);
          } else if (static_cast<size_t>(index) < boxes.size()) {
            Fill(ToRRect(boxes[index]->payload.record_box, bounds),
                 op.fill.color);
          } else {
            return false;
          }
          break;
        }
        case DisplayListOpType::kDrawView: {
          Flush(content);
          const auto& view = op.draw_view;
          content.items.emplace_back(RecordedContentClay::Child{
              view.view_id, view.offset_x, view.offset_y, clips_});
          break;
        }
        case DisplayListOpType::kText:
        case DisplayListOpType::kImage:
        case DisplayListOpType::kCustom:
        case DisplayListOpType::kBorder:
        case DisplayListOpType::kLinearGradient:
        case DisplayListOpType::kBoxShadow:
        case DisplayListOpType::kBackgroundImage:
        case DisplayListOpType::kRadialGradient:
        case DisplayListOpType::kClipPath:
        case DisplayListOpType::kConicGradient:
          return false;
        default:
          // Unknown fixed-size opcodes are skipped by protocol readers.
          break;
      }
    }
    Flush(content);
    return scopes.empty();
  }

 private:
  void ApplyClip(const skity::RRect& clip) {
    auto* canvas = recorder_.Canvas();
    canvas->Save();
    if (clip.IsRect()) {
      canvas->ClipRect(clip.GetRect(), false);
    } else {
      canvas->ClipRRect(clip, true);
    }
  }

  void Clip(const skity::RRect& clip) {
    clips_.push_back(clip);
    if (recorder_.IsRecording()) {
      ApplyClip(clip);
    }
  }

  void Fill(const skity::RRect& box, uint32_t color) {
    if (box.IsEmpty() || (color >> 24) == 0) {
      return;
    }
    if (!recorder_.IsRecording()) {
      // Overflow can scroll into view. Only explicit clips limit recording.
      recorder_.BeginRecording(skity::Rect::MakeLTRB(-1e9f, -1e9f, 1e9f, 1e9f));
      for (const auto& clip : clips_) {
        ApplyClip(clip);
      }
    }
    clay::Paint paint;
    paint.setColor(color).setAntiAlias(true);
    if (box.IsRect()) {
      recorder_.Canvas()->DrawRect(box.GetRect(), paint);
    } else {
      recorder_.Canvas()->DrawRRect(box, paint);
    }
  }

  void Flush(RecordedContentClay& content) {
    if (recorder_.IsRecording()) {
      recorder_.Canvas()->RestoreToCount(1);
      content.items.emplace_back(recorder_.FinishRecordingAsPicture());
    }
  }

  clay::PaintRecorder recorder_;
  std::vector<skity::RRect> clips_;
};

}  // namespace

std::shared_ptr<const RecordedContentClay> RecordBoxContent(
    const DisplayList& list, const fml::RefPtr<clay::GPUUnrefQueue>& queue) {
  auto content = std::make_shared<RecordedContentClay>();
  return BoxRecorder(queue).Record(list, *content) ? content : nullptr;
}

}  // namespace lynx::tasm
