// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <GLFW/glfw3.h>  // NOLINT

#include <chrono>
#include <deque>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>

// A hack to forbid GL includes from gl_api_common.h
// We don't want to include platform GL api.
// We use API from GLFW instead
#define CLAY_COMMON_GRAPHICS_GL_GL_API_COMMON_H_
#include "clay/common/graphics/gl/gl_api.h"

namespace clay {

class GlApiCommon : public GlApi {
 public:
  static GlApiCommon* GetInstance() { return nullptr; }

  void GlGetIntegerv(uint32_t pname, int32_t* data) override {}
  void GlBindFramebuffer(uint32_t target, uint32_t framebuffer) override {}
  void GlBindTexture(uint32_t target, uint32_t texture) override {}
};

}  // namespace clay

#include "build/build_config.h"
#include "clay/common/graphics/gl/scoped_framebuffer_binder.h"
#include "clay/common/graphics/gl/scoped_texture_binder.h"
#include "clay/example/glfw/event_loop.h"
#include "clay/example/glfw/glfw_window_backend.h"
#include "clay/example/glfw/shell_impl.h"
#include "clay/example/glfw/surface_gl_impl.h"
#include "clay/fml/logging.h"
#include "clay/public/clay.h"

namespace {

#if defined(_WIN32)
#define CLAY_GLFW_GL_CALL __stdcall
#else
#define CLAY_GLFW_GL_CALL
#endif

constexpr int kGlTrue = 1;
constexpr uint32_t kGlTexture2D = 0x0DE1;
constexpr int32_t kGlLinear = 0x2601;
constexpr int32_t kGlClampToEdge = 0x812F;
constexpr uint32_t kGlTextureMagFilter = 0x2800;
constexpr uint32_t kGlTextureMinFilter = 0x2801;
constexpr uint32_t kGlTextureWrapS = 0x2802;
constexpr uint32_t kGlTextureWrapT = 0x2803;
constexpr uint32_t kGlRgba = 0x1908;
constexpr uint32_t kGlRgba8 = 0x8058;
constexpr uint32_t kGlUnsignedByte = 0x1401;
constexpr uint32_t kGlFramebuffer = 0x8D40;
constexpr uint32_t kGlColorAttachment0 = 0x8CE0;
constexpr uint32_t kGlFramebufferComplete = 0x8CD5;

using GlFinishFn = void(CLAY_GLFW_GL_CALL*)();
using GlGetIntegervFn = void(CLAY_GLFW_GL_CALL*)(uint32_t, int32_t*);
using GlBindFramebufferFn = void(CLAY_GLFW_GL_CALL*)(uint32_t, uint32_t);
using GlBindTextureFn = void(CLAY_GLFW_GL_CALL*)(uint32_t, uint32_t);
using GlGenFramebuffersFn = void(CLAY_GLFW_GL_CALL*)(int32_t, uint32_t*);
using GlDeleteFramebuffersFn = void(CLAY_GLFW_GL_CALL*)(int32_t,
                                                        const uint32_t*);
using GlGenTexturesFn = void(CLAY_GLFW_GL_CALL*)(int32_t, uint32_t*);
using GlDeleteTexturesFn = void(CLAY_GLFW_GL_CALL*)(int32_t, const uint32_t*);
using GlTexParameteriFn = void(CLAY_GLFW_GL_CALL*)(uint32_t, uint32_t, int32_t);
using GlTexImage2DFn = void(CLAY_GLFW_GL_CALL*)(uint32_t, int32_t, int32_t,
                                                int32_t, int32_t, int32_t,
                                                uint32_t, uint32_t,
                                                const void*);
using GlFramebufferTexture2DFn = void(CLAY_GLFW_GL_CALL*)(uint32_t, uint32_t,
                                                          uint32_t, uint32_t,
                                                          int32_t);
using GlCheckFramebufferStatusFn = uint32_t(CLAY_GLFW_GL_CALL*)(uint32_t);

#undef CLAY_GLFW_GL_CALL

}  // namespace

class GLDelegateGLFWWindow : public clay::GPUSurfaceGLDelegate {
 public:
  explicit GLDelegateGLFWWindow(GLFWwindow* window) : window_(window) {}

  std::unique_ptr<clay::GLContextResult> GLContextMakeCurrent() override {
    glfwMakeContextCurrent(window_);
    return std::make_unique<clay::GLContextDefaultResult>(true);
  }

  bool GLContextClearCurrent() override {
    glfwMakeContextCurrent(nullptr);
    return true;
  }

  bool GLContextPresent(const clay::GLPresentInfo& present_info) override {
    glfwSwapBuffers(window_);
    return true;
  }

