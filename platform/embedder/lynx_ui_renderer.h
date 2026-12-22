// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef PLATFORM_EMBEDDER_LYNX_UI_RENDERER_H_
#define PLATFORM_EMBEDDER_LYNX_UI_RENDERER_H_

#include <cstdint>
#include <memory>
#include <string>

#include "clay/public/clay.h"
#include "core/public/ui_delegate.h"
#include "platform/embedder/lynx_view_builder_priv.h"

namespace lynx {
namespace devtool {
namespace input {
class InputEventTarget;
}  // namespace input
}  // namespace devtool
namespace embedder {

class LynxViewClients;
class ClayInputEventTarget;
class CanvasHost;

// Abstract class for UI Renderer.
class LynxUIRenderer {
 public:
  static std::unique_ptr<LynxUIRenderer> CreateWithBuilder(
      lynx_view_builder_t* builder);

  static std::unique_ptr<LynxUIRenderer> CreateWindowlessUIRenderer(
      lynx_view_builder_t* builder);
  static bool SupportsSharedWindowlessGraphics();
  static bool SupportsSharedWindowGraphics(const lynx_view_builder_t* builder);

  explicit LynxUIRenderer(lynx_view_builder_t* builder)
      : width_(builder->frame.width),
        height_(builder->frame.height),
        pixel_ratio_(builder->screen_size.pixel_ratio) {}
  virtual ~LynxUIRenderer();

  LynxUIRenderer(const LynxUIRenderer&) = delete;
  LynxUIRenderer& operator=(const LynxUIRenderer&) = delete;

  virtual void SetParent(NativeWindow parent) = 0;

  virtual NativeWindow GetNativeWindow() = 0;

  virtual void SetPixelRatio(float pixel_ratio) { pixel_ratio_ = pixel_ratio; }
  virtual void SetFrame(float x, float y, float width, float height) {
    width_ = width;
    height_ = height;
  }

  float GetWidth() const { return width_; }

  float GetHeight() const { return height_; }

  float GetPixelRatio() const { return pixel_ratio_; }

  virtual void Reset() { CancelInputEvents(); }

  virtual bool AttachPlatformView(void* platform_view) { return false; }
  virtual void DetachPlatformView() {}

  std::shared_ptr<devtool::input::InputEventTarget> GetInputEventTarget();

  virtual void OnEnterForeground() = 0;

  virtual void OnEnterBackground() = 0;

  virtual void EmulateMouseEvent(const char* event_name, float x, float y,
                                 float delta_x, float delta_y) {}

  // Dispatches DevTool synthetic mouse input through Clay's pointer pipeline.
  void EmulateMouseSyntheticEvent(const char* event_type, float x, float y,
                                  const char* button, float delta_x,
                                  float delta_y, int modifiers,
                                  int click_count);

  // Dispatches DevTool synthetic touch input through Clay's pointer pipeline.
  void EmulateTouchSyntheticEvent(const char* event_type, float x, float y,
                                  const char* button, float delta_x,
                                  float delta_y, int modifiers,
                                  int click_count);

  virtual void Focus(int node_id) {}

  virtual void InsertText(const std::string& text) {}

  // Dispatches DevTool synthetic keys for key event bindings and shortcuts.
  void DispatchKeyEvent(const std::string& type, const std::string& key,
                        const std::string& text, int modifiers,
                        bool auto_repeat);

  virtual void InjectBubbleEvent(const char* params) {}

  virtual void RegisterNativeView(const char* name,
                                  lynx_native_view_creator creator,
                                  void* opaque) {}

  virtual lynx::tasm::UIDelegate* GetUIDelegate() = 0;

  virtual void RegisterIMEHandler(void* handler, void* opaque) = 0;

  virtual void AddClient(LynxViewClients* client) {}

  virtual CanvasHost* GetCanvasHost() { return nullptr; }

  // Called at the start of view release on the UI thread, while view-owned
  // clients are still alive. Stops client notifications before teardown.
  // Repeated calls must be safe.
  virtual void PrepareForDestroy() {}

  // TODO: Add more methods.

 protected:
  virtual void SendPointerEvent(const ClayPointerEvent& event) {}
  virtual void SendKeyEvent(const ClayKeyEvent& event) {}
  void CancelInputEvents();
  // Derived destructors must call this before tearing down their engine.
  void InvalidateInputEvents();

  float width_ = 0;
  float height_ = 0;
  float pixel_ratio_ = 1;

 private:
  // Converts logical coordinates to physical pixels and sends the event with
  // its device-specific lifecycle.
  void DispatchSyntheticPointerEvent(ClayPointerEvent event);
  std::shared_ptr<ClayInputEventTarget> input_event_target_;
};
}  // namespace embedder
}  // namespace lynx

#endif  // PLATFORM_EMBEDDER_LYNX_UI_RENDERER_H_
