// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>

#include "base/include/fml/message_loop.h"
#include "clay/ui/component/image_view.h"
#include "clay/ui/component/page_view.h"
#include "clay/ui/component/view.h"
#include "clay/ui/resource/image_fetcher.h"
#include "clay/ui/resource/resource_load_tracker.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

// Keeps the real request sharing and cancellation logic. Tests complete
// requests explicitly and observe the size supplied to the decoder.
class TestImageFetcher : public ImageFetcher {
 public:
  explicit TestImageFetcher(const TaskRunners& task_runners)
      : ImageFetcher(nullptr, task_runners, nullptr, nullptr) {}

  size_t RequestCount() const { return image_request_map_.size(); }
  std::map<std::string, Size> decode_sizes;

  void Finish(const std::string& url, bool success) {
    std::shared_ptr<BaseImage> image;
    if (success) {
      image = std::make_shared<TestImage>(url);
      active_image_map_[url] = image;
    }
    OnFetchFinish(url, image);
  }

 private:
  class TestImage : public BaseImage {
   public:
    explicit TestImage(const std::string& url) {
      url_ = url;
      orig_info_ = ImageInfo::makeWH(8, 8);
    }

    void Upload(fml::RefPtr<GPUUnrefQueue>, Size) override {}
  };

  void FetchImage(const std::string& url, const std::string& key,
                  const PlatformImageCallback&, bool) override {
    DecodeWhenReady(key, [this, url](Size size) { decode_sizes[url] = size; });
  }
};

class TestImageView : public ImageView {
 public:
  using BaseImageView::GetRenderImage;
  using ImageView::ImageView;

  // Record the state during SetImage without involving a layout delegate.
  void AdjustSizeIfNeeded(bool, float, float) override {
    auto* tracker = page_view()->GetResourceLoadTracker();
    pending_during_install = tracker && tracker->HasPendingLoads();
  }

  bool pending_during_install = false;
};

class ImageLoadTrackingTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fml::MessageLoop::EnsureInitializedForCurrentThread();
    page_ = std::make_unique<PageView>(
        0, nullptr, fml::MessageLoop::GetCurrent().GetTaskRunner());
    EXPECT_EQ(nullptr, page_->GetResourceLoadTracker());
    fetcher_ = fml::MakeRefCounted<TestImageFetcher>(page_->GetTaskRunners());
    page_->SetImageResourceFetcher(fetcher_);
  }

  void EnableTracking() {
    page_->EnableResourceLoadTracking();
    tracker_ = page_->GetResourceLoadTracker();
  }

  std::unique_ptr<PageView> page_;
  ResourceLoadTracker* tracker_ = nullptr;
  fml::RefPtr<TestImageFetcher> fetcher_;
};

TEST_F(ImageLoadTrackingTest, EnablingTrackingAgainPreservesPendingLoads) {
  EnableTracking();
  TestImageView view(1, page_.get());
  view.GetRenderImage()->SetDownSampling(false);
  view.SetSource("image.png");
  page_->EnableResourceLoadTracking();
  ASSERT_EQ(tracker_, page_->GetResourceLoadTracker());
  EXPECT_TRUE(tracker_->HasPendingLoads());
  fetcher_->Finish("image.png", true);
  EXPECT_TRUE(view.pending_during_install);
  EXPECT_FALSE(tracker_->HasPendingLoads());
}

TEST_F(ImageLoadTrackingTest, SourceReplacementFailureAndCacheHit) {
  EnableTracking();
  TestImageView view(1, page_.get());
  view.GetRenderImage()->SetDownSampling(false);
  view.SetSource("first.png");
  EXPECT_TRUE(tracker_->HasPendingLoads());
  view.SetSource("second.png");
  EXPECT_TRUE(tracker_->HasPendingLoads());
  EXPECT_EQ(nullptr, view.GetRenderImage()->GetImage());
  fetcher_->Finish("second.png", false);
  EXPECT_FALSE(tracker_->HasPendingLoads());

  view.SetSource("first.png");
  fetcher_->Finish("first.png", true);
  EXPECT_TRUE(view.pending_during_install);
  view.SetSource("");
  view.pending_during_install = false;
  view.SetSource("first.png");
  EXPECT_TRUE(view.pending_during_install);
  EXPECT_FALSE(tracker_->HasPendingLoads());
  ASSERT_NE(nullptr, view.GetRenderImage()->GetImage());
  EXPECT_EQ("first.png",
            view.GetRenderImage()->GetImage()->GetImage()->GetUrl());
}

TEST_F(ImageLoadTrackingTest, ClearAndDestructionReleaseOnlyTheirOwnLoad) {
  EnableTracking();
  TestImageView first(1, page_.get());
  first.GetRenderImage()->SetDownSampling(false);
  first.SetSource("shared.png");
  {
    TestImageView second(2, page_.get());
    second.GetRenderImage()->SetDownSampling(false);
    second.SetSource("shared.png");
    first.SetSource("");
    EXPECT_TRUE(tracker_->HasPendingLoads());
  }
  EXPECT_FALSE(tracker_->HasPendingLoads());
  fetcher_->Finish("shared.png", true);
  EXPECT_EQ(nullptr, first.GetRenderImage()->GetImage());
}