  clay::GLFBOInfo GLContextFBO(clay::GLFrameInfo frame_info) const override {
    return clay::GLFBOInfo{.fbo_id = 0, .existing_damage = {}};
  }

  GLProcResolver GetGLProcResolver() const override {
    return [](const char* name) -> void* {
      if (strncmp(name, "egl", 3) == 0) {
        return nullptr;
      } else {
        return reinterpret_cast<void*>(glfwGetProcAddress(name));
      }
    };
  }

 private:
  GLFWwindow* window_;
};

// This value is calculated after the window is created.
static double g_pixelRatio = 1.0;
static const size_t kInitialWindowWidth = 1000;
static const size_t kInitialWindowHeight = 800;

void GLFWcursorPositionCallbackAtPhase(GLFWwindow* window,
                                       ClayPointerPhase phase, double x,
                                       double y) {
  ClayPointerEvent event = {};
  event.struct_size = sizeof(event);
  event.phase = phase;
  event.x = x * g_pixelRatio;
  event.y = y * g_pixelRatio;
  event.timestamp =
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::high_resolution_clock::now().time_since_epoch())
          .count();
  reinterpret_cast<clay::example::ShellImpl*>(glfwGetWindowUserPointer(window))
      ->SendPointerEvents(&event, 1);
}

void GLFWcursorPositionCallback(GLFWwindow* window, double x, double y) {
  GLFWcursorPositionCallbackAtPhase(window, kClayPointerPhaseMove, x, y);
}

void GLFWmouseButtonCallback(GLFWwindow* window, int key, int action,
                             int mods) {
  if (key == GLFW_MOUSE_BUTTON_1 && action == GLFW_PRESS) {
    double x, y;
    glfwGetCursorPos(window, &x, &y);
    GLFWcursorPositionCallbackAtPhase(window, kClayPointerPhaseDown, x, y);
    glfwSetCursorPosCallback(window, GLFWcursorPositionCallback);
  }

  if (key == GLFW_MOUSE_BUTTON_1 && action == GLFW_RELEASE) {
    double x, y;
    glfwGetCursorPos(window, &x, &y);
    GLFWcursorPositionCallbackAtPhase(window, kClayPointerPhaseUp, x, y);
    glfwSetCursorPosCallback(window, nullptr);
  }
}

static void GLFWKeyCallback(GLFWwindow* window, int key, int scancode,
                            int action, int mods) {
  if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS) {
    glfwSetWindowShouldClose(window, GLFW_TRUE);
  }
}

void GLFWwindowSizeCallback(GLFWwindow* window, int width, int height) {
  reinterpret_cast<clay::example::ShellImpl*>(glfwGetWindowUserPointer(window))
      ->SendViewportMetrics(width * g_pixelRatio, height * g_pixelRatio,
                            g_pixelRatio);
}

