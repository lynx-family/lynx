// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_EXAMPLE_GLFW_GLFW_WINDOW_BACKEND_H_
#define CLAY_EXAMPLE_GLFW_GLFW_WINDOW_BACKEND_H_

#include <cstdint>
#include <functional>
#include <memory>

#include "clay/shell/gpu/gpu_surface_gl_delegate.h"

namespace clay {
namespace example {

struct OffscreenTexture {
  uint32_t id = 0;
  uint32_t width = 0;
  uint32_t height = 0;
};

class GlfwWindowBackend {
 public:
  using DeleteTextureFn = std::function<void(uint32_t)>;

  virtual ~GlfwWindowBackend() = default;

  virtual void ResetFrontImage() = 0;
  virtual void DeleteOffscreenTexture(
      const OffscreenTexture& texture,
      const DeleteTextureFn& delete_gl_texture) = 0;
  virtual bool DrawToWindow(int width, int height,
                            const OffscreenTexture* new_texture,
                            const DeleteTextureFn& delete_gl_texture) = 0;

  static void GetOpenGLContextVersion(int* major, int* minor);
  static std::unique_ptr<GlfwWindowBackend> Create(
      clay::GPUSurfaceGLDelegate* delegate);
};

}  // namespace example
}  // namespace clay

#endif  // CLAY_EXAMPLE_GLFW_GLFW_WINDOW_BACKEND_H_
