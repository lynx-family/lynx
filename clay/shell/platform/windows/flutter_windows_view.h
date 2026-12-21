// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_SHELL_PLATFORM_WINDOWS_FLUTTER_WINDOWS_VIEW_H_
#define CLAY_SHELL_PLATFORM_WINDOWS_FLUTTER_WINDOWS_VIEW_H_

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/fml/make_copyable.h"
#include "clay/gfx/geometry/float_rect.h"
#include "clay/shell/platform/windows/egl/manager.h"
#include "clay/shell/platform/windows/flutter_windows_engine.h"
#include "clay/shell/platform/windows/text_input_plugin_delegate.h"
#include "clay/shell/platform/windows/window_binding_handler.h"
#include "clay/shell/platform/windows/window_binding_handler_delegate.h"
#include "clay/shell/platform/windows/window_mouse_drop_handler.h"
#include "clay/shell/platform/windows/window_move_handler.h"
#include "skity/geometry/matrix.hpp"

namespace clay {
// ID for the window frame buffer.
inline constexpr uint32_t kWindowFrameBufferID = 0;

// An OS-windowing neutral abstration for flutter
// view that works with win32 hwnds and Windows::UI::Composition visuals.
class FlutterWindowsView : public WindowBindingHandlerDelegate,
                           public TextInputPluginDelegate {
 public:
  // Creates a FlutterWindowsView with the given implementor of
  // WindowBindingHandler.
  //
  // In order for object to render Flutter content the SetEngine method must
  // be called with a valid FlutterWindowsEngine instance.
  FlutterWindowsView(std::unique_ptr<WindowBindingHandler> window_binding);
  FlutterWindowsView(FlutterViewId view_id,
                     std::unique_ptr<WindowBindingHandler> window_binding);

  virtual ~FlutterWindowsView();

  // Get the view's unique identifier.
  FlutterViewId view_id() const;

  // Sends remove events for pointers currently owned by this view.
  void ReleasePointer(int32_t pointer_id);
  void ReleaseAllPointers();

  // Configures the window instance with an instance of a running Flutter
  // engine.
  void SetEngine(FlutterWindowsEngine* engine);

  // Creates rendering surface for Flutter engine to draw into.
  // Should be called before calling FlutterEngineRun using this view.
  bool CreateRenderSurface();
  // Overlay HWND creation is requested by Raster on the platform thread.
  // Finish GPU setup after that request has returned to Raster.
  bool FinishSharedOverlaySurface();

  // Return the currently configured WindowsRenderTarget.
  WindowsRenderTarget* GetRenderTarget() const;

  // Return the currently configured PlatformWindow.
  HWND GetWindowHandle() const;

  // Returns the engine backing this view.
  FlutterWindowsEngine* GetEngine();

  // Tells the engine to generate a new frame
  void ForceRedraw();

  bool MakeCurrent();

  bool SwapBuffers();

  // Callback for presenting a software bitmap.
  bool PresentSoftwareBitmap(const void* allocation, size_t row_bytes,
                             size_t height);

  // Send initial bounds to embedder.  Must occur after engine has
  // initialized.
  void SendInitialBounds();

  // |WindowBindingHandlerDelegate|
  void UpdateHighContrastEnabled(bool enabled) override;

  // Returns the frame buffer id for the engine to render to.
  uint32_t GetFrameBufferId(size_t width, size_t height);

  void SetDamageRegion(const clay::Rect& region);

  void SetPresentDamageRegion(const clay::Rect& region);

  std::optional<clay::Rect> GetDamageRegion();
  ClayColorSpace GetColorSpace() const;

  bool RequiresSurfaceYAxisFlip() const;

  int SurfaceHeight() const;

  skity::Matrix GetSurfaceTransformation() const;

  // Sets the cursor that should be used when the mouse is over the Flutter
  // content. See mouse_cursor.dart for the values and meanings of
  // cursor_name.
  void UpdateFlutterCursor(clay::CursorTypes cursor_name);

  // Sets the cursor directly from a cursor handle.
  void SetFlutterCursor(HCURSOR cursor);

  // |WindowBindingHandlerDelegate|
  void OnWindowSizeChanged(size_t width, size_t height) override;

  // |WindowBindingHandlerDelegate|
  void OnWindowRepaint() override;

  // |WindowBindingHandlerDelegate|
  void OnPointerMove(double x, double y, ClayPointerDeviceKind device_kind,
                     int32_t device_id, int modifiers_state) override;

  // |WindowBindingHandlerDelegate|
  void OnPointerDown(double x, double y, ClayPointerDeviceKind device_kind,
                     int32_t device_id,
                     ClayPointerMouseButtons button) override;

  // |WindowBindingHandlerDelegate|
  void OnPointerUp(double x, double y, ClayPointerDeviceKind device_kind,
                   int32_t device_id, ClayPointerMouseButtons button) override;

  // |WindowBindingHandlerDelegate|
  void OnPointerLeave(double x, double y, ClayPointerDeviceKind device_kind,
                      int32_t device_id = 0) override;

  // |WindowBindingHandlerDelegate|
  virtual void OnPointerPanZoomStart(int32_t device_id) override;

  // |WindowBindingHandlerDelegate|
  virtual void OnPointerPanZoomUpdate(int32_t device_id, double pan_x,
                                      double pan_y, double scale,
                                      double rotation) override;

  // |WindowBindingHandlerDelegate|
  virtual void OnPointerPanZoomEnd(int32_t device_id) override;

  // |WindowBindingHandlerDelegate|
  void OnText(const std::u16string&) override;

  // |WindowBindingHandlerDelegate|
  void OnKey(int key, int scancode, int action, char32_t character,
             bool extended, bool was_down, KeyEventCallback callback) override;

  // |WindowBindingHandlerDelegate|
  void OnComposeBegin() override;

  // |WindowBindingHandlerDelegate|
  void OnComposeCommit() override;

  // |WindowBindingHandlerDelegate|
  void OnComposeEnd() override;

  // |WindowBindingHandlerDelegate|
  void OnComposeChange(const std::u16string& text, int cursor_pos) override;

  // |WindowBindingHandlerDelegate|
  void OnScroll(double x, double y, double delta_x, double delta_y,
                int scroll_offset_multiplier, ClayPointerDeviceKind device_kind,
                int32_t device_id) override;

  // |WindowBindingHandlerDelegate|
  void OnScrollInertiaCancel(int32_t device_id) override;

  // |TextInputPluginDelegate|
  void OnCursorRectUpdated(const FloatRect& rect) override;

  // |TextInputPluginDelegate|
  void OnResetImeComposing() override;

  // |TextInputPluginDelegate|
  void OnTextInputClientChange(int client_id) override;

  // Called when a WM_ONCOMPOSITIONCHANGED message is received.
  void OnDwmCompositionChanged();

  void MoveWindow();

 protected:
  // Maps window-local coordinates into the engine's coordinate space.
  virtual void ConvertPointerPosition(double* x, double* y) {}

  virtual void NotifyWinEventWrapper(DWORD event, HWND hwnd, LONG idObject,
                                     LONG idChild);

 private:
  // Struct holding the state of an individual pointer. The engine doesn't
  // keep track of which buttons have been pressed, so it's the embedding's
  // responsibility.
  struct PointerState {
    // The device kind.
    ClayPointerDeviceKind device_kind = kClayPointerDeviceKindMouse;

    // A virtual pointer ID that is unique across all device kinds.
    int32_t pointer_id = 0;

    // True if the last event sent to Flutter had at least one button pressed.
    bool clay_state_is_down = false;

    // True if kAdd has been sent to Flutter. Used to determine whether
    // to send a kAdd event before sending an incoming pointer event, since
    // Flutter expects pointers to be added before events are sent for them.
    bool clay_state_is_added = false;

    // The currently pressed buttons, as represented in ClayPointerEvent.
    uint64_t buttons = 0;

    // The x position where the last pan/zoom started.
    double pan_zoom_start_x = 0;

    // The y position where the last pan/zoom started.
    double pan_zoom_start_y = 0;

    // The last pointer position sent to the engine.
    double physical_x = 0;
    double physical_y = 0;
  };

  // States a resize event can be in.
  enum class ResizeState {
    // When a resize event has started but is in progress.
    kResizeStarted,
    // After a resize event starts and the framework has been notified to
    // generate a frame for the right size.
    kFrameGenerated,
    // Default state for when no resize is in progress. Also used to indicate
    // that during a resize event, a frame with the right size has been
    // rendered
    // and the buffers have been swapped.
    kDone,
  };

  // Resize the surface to the desired size.
  //
  // If the dimensions have changed, this destroys the original surface and
  // creates a new one.
  //
  // This must be run on the raster thread. This binds the surface to the
  // current thread.
  //
  // Width and height are the surface's desired physical pixel dimensions.
  bool ResizeRenderSurface(size_t width, size_t height);

  // Sends a window metrics update to the Flutter engine using current window
  // dimensions in physical
  virtual void SendWindowMetrics(size_t width, size_t height,
                                 double dpi_scale) const;

  // Reports a mouse movement to Flutter engine.
  bool SendPointerMove(double x, double y, PointerState* state);

  // Reports mouse press to Flutter engine.
  bool SendPointerDown(double x, double y, PointerState* state);

  // Reports mouse release to Flutter engine.
  bool SendPointerUp(double x, double y, PointerState* state);

  // Reports mouse left the window client area.
  //
  // Win32 api doesn't have "mouse enter" event. Therefore, there is no
  // SendPointerEnter method. A mouse enter event is tracked then the "move"
  // event is called.
  bool SendPointerLeave(double x, double y, PointerState* state);

  bool SendPointerPanZoomStart(int32_t device_id, double x, double y);

  bool SendPointerPanZoomUpdate(int32_t device_id, double pan_x, double pan_y,
                                double scale, double rotation);

  bool SendPointerPanZoomEnd(int32_t device_id);

  // Reports a keyboard character to Flutter engine.
  void SendText(const std::u16string&);

  // Reports a raw keyboard message to Flutter engine.
  void SendKey(int key, int scancode, int action, char32_t character,
               bool extended, bool was_down, KeyEventCallback callback);

  // Reports an IME compose begin event.
  //
  // Triggered when the user begins editing composing text using a multi-step
  // input method such as in CJK text input.
  void SendComposeBegin();

  // Reports an IME compose commit event.
  //
  // Triggered when the user commits the current composing text while using a
  // multi-step input method such as in CJK text input. Composing continues
  // with the next keypress.
  void SendComposeCommit();

  // Reports an IME compose end event.
  //
  // Triggered when the user commits the composing text while using a
  // multi-step input method such as in CJK text input.
  void SendComposeEnd();

  // Reports an IME composing region change event.
  //
  // Triggered when the user edits the composing text while using a multi-step
  // input method such as in CJK text input.
  void SendComposeChange(const std::u16string& text, int cursor_pos);

  // Reports scroll wheel events to Flutter engine.
  bool SendScroll(double x, double y, double delta_x, double delta_y,
                  int scroll_offset_multiplier,
                  ClayPointerDeviceKind device_kind, int32_t device_id);

  // Reports scroll inertia cancel events to Flutter engine.
  bool SendScrollInertiaCancel(int32_t device_id, double x, double y);

  // Creates a PointerState object unless it already exists.
  PointerState* GetOrCreatePointerState(ClayPointerDeviceKind device_kind,
                                        int32_t device_id);

  // Returns a PointerState object if it already exists.
  PointerState* GetPointerState(ClayPointerDeviceKind device_kind,
                                int32_t device_id);

  // Sets |event_data|'s phase to either kMove or kHover depending on the
  // current primary mouse button state.
  void SetEventPhaseFromCursorButtonState(ClayPointerEvent* event_data,
                                          const PointerState* state) const;

  // Sends a pointer event to the Flutter engine based on given data.  Since
  // all input messages are passed in physical pixel values, no translation is
  // needed before passing on to engine.
  bool SendPointerEventWithData(const ClayPointerEvent& event_data,
                                PointerState* state);

  // The view's unique identifier.
  FlutterViewId view_id_ = kImplicitViewId;
  // Currently configured WindowsRenderTarget for this view used by
  // surface_manager for creation of render surfaces and bound to the physical
  // os window.
  std::unique_ptr<WindowsRenderTarget> render_target_;

  // Window messages can arrive before SetEngine attaches the engine.
  FlutterWindowsEngine* engine_ = nullptr;

  // Keeps track of pointer states in relation to the window.
  std::unordered_map<int32_t, std::unique_ptr<PointerState>> pointer_states_;

  // Currently configured WindowBindingHandler for view.
  std::unique_ptr<WindowBindingHandler> binding_handler_;

  // The EGL surface backing the view.
  //
  // Null if using software rasterization, the surface hasn't been created
  // yet, or if surface creation failed.
  std::unique_ptr<egl::WindowSurface> surface_ = nullptr;
  std::shared_ptr<egl::ChildWindowWin> platform_child_;
  std::function<bool()> finish_overlay_surface_;

  // Resize events are synchronized using this mutex and the corresponding
  // condition variable.
  std::mutex resize_mutex_;
  std::condition_variable resize_cv_;

  // Transitions and target sizes are serialized by resize_mutex_. WM_PAINT
  // can reenter on the platform thread, so ForceRedraw only reads this flag.
  std::atomic<ResizeState> resize_status_{ResizeState::kDone};

  // Target for the window width. Valid when resize_pending_ is set. Guarded
  // by resize_mutex_.
  size_t resize_target_width_ = 0;

  // Target for the window width. Valid when resize_pending_ is set. Guarded
  // by resize_mutex_.
  size_t resize_target_height_ = 0;

  // Handler for move events.
  std::unique_ptr<clay::WindowMoveHandle> move_handle_;

  // Handler for mouse drop events.
  std::unique_ptr<clay::WindowMouseDropHandle> mouse_drop_handle_;
};

}  // namespace clay

#endif  // CLAY_SHELL_PLATFORM_WINDOWS_FLUTTER_WINDOWS_VIEW_H_