class GLRenderer final : public clay::example::SurfaceDelegate,
                         public clay::GlApi {
 public:
  GLRenderer(GLFWwindow* window,
             clay::example::GlfwWindowBackend& window_backend)
      : window_(window), window_backend_(window_backend) {
    // invisible window
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    offscreen_context_ = glfwCreateWindow(640, 480, "", nullptr, window);
    glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
  }

  ~GLRenderer() {
    glfwMakeContextCurrent(window_);
    window_backend_.ResetFrontImage();
    auto delete_gl_texture = [this](uint32_t texture_id) {
      auto glDeleteTexturesFn =
          GetFunction<GlDeleteTexturesFn>("glDeleteTextures");
      if (glDeleteTexturesFn && texture_id != 0) {
        glDeleteTexturesFn(1, &texture_id);
      }
    };
    for (const auto& texture : textures_) {
      window_backend_.DeleteOffscreenTexture(texture, delete_gl_texture);
    }
    window_backend_.DeleteOffscreenTexture(current_write_texture_,
                                           delete_gl_texture);
    current_write_texture_ = {};
    glfwDestroyWindow(offscreen_context_);
  }

  // Main thread
  void DrawToWindow() {
    int width, height;
    glfwGetFramebufferSize(window_, &width, &height);
    if (width <= 0 || height <= 0) {
      return;
    }

    clay::example::OffscreenTexture offscreen{};
    bool has_new_texture = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!textures_.empty()) {
        offscreen = textures_.front();
        textures_.pop_front();
        has_new_texture = true;
      }
    }

    auto delete_gl_texture = [this](uint32_t texture_id) {
      auto glDeleteTexturesFn =
          GetFunction<GlDeleteTexturesFn>("glDeleteTextures");
      if (glDeleteTexturesFn && texture_id != 0) {
        glDeleteTexturesFn(1, &texture_id);
      }
    };
    if (!window_backend_.DrawToWindow(width, height,
                                      has_new_texture ? &offscreen : nullptr,
                                      delete_gl_texture)) {
      return;
    }

    static GlFinishFn glFinishFn = GetFunction<GlFinishFn>("glFinish");
    glFinishFn();
  }

  void GlGetIntegerv(uint32_t pname, int32_t* data) override {
    static GlGetIntegervFn glGetIntegerv =
        GetFunction<GlGetIntegervFn>("glGetIntegerv");
    glGetIntegerv(pname, data);
  }

  void GlBindFramebuffer(uint32_t target, uint32_t framebuffer) override {
    static GlBindFramebufferFn glBindFramebuffer =
        GetFunction<GlBindFramebufferFn>("glBindFramebuffer");
    glBindFramebuffer(target, framebuffer);  // NOLINT(clay_custom/gl_bind)
  }

  void GlBindTexture(uint32_t target, uint32_t texture) override {
    static GlBindTextureFn glBindTexture =
        GetFunction<GlBindTextureFn>("glBindTexture");
    glBindTexture(target, texture);  // NOLINT(clay_custom/gl_bind)
  }

 private:
  template <typename Fn>
  Fn GetFunction(const char* name) {
    return reinterpret_cast<Fn>(
        reinterpret_cast<void*>(glfwGetProcAddress(name)));
  }

  // raster thread
  // SurfaceDelegate
  bool MakeCurrent() override {
    glfwMakeContextCurrent(offscreen_context_);
    return true;
  }

  bool ClearCurrent() override {
    ClearFBO();
    glfwMakeContextCurrent(nullptr);
    return true;
  }

  bool Present() override {
    glfwSwapBuffers(offscreen_context_);
    static GlFinishFn glFinishFn = GetFunction<GlFinishFn>("glFinish");
    glFinishFn();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      textures_.push_back(current_write_texture_);
      current_write_texture_ = {};
    }
    return true;
  }

  void* GetGLProcResolver(const char* what) const override {
    if (strncmp(what, "egl", 3) == 0) {
      return nullptr;
    } else {
      return reinterpret_cast<void*>(glfwGetProcAddress(what));
    }
  }

  uint32_t FBO(const ClayFrameInfo* frame_info) override {
    static GlGenFramebuffersFn glGenFramebuffersFn =
        GetFunction<GlGenFramebuffersFn>("glGenFramebuffers");
    static GlGenTexturesFn glGenTexturesFn =
        GetFunction<GlGenTexturesFn>("glGenTextures");
    static GlDeleteTexturesFn glDeleteTexturesFn =
        GetFunction<GlDeleteTexturesFn>("glDeleteTextures");
    static GlTexParameteriFn glTexParameteriFn =
        GetFunction<GlTexParameteriFn>("glTexParameteri");
    static GlTexImage2DFn glTexImage2DFn =
        GetFunction<GlTexImage2DFn>("glTexImage2D");

    static GlFramebufferTexture2DFn glFramebufferTexture2DFn =
        GetFunction<GlFramebufferTexture2DFn>("glFramebufferTexture2D");
    static GlCheckFramebufferStatusFn glCheckFramebufferStatusFn =
        GetFunction<GlCheckFramebufferStatusFn>("glCheckFramebufferStatus");

    if (fbo_ == 0) {
      glGenFramebuffersFn(1, &fbo_);
    }

    uint32_t texture;
    glGenTexturesFn(1, &texture);
    clay::ScopedTextureBinder scoped_texture_binder(kGlTexture2D, texture,
                                                    this);
    glTexParameteriFn(kGlTexture2D, kGlTextureMinFilter, kGlLinear);
    glTexParameteriFn(kGlTexture2D, kGlTextureMagFilter, kGlLinear);
    glTexParameteriFn(kGlTexture2D, kGlTextureWrapS, kGlClampToEdge);
    glTexParameteriFn(kGlTexture2D, kGlTextureWrapT, kGlClampToEdge);
    glTexImage2DFn(kGlTexture2D, 0, kGlRgba8, frame_info->width,
                   frame_info->height, 0, kGlRgba, kGlUnsignedByte, nullptr);

    clay::ScopedFramebufferBinder scoped_fbo_binder(kGlFramebuffer, fbo_, this);
    glFramebufferTexture2DFn(kGlFramebuffer, kGlColorAttachment0, kGlTexture2D,
                             texture, 0);

    if (glCheckFramebufferStatusFn(kGlFramebuffer) != kGlFramebufferComplete) {
      FML_LOG(ERROR) << "Clay: GL_FRAMEBUFFER NOT COMPLETE";
      glDeleteTexturesFn(1, &texture);
      ClearFBO();
      return 0;
    }

    current_write_texture_ = {texture, frame_info->width, frame_info->height};

    return fbo_;
  }

  void ClearFBO() {
    if (fbo_ != 0) {
      static GlDeleteFramebuffersFn glDeleteFrameBuffersFn =
          GetFunction<GlDeleteFramebuffersFn>("glDeleteFramebuffers");
      glDeleteFrameBuffersFn(1, &fbo_);
      fbo_ = 0;
    }
  }

  GLFWwindow* window_;
  GLFWwindow* offscreen_context_;
  clay::example::GlfwWindowBackend& window_backend_;
  std::deque<clay::example::OffscreenTexture> textures_;
  clay::example::OffscreenTexture current_write_texture_;
  std::mutex mutex_;
  uint32_t fbo_ = 0;
};

