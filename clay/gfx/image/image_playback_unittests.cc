// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <memory>
#include <utility>
#include <vector>

#include "base/include/fml/message_loop.h"
#include "clay/gfx/image/image.h"
#include "clay/gfx/image/image_descriptor.h"
#include "clay/gfx/image/image_resource_client.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/skia/include/codec/SkEncodedImageFormat.h"
#include "third_party/skia/include/core/SkStream.h"
#include "third_party/skia/src/codec/SkFrameHolder.h"

namespace clay {
namespace {

class IndependentFrame : public SkFrame {
 public:
  explicit IndependentFrame(int index) : SkFrame(index) {
    setXYWH(0, 0, 1, 1);
    setRequiredFrame(SkCodec::kNoFrame);
  }

  SkEncodedInfo::Alpha onReportedAlpha() const override {
    return SkEncodedInfo::kOpaque_Alpha;
  }
};

// Fail selected frames deterministically without depending on how a platform
// codec handles incomplete input.
class TestCodec : public SkCodec, private SkFrameHolder {
 public:
  TestCodec(int frames, int good_frame)
      : SkCodec(SkEncodedInfo::Make(1, 1, SkEncodedInfo::kRGBA_Color,
                                    SkEncodedInfo::kOpaque_Alpha, 8),
                skcms_PixelFormat_RGBA_8888, nullptr),
        good_frame_(good_frame) {
    for (int i = 0; i < frames; ++i) frames_.emplace_back(i);
  }

 private:
  SkEncodedImageFormat onGetEncodedFormat() const override {
    return SkEncodedImageFormat::kWEBP;
  }
  int onGetFrameCount() override { return static_cast<int>(frames_.size()); }
  const SkFrameHolder* getFrameHolder() const override { return this; }
  const SkFrame* onGetFrame(int i) const override { return &frames_[i]; }
  bool onGetFrameInfo(int i, FrameInfo* info) const override {
    if (info) {
      info->fRequiredFrame = kNoFrame;
      info->fDuration = 60000;
    }
    return true;
  }
  Result onGetPixels(const SkImageInfo&, void* pixels, size_t,
                     const Options& options, int*) override {
    if (options.fFrameIndex != good_frame_) return kInternalError;
    *static_cast<uint32_t*>(pixels) = 0xffffffff;
    return kSuccess;
  }

  std::vector<IndependentFrame> frames_;
  int good_frame_;
};

class TestNotifier : public Image::Notifier {
 public:
  void ImageHasNoAccessor(const Image*) override {}
  fml::RefPtr<GPUUnrefQueue> GetUnrefQueue() override { return nullptr; }
};

class PlaybackTest : public ::testing::Test, public ImageResourceClient {
 protected:
  void Load(int frames, int good_frame) {
    fml::MessageLoop::EnsureInitializedForCurrentThread();
    auto runner = fml::MessageLoop::GetCurrent().GetTaskRunner();
    auto source = fml::MakeRefCounted<ImageDescriptor>(
        SkData::MakeWithCString("test"),
        std::make_unique<TestCodec>(frames, good_frame), false);
    image = Image::CreateImage("test", nullptr, std::move(source), notifier,
                               runner, runner, false, false);
    accessor = image->NewInstance();
    accessor->AddImageResourceClient(this);
  }
  void DrawOnce() { EXPECT_FALSE(image->GetGraphicsImage()); }
  void Drain() { fml::MessageLoop::GetCurrent().RunExpiredTasksNow(); }
  bool WillRenderImage() override { return true; }
  void RequestRenderImage(ImageResource*, bool) override {}
  void OnImageChanged() override {}
  void DecodeImageFinish(bool success, const std::string&) override {
    results.push_back(success);
  }
  std::shared_ptr<Image::Notifier> notifier = std::make_shared<TestNotifier>();
  std::shared_ptr<Image> image;
  std::unique_ptr<ImageResource> accessor;
  std::vector<bool> results;
};

TEST_F(PlaybackTest, FirstFrameFailureRecoversWithoutAnotherDraw) {
  Load(3, 1);
  DrawOnce();
  EXPECT_EQ(results, std::vector<bool>({false}));
  Drain();
  EXPECT_EQ(results, std::vector<bool>({false, true}));
  EXPECT_TRUE(image->TryGetGraphicsImage());
}

TEST_F(PlaybackTest, StopsAfterOneFailedCycle) {
  Load(3, -1);
  DrawOnce();
  Drain();
  Drain();
  Drain();
  EXPECT_EQ(results, std::vector<bool>({false, false, false}));
}

TEST_F(PlaybackTest, AutoplayOffRecoversFirstDisplayableFrameWithoutPlaying) {
  Load(2, 1);
  image->SetAutoPlay(false);
  DrawOnce();
  EXPECT_EQ(results, std::vector<bool>({false}));
  Drain();
  EXPECT_TRUE(image->TryGetGraphicsImage());
  EXPECT_FALSE(image->MaybeAnimated());
  EXPECT_EQ(results, std::vector<bool>({false, true}));
}

TEST_F(PlaybackTest, StaticImageIsNotRetried) {
  Load(1, -1);
  DrawOnce();
  Drain();
  EXPECT_EQ(results, std::vector<bool>({false}));
}

TEST_F(PlaybackTest, PauseBeforeRetryPreventsDecode) {
  Load(3, 1);
  DrawOnce();
  image->PauseAnimation();
  Drain();
  EXPECT_EQ(results, std::vector<bool>({false}));
}

}  // namespace
}  // namespace clay
