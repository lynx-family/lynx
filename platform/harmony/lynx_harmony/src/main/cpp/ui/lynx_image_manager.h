// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_LYNX_IMAGE_MANAGER_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_LYNX_IMAGE_MANAGER_H_

#include <native_drawing/drawing_canvas.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "base/include/closure.h"
#include "core/renderer/ui_wrapper/painting/public/paint_image.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/image_drawable.h"

namespace lynx {
namespace tasm {
namespace harmony {

class ImageData;
class LynxContext;
class UIBase;

class LynxImageManager final
    : public std::enable_shared_from_this<LynxImageManager>,
      public ImageDrawable::ImageAnimationListener {
 public:
  explicit LynxImageManager(std::weak_ptr<LynxContext> context);
  ~LynxImageManager();

  void UpdatePaintInfo(const ImagePaintInfo& paint_info,
                       uint32_t changes = ImagePaintInfo::kAllChanged);
  void RequestImage(int32_t sign, std::string src, float width, float height,
                    int32_t event_mask);
  void SetTarget(const std::weak_ptr<UIBase>& target);
  void UpdateBounds(float width, float height, float scale_density);
  void Draw(OH_Drawing_Canvas* canvas);
  int32_t GetSign() const { return sign_; }
  bool InvokeUIMethod(
      const std::string& method,
      base::MoveOnlyClosure<void, int32_t, const lepus::Value&>& callback);
  uint32_t GetImageWidth() const;
  uint32_t GetImageHeight() const;
  void onAnimationStart() override;
  void onAnimationRepeat() override;
  void onAnimationStop() override;

 private:
  enum DirtyFlag : uint8_t {
    kRequestDirty = 1 << 0,
    kPaintDirty = 1 << 1,
    kAutoplayDirty = 1 << 2,
    kLoopCountDirty = 1 << 3,
  };
  void RequestPlaceholder(uint64_t generation);
  void RunForRequest(uint64_t generation,
                     std::function<void(LynxImageManager&)> callback);
  void ApplyPaintInfo();
  void ApplyImage();
  void OnImageLoadSuccess(float image_width, float image_height,
                          float view_width, float view_height);
  void AutoSizeIfNeeded(float image_width, float image_height, float view_width,
                        float view_height);
  void OnImageLoadFailure(int32_t error_code, const std::string& error_message);

  std::weak_ptr<LynxContext> context_;
  int32_t sign_{-1};
  int32_t event_mask_{0};
  ImagePaintInfo paint_info_;
  std::shared_ptr<ImageData> image_;
  std::shared_ptr<ImageData> placeholder_image_;
  std::unique_ptr<ImageDrawable> drawable_;
  float scale_density_{1.f};
  float width_{0.f};
  float height_{0.f};
  bool has_bounds_{false};
  uint64_t request_generation_{0};
  uint8_t dirty_flags_{kRequestDirty | kPaintDirty | kAutoplayDirty |
                       kLoopCountDirty};
  std::string source_;
  float view_width_{0.f};
  float view_height_{0.f};
};

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_LYNX_IMAGE_MANAGER_H_