void GLFW_ErrorCallback(int error, const char* description) {
  std::cerr << "GLFW Error: (" << error << ") " << description << std::endl;
}

int main(int argc, const char* argv[]) {
  std::string icudtl_path = "./icudtl.dat";

  glfwSetErrorCallback(GLFW_ErrorCallback);

  /* Initialize the library */
  if (!glfwInit()) {
    return -1;
  }

  int gl_major = 3;
  int gl_minor = 3;
  clay::example::GlfwWindowBackend::GetOpenGLContextVersion(&gl_major,
                                                            &gl_minor);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, gl_major);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, gl_minor);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
  glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, kGlTrue);

  /* Create a windowed mode window and its OpenGL context */
  glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
  GLFWwindow* window =
      glfwCreateWindow(kInitialWindowWidth, kInitialWindowHeight, "Clay Engine",
                       nullptr, nullptr);
  if (!window) {
    glfwTerminate();
    return -1;
  }

  /* Make the window's context current */
  glfwMakeContextCurrent(window);

  glfwSwapInterval(1);

  int framebuffer_width, framebuffer_height;
  glfwGetFramebufferSize(window, &framebuffer_width, &framebuffer_height);
  g_pixelRatio = framebuffer_width / kInitialWindowWidth;

  {
    GLDelegateGLFWWindow delegate(window);
    std::unique_ptr<clay::example::GlfwWindowBackend> window_backend =
        clay::example::GlfwWindowBackend::Create(&delegate);
    std::unique_ptr<GLRenderer> renderer =
        std::make_unique<GLRenderer>(window, *window_backend);
    if (!renderer) {
      return -1;
    }

    clay::example::ShellImpl* engine = nullptr;

    clay::example::EventLoop event_loop(std::this_thread::get_id(),
                                        [&](const ClayTask* task) {
                                          if (engine) {
                                            engine->RunTask(task);
                                          }
                                        });

    ClayTaskRunnerDescription platform_task_runner_desc{};
    platform_task_runner_desc.struct_size = sizeof(ClayTaskRunnerDescription);
    platform_task_runner_desc.user_data = &event_loop;
    platform_task_runner_desc.runs_task_on_current_thread_callback =
        [](void* user_data) -> bool {
      return reinterpret_cast<clay::example::EventLoop*>(user_data)
          ->RunsTasksOnCurrentThread();
    };
    platform_task_runner_desc.post_task_callback =
        [](ClayTask task, uint64_t target_time, void* user_data) {
          reinterpret_cast<clay::example::EventLoop*>(user_data)->PostTask(
              task, target_time);
        };
    platform_task_runner_desc.identifier =
        reinterpret_cast<intptr_t>(&event_loop);

    engine = new clay::example::ShellImpl(icudtl_path.c_str(),  // icu data
                                          renderer.get(),  // surface delegate
                                          &platform_task_runner_desc);

    glfwSetWindowUserPointer(window, engine);
    GLFWwindowSizeCallback(window, kInitialWindowWidth, kInitialWindowHeight);
    engine->DrawUI();

    glfwSetKeyCallback(window, GLFWKeyCallback);
    glfwSetWindowSizeCallback(window, GLFWwindowSizeCallback);
    glfwSetMouseButtonCallback(window, GLFWmouseButtonCallback);

    while (!glfwWindowShouldClose(window)) {
      event_loop.WaitForEvents(std::chrono::milliseconds(32));
      renderer->DrawToWindow();
    }

    delete engine;
  }

  glfwDestroyWindow(window);
  glfwTerminate();

  return EXIT_SUCCESS;
}
