// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_PUBLIC_DEVTOOL_LYNX_DEVTOOL_PROXY_H_
#define CORE_PUBLIC_DEVTOOL_LYNX_DEVTOOL_PROXY_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/public/devtool/lynx_inspector_owner.h"
#include "core/public/ui_delegate.h"

namespace lynx {

namespace tasm {
class TemplateData;
}  // namespace tasm

namespace devtool {
class LynxDevToolProxy {
 public:
  virtual void ReloadTemplate(
      const std::string& url, const std::vector<uint8_t>& source,
      const std::shared_ptr<tasm::TemplateData>& data) = 0;
  virtual void LoadTemplateFromURL(
      const std::string& url,
      const std::shared_ptr<tasm::TemplateData> data = nullptr) = 0;
  virtual double GetScreenScaleFactor() = 0;
  virtual void TakeSnapshot(
      size_t max_width, size_t max_height, int quality,
      const std::string& format, float screen_scale_factor,
      const lynx::fml::RefPtr<lynx::fml::TaskRunner>& screenshot_runner,
      tasm::TakeSnapshotCompletedCallback callback) = 0;
  virtual int GetNodeForLocation(int x, int y) = 0;
  virtual std::vector<float> GetRectToWindow() { return {}; }
  virtual std::vector<int32_t> GetViewLocationOnScreen() { return {}; }
  virtual std::vector<float> GetTransformValue(
      int id, const std::vector<float>& pad_border_margin_layout) = 0;
  virtual std::string GetLynxUITree() = 0;
  virtual std::string GetUINodeInfo(int id) = 0;
  virtual int SetUIStyle(int id, const std::string& name,
                         const std::string& content) = 0;
  virtual void SetInspectorOwner(LynxInspectorOwner* owner) = 0;
  virtual void EmulateTouch(const std::string& event_type, int x, int y,
                            const std::string& button, float delta_x,
                            float delta_y, int modifiers, int click_count) = 0;
  virtual void EmulateMouse(const std::string& event_type, int x, int y,
                            const std::string& button, float delta_x,
                            float delta_y, int modifiers, int click_count) {}
  virtual void Focus(int node_id) {}
  virtual void InsertText(const std::string& text) {}
  virtual bool DispatchKeyEvent(const std::string& type, const std::string& key,
                                const std::string& text, int modifiers,
                                bool auto_repeat) {
    return false;
  }
  virtual void DispatchMessageEvent(const VMEvent& message) = 0;
  virtual bool SetScreenshotMode(const std::string&) { return false; }
  virtual std::string GetActualScreenshotMode() { return "lynxview"; }
  // Maps legacy DevTool touch coordinates to the synthetic input target on the
  // UI thread. Desktop Clay already uses the same coordinates for both paths.
  virtual bool ConvertLegacyTouchPoint(double& x, double& y) { return true; }
};
}  // namespace devtool
}  // namespace lynx
#endif  // CORE_PUBLIC_DEVTOOL_LYNX_DEVTOOL_PROXY_H_
