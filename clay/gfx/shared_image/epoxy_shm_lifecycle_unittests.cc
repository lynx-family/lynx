// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <epoxy/egl.h>
#include <epoxy/gl.h>
#include <fcntl.h>

#include <cerrno>

#include "base/include/fml/message_loop.h"
#include "clay/gfx/graphics_isolate.h"
#include "clay/gfx/shared_image/epoxy_shm_image_backing.h"
#include "clay/gfx/shared_image/epoxy_shm_image_representation.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

class EpoxyShmLifecycleTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fml::MessageLoop::EnsureInitializedForCurrentThread();
    display_ = eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA,
                                        EGL_DEFAULT_DISPLAY, nullptr);
    ASSERT_NE(display_, EGL_NO_DISPLAY);
    ASSERT_TRUE(eglInitialize(display_, nullptr, nullptr));
    ASSERT_TRUE(eglBindAPI(EGL_OPENGL_ES_API));
    const EGLint config_attribs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                                     EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                                     EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    ASSERT_TRUE(eglChooseConfig(display_, config_attribs, &config, 1, &count));
    ASSERT_EQ(count, 1);
    const EGLint attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    owner_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, attribs);
    peer_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, attribs);
    ASSERT_NE(owner_, EGL_NO_CONTEXT);
    ASSERT_NE(peer_, EGL_NO_CONTEXT);
    ASSERT_TRUE(Bind(owner_));
  }

  void TearDown() override {
    if (display_ != EGL_NO_DISPLAY) {
      Bind(EGL_NO_CONTEXT);
      if (peer_ != EGL_NO_CONTEXT) eglDestroyContext(display_, peer_);
      if (owner_ != EGL_NO_CONTEXT) eglDestroyContext(display_, owner_);
      eglTerminate(display_);
    }
  }

  bool Bind(EGLContext context) {
    return eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
  }

  // Retain only the references held by the borrowed GL results, just as a
  // deferred Skity texture release does.
  void BorrowImage() {
    auto backing = fml::MakeRefCounted<EpoxyShmImageBacking>(
        SharedImageBacking::PixelFormat::kRGBA8888, skity::Vec2{4, 4});
    fd_ = backing->GetShmFd();
    ASSERT_GE(fd_, 0);
    auto repr = fml::MakeRefCounted<EpoxyShmImageRepresentation>(backing);
    ASSERT_TRUE(repr->BeginRead(&read_));
    ASSERT_TRUE(repr->EndRead());
    ASSERT_TRUE(repr->BeginWrite(&write_));
    ASSERT_TRUE(repr->EndWrite());
  }

  void ReleaseImage() {
    ASSERT_TRUE(read_.opengl_texture.destruction_callback);
    ASSERT_TRUE(write_.opengl_framebuffer.destruction_callback);
    read_.opengl_texture.destruction_callback(read_.opengl_texture.user_data);
    write_.opengl_framebuffer.destruction_callback(
        write_.opengl_framebuffer.user_data);
    EXPECT_EQ(fcntl(fd_, F_GETFD), -1);
    EXPECT_EQ(errno, EBADF);
  }

  EGLDisplay display_ = EGL_NO_DISPLAY;
  EGLContext owner_ = EGL_NO_CONTEXT;
  EGLContext peer_ = EGL_NO_CONTEXT;
  ClaySharedImageReadResult read_{};
  ClaySharedImageWriteResult write_{};
  int fd_ = -1;
};

TEST_F(EpoxyShmLifecycleTest, ReleasesAfterOwnerContextIsGone) {
  ASSERT_NO_FATAL_FAILURE(BorrowImage());
  ASSERT_TRUE(Bind(EGL_NO_CONTEXT));
  ASSERT_TRUE(eglDestroyContext(display_, owner_));
  owner_ = EGL_NO_CONTEXT;
  ReleaseImage();
  EXPECT_EQ(eglGetCurrentContext(), EGL_NO_CONTEXT);
}

TEST_F(EpoxyShmLifecycleTest, DoesNotDeletePeerObjectsWithTheSameNames) {
  ASSERT_NO_FATAL_FAILURE(BorrowImage());
  ASSERT_TRUE(Bind(peer_));
  // Both contexts start empty. Allocate matching names in the peer, and check
  // both the framebuffer and the texture survive the owner's final release.
  GLuint textures[2], fbo;
  glGenTextures(2, textures);
  for (GLuint texture : textures) {
    glBindTexture(GL_TEXTURE_2D, texture);
  }
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  ASSERT_TRUE(glIsTexture(read_.opengl_texture.name));
  ASSERT_EQ(fbo, write_.opengl_framebuffer.name);
  ReleaseImage();
  EXPECT_EQ(eglGetCurrentContext(), peer_);
  for (GLuint texture : textures) {
    EXPECT_TRUE(glIsTexture(texture));
  }
  EXPECT_TRUE(glIsFramebuffer(fbo));
}

TEST_F(EpoxyShmLifecycleTest, DeletesObjectsWithOwnerCurrent) {
  ASSERT_NO_FATAL_FAILURE(BorrowImage());
  ReleaseImage();
  EXPECT_FALSE(glIsTexture(read_.opengl_texture.name));
  EXPECT_FALSE(glIsFramebuffer(write_.opengl_framebuffer.name));
}

TEST(HeadlessSkityQueueTest, ClosingOneShellOnTheSameRunnerPreservesThePeer) {
  fml::MessageLoop::EnsureInitializedForCurrentThread();
  auto runner = fml::MessageLoop::GetCurrent().GetTaskRunner();
  auto& isolate = GraphicsIsolate::Instance();
  auto first = isolate.GetOrCreateUnrefQueue(runner);
  auto peer = isolate.GetOrCreateUnrefQueue(runner);
  ASSERT_NE(first.get(), peer.get());
  EXPECT_FALSE(first->IsShared());
  EXPECT_FALSE(peer->IsShared());
  bool bound_peer = false;
  peer->SetMakeCurrentCallback([&bound_peer] {
    bound_peer = true;
    return std::make_unique<GLContextDefaultResult>(true);
  });
  isolate.RemoveUnrefQueue(runner);
  first->SetMakeCurrentCallback(nullptr);
  first = nullptr;
  ASSERT_TRUE(peer->MakeCurrent());
  EXPECT_TRUE(bound_peer);
}

}  // namespace
}  // namespace clay