TEST_F(ImageLoadTrackingTest, UnknownBoundsDeferBothDecodesByDefault) {
  TestImageView view(1, page_.get());
  view.GetRenderImage()->SetDownSampling(true);
  view.SetPlaceholder("preview.png");
  view.SetSource("main.png");
  EXPECT_EQ(2u, fetcher_->RequestCount());
  EXPECT_TRUE(fetcher_->decode_sizes.empty());
}

TEST_F(ImageLoadTrackingTest, UnknownBoundsUseIntrinsicSizeAndOnlyWaitForSrc) {
  EnableTracking();
  TestImageView view(1, page_.get());
  view.GetRenderImage()->SetDownSampling(true);
  view.SetPlaceholder("preview.png");
  EXPECT_FALSE(tracker_->HasPendingLoads());
  view.SetSource("main.png");
  ASSERT_EQ(2u, fetcher_->decode_sizes.size());
  EXPECT_EQ(Size{}, fetcher_->decode_sizes.at("preview.png"));
  EXPECT_EQ(Size{}, fetcher_->decode_sizes.at("main.png"));
  ASSERT_TRUE(tracker_->HasPendingLoads());
  int draws = 0;
  tracker_->WaitForIdle(fml::TimeDelta::FromSeconds(1), [&](bool can_draw) {
    EXPECT_TRUE(can_draw);
    EXPECT_NE(nullptr, view.GetRenderImage()->GetImage());
    ++draws;
  });
  fetcher_->Finish("main.png", true);
  fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  EXPECT_EQ(1, draws);
  EXPECT_TRUE(view.pending_during_install);
  EXPECT_FALSE(tracker_->HasPendingLoads());
  EXPECT_EQ(1u, fetcher_->RequestCount());  // Placeholder still pending.
}

TEST_F(ImageLoadTrackingTest, KnownBoundsPreserveTargetDecodeSize) {
  EnableTracking();
  TestImageView view(1, page_.get());
  auto* render = view.GetRenderImage();
  render->SetDownSampling(true);
  render->SetWidth(32);
  render->SetHeight(24);
  view.SetPlaceholder("preview.png");
  view.SetSource("main.png");
  ASSERT_EQ(2u, fetcher_->decode_sizes.size());
  EXPECT_EQ(Size(32, 24), fetcher_->decode_sizes.at("preview.png"));
  EXPECT_EQ(Size(32, 24), fetcher_->decode_sizes.at("main.png"));
}

TEST_F(ImageLoadTrackingTest, ResetCancelsWaitAndIsolatesNewPageCount) {
  EnableTracking();
  TestImageView old_view(1, page_.get());
  old_view.GetRenderImage()->SetDownSampling(false);
  old_view.SetSource("old.png");
  int cancellations = 0;
  tracker_->WaitForIdle(fml::TimeDelta::FromSeconds(1), [&](bool can_draw) {
    EXPECT_FALSE(can_draw);
    ++cancellations;
  });
  page_->ResetPageView();
  tracker_ = page_->GetResourceLoadTracker();
  EXPECT_EQ(1, cancellations);
  EXPECT_FALSE(tracker_->HasPendingLoads());
  TestImageView new_view(2, page_.get());
  new_view.GetRenderImage()->SetDownSampling(false);
  new_view.SetSource("new.png");
  fetcher_->Finish("old.png", true);
  EXPECT_TRUE(tracker_->HasPendingLoads());
  fetcher_->Finish("new.png", true);
  EXPECT_FALSE(tracker_->HasPendingLoads());
}

TEST_F(ImageLoadTrackingTest, LateImageInstallsWithoutRestartingTheWait) {
  EnableTracking();
  TestImageView view(1, page_.get());
  view.GetRenderImage()->SetDownSampling(false);
  view.SetSource("late.png");
  int draws = 0;
  tracker_->WaitForIdle(fml::TimeDelta::Zero(), [&](bool can_draw) {
    EXPECT_TRUE(can_draw);
    ++draws;
  });
  fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  ASSERT_EQ(1, draws);
  EXPECT_FALSE(tracker_->HasPendingLoads());

  fetcher_->Finish("late.png", true);
  EXPECT_NE(nullptr, view.GetRenderImage()->GetImage());
  EXPECT_FALSE(view.pending_during_install);
  EXPECT_FALSE(tracker_->HasPendingLoads());
  EXPECT_EQ(1, draws);
}

TEST_F(ImageLoadTrackingTest, BackgroundLoadDoesNotDelayDraw) {
  EnableTracking();
  View view(1, page_.get());
  BackgroundData background;
  auto& layer = background.background_images.emplace_back();
  layer.type = ClayBackgroundImageType::kUrl;
  layer.src_str = "background.png";
  view.SetBackground(background);
  ASSERT_EQ(1u, fetcher_->RequestCount());
  EXPECT_FALSE(tracker_->HasPendingLoads());
}

TEST_F(ImageLoadTrackingTest, SvgSourceIsNotTrackedDuringInstallation) {
  class SvgView : public TestImageView {
   public:
    using TestImageView::TestImageView;
    bool IsSVG() const override { return true; }
  };
  EnableTracking();
  // Use a cache hit to inspect registration during the synchronous callback,
  // without depending on an SVG loader.
  TestImageView warmup(1, page_.get());
  warmup.SetSource("cached.svg");
  fetcher_->Finish("cached.svg", true);
  SvgView svg(2, page_.get());
  svg.SetSource("cached.svg");
  ASSERT_NE(nullptr, svg.GetRenderImage()->GetImage());
  EXPECT_FALSE(svg.pending_during_install);
}

}  // namespace
}  // namespace clay
