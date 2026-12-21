// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "base/include/closure.h"
#include "base/include/fml/synchronization/waitable_event.h"
#include "base/include/fml/task_runner.h"
#include "clay/gfx/gpu_object.h"
#include "clay/gfx/image/codec.h"
#include "clay/gfx/image/graphics_image_skia.h"
#include "clay/gfx/image/image_descriptor.h"
#include "clay/gfx/image/image_produce_context.h"
#include "clay/gfx/image/image_producer.h"
#include "clay/gfx/image/skimage_holder.h"
#include "clay/testing/thread_test.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/skia/include/core/SkData.h"
#include "third_party/skia/include/gpu/GrDirectContext.h"
#include "third_party/skia/include/gpu/mock/GrMockTypes.h"

namespace clay {
namespace testing {
namespace {

constexpr int kFrameDuration = 17;
constexpr auto kTimeout = std::chrono::seconds(5);

// Keep UI closures alive independently of their execution, just as a task
// queue may retain or discard a callback after the producer has been destroyed.
class HoldingTaskRunner final : public fml::TaskRunner {
 public:
  HoldingTaskRunner()
      : TaskRunner(nullptr), ui_thread_(std::this_thread::get_id()) {}

  void PostTask(lynx::base::closure task) override {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      tasks_.push_back(std::move(task));
    }
    task_posted_.notify_one();
  }

  bool RunsTasksOnCurrentThread() override {
    return std::this_thread::get_id() == ui_thread_;
  }

  lynx::base::closure TakeTask() {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!task_posted_.wait_for(lock, kTimeout,
                               [this] { return !tasks_.empty(); })) {
      return nullptr;
    }
    auto task = std::move(tasks_.front());
    tasks_.pop_front();
    return task;
  }

  void Clear() {
    std::deque<lynx::base::closure> tasks;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      tasks.swap(tasks_);
    }
    // Destroy captures outside the lock: they can enqueue GPU release work.
  }

 private:
  const std::thread::id ui_thread_;
  std::mutex mutex_;
  std::condition_variable task_posted_;
  std::deque<lynx::base::closure> tasks_;
};

struct ImageLifetime {
  explicit ImageLifetime(fml::RefPtr<fml::TaskRunner> runner)
      : raster_runner(std::move(runner)) {}

  const fml::RefPtr<fml::TaskRunner> raster_runner;
  std::atomic<int> upload_count{0};
  std::atomic<int> flush_count{0};
  std::atomic<int> destruction_count{0};
  std::atomic<bool> uploaded_on_raster{false};
  std::atomic<bool> flushed_on_raster{false};
  std::atomic<bool> destroyed_on_raster{false};
  fml::ManualResetWaitableEvent destroyed;
};

// No real GPU allocation is needed to test the handoff. The uploaded object is
// distinct from the CPU source and has no extra owner hiding a final release on
// UI. A wrong-thread release records a failure instead of crashing a driver.
class TestGraphicsImage final : public GraphicsImageSkia {
 public:
  TestGraphicsImage(std::shared_ptr<ImageLifetime> lifetime, bool uploaded)
      : GraphicsImageSkia(nullptr),
        lifetime_(std::move(lifetime)),
        uploaded_(uploaded) {}

  ~TestGraphicsImage() override {
    if (uploaded_) {
      lifetime_->destroyed_on_raster =
          lifetime_->raster_runner->RunsTasksOnCurrentThread();
      ++lifetime_->destruction_count;
      lifetime_->destroyed.Signal();
    }
  }

  bool isTextureBacked() const override { return uploaded_; }

  skity::Vec2 dimensions() const override { return {4, 4}; }

  const SkImageInfo& imageInfo() const override { return image_info_; }

  fml::RefPtr<GraphicsImage> makeTextureImage(GrDirectContext* context,
                                              GrMipmapped,
                                              skgpu::Budgeted) const override {
    ++lifetime_->upload_count;
    lifetime_->uploaded_on_raster =
        context && lifetime_->raster_runner->RunsTasksOnCurrentThread();
    return fml::MakeRefCounted<TestGraphicsImage>(lifetime_, true);
  }

  void flushAndSubmit(GrDirectContext* context) override {
    ++lifetime_->flush_count;
    lifetime_->flushed_on_raster =
        context && lifetime_->raster_runner->RunsTasksOnCurrentThread();
  }

 private:
  const std::shared_ptr<ImageLifetime> lifetime_;
  const bool uploaded_;
  const SkImageInfo image_info_ = SkImageInfo::MakeN32Premul(4, 4);
};

class TestCodec final : public Codec {
 public:
  explicit TestCodec(fml::RefPtr<GraphicsImage> image)
      : image_(std::move(image)) {}

  int FrameCount() const override { return 1; }

  void NextFrame(const CodecCallback& callback) override {
    callback(FrameInfo{image_, kFrameDuration});
  }

 private:
  const fml::RefPtr<GraphicsImage> image_;
};

class TestImageDescriptor final : public ImageDescriptor {
 public:
  explicit TestImageDescriptor(fml::RefPtr<GraphicsImage> image)
      : ImageDescriptor(nullptr), image_(std::move(image)) {
    image_info_ = image_->imageInfo();
  }

  fml::RefPtr<Codec> InstantiateCodec(int, int) override {
    return fml::MakeRefCounted<TestCodec>(image_);
  }

  fml::RefPtr<GraphicsImage> image() const override { return image_; }

  skity::Vec2 GetScaledDimensions(float scale) override {
    return {width() * scale, height() * scale};
  }

  bool GetPixels(const SkPixmap&) const override { return false; }

  bool IsCompressed() const override { return false; }

 private:
  const fml::RefPtr<GraphicsImage> image_;
};

}  // namespace

class ImageProducerTest : public ThreadTest,
                          public ::testing::WithParamInterface<bool> {
 protected:
  void SetUp() override {
    raster_runner_ = CreateNewThread("image_producer_raster");
    callback_runner_ = fml::MakeRefCounted<HoldingTaskRunner>();
    // Explicitly use the desktop's non-shared queue for both parameter values.
    unref_queue_ = fml::MakeRefCounted<GPUUnrefQueue>(raster_runner_, false);
    lifetime_ = std::make_shared<ImageLifetime>(raster_runner_);

    auto context_created = std::make_shared<std::atomic<bool>>(false);
    ASSERT_TRUE(RunOnRaster([queue = unref_queue_, context_created] {
      GrMockOptions options;
      queue->SetContext(GrDirectContext::MakeMock(&options));
      *context_created = !!queue->GetContext();
      // Avoid depending on VSync or a delayed drain to exercise the ownership
      // race. Every test also explicitly drains on the real raster runner.
      queue->StartAutoPendingDrain();
    }));
    ASSERT_TRUE(context_created->load());

    ImageProduceContext context;
    context.decode_with_priority = GetParam();
    context.ui_task_runner = callback_runner_;
    context.raster_task_runner = raster_runner_;
    context.unref_queue = unref_queue_;
    context.decode_callback = [this](bool success) {
      EXPECT_TRUE(callback_runner_->RunsTasksOnCurrentThread());
      EXPECT_TRUE(success);
      ++decode_callback_count_;
    };
    context.upload_callback = [this](bool success) {
      EXPECT_TRUE(callback_runner_->RunsTasksOnCurrentThread());
      EXPECT_TRUE(success);
      ++upload_callback_count_;
    };
    context.register_upload_callback =
        [this](const std::function<void()>& task) {
          EXPECT_FALSE(upload_task_);
          upload_task_ = task;
        };

    auto descriptor = fml::MakeRefCounted<TestImageDescriptor>(
        fml::MakeRefCounted<TestGraphicsImage>(lifetime_, false));
    producer_ = ImageProducer::CreateImageProducer(
        false, SkData::MakeEmpty(), descriptor, context,
        std::make_shared<std::recursive_mutex>(), true);
  }

  void TearDown() override {
    producer_.reset();
    callback_ = nullptr;
    upload_task_ = nullptr;
    if (raster_runner_) {
      // Upload tasks must finish before disposing the remaining UI callbacks.
      EXPECT_TRUE(RunOnRaster([] {}));
      if (callback_runner_) {
        callback_runner_->Clear();
      }
      if (unref_queue_) {
        EXPECT_TRUE(RunOnRaster([queue = std::move(unref_queue_)]() mutable {
          queue->Drain();
          queue->SetContext(nullptr);
          queue = nullptr;
        }));
      }
    }
    callback_runner_ = nullptr;
    // ThreadTest joins the raster thread after these resources are released.
  }

  bool RunOnRaster(lynx::base::closure task) {
    auto finished = std::make_shared<fml::AutoResetWaitableEvent>();
    raster_runner_->PostTask([task = std::move(task), finished]() mutable {
      task();
      finished->Signal();
    });
    // Captures own their synchronization state even if a timeout occurs.
    return !finished->WaitWithTimeout(fml::TimeDelta::FromSeconds(5));
  }

  bool Drain() {
    return RunOnRaster([queue = unref_queue_] { queue->Drain(); });
  }

  void DecodeAndHoldUploadCallback() {
    producer_->DecodeNextFrame();
    if (GetParam()) {
      // The first priority callback registers its upload task on UI. Only the
      // second callback carries the uploaded image whose ownership we test.
      auto decoded = callback_runner_->TakeTask();
      ASSERT_TRUE(decoded);
      decoded();
      decoded = nullptr;
      ASSERT_TRUE(upload_task_);
      raster_runner_->PostTask([task = std::move(upload_task_)] { task(); });
    }

    callback_ = callback_runner_->TakeTask();
    ASSERT_TRUE(callback_);
    ASSERT_TRUE(RunOnRaster([] {}));
    EXPECT_EQ(1, lifetime_->upload_count.load());
    EXPECT_EQ(1, lifetime_->flush_count.load());
    EXPECT_TRUE(lifetime_->uploaded_on_raster.load());
    EXPECT_TRUE(lifetime_->flushed_on_raster.load());
    EXPECT_EQ(0, lifetime_->destruction_count.load());
    EXPECT_EQ(GetParam() ? 1 : 0, decode_callback_count_);
    EXPECT_EQ(0, upload_callback_count_);
  }

  void ExpectReleasedOnRaster() {
    ASSERT_FALSE(
        lifetime_->destroyed.WaitWithTimeout(fml::TimeDelta::FromSeconds(5)));
    EXPECT_EQ(1, lifetime_->destruction_count.load());
    EXPECT_TRUE(lifetime_->destroyed_on_raster.load());
  }

  fml::RefPtr<fml::TaskRunner> raster_runner_;
  fml::RefPtr<HoldingTaskRunner> callback_runner_;
  fml::RefPtr<GPUUnrefQueue> unref_queue_;
  std::shared_ptr<ImageLifetime> lifetime_;
  std::shared_ptr<ImageProducer> producer_;
  lynx::base::closure callback_;
  std::function<void()> upload_task_;
  int decode_callback_count_ = 0;
  int upload_callback_count_ = 0;
};

TEST_P(ImageProducerTest, ExpiredProducerCallbackOutlivesRasterDrain) {
  ASSERT_NO_FATAL_FAILURE(DecodeAndHoldUploadCallback());
  producer_.reset();

  callback_();
  ASSERT_TRUE(Drain());
  EXPECT_EQ(0, lifetime_->destruction_count.load());
  EXPECT_EQ(GetParam() ? 1 : 0, decode_callback_count_);
  EXPECT_EQ(0, upload_callback_count_);

  // Previously the callback created a GPUObject only while executing. After
  // that object was drained, this retained closure held the last plain image
  // reference and destroyed it on UI. The callback must own a GPUObject from
  // the moment raster posts it, including after it returns without a producer.
  callback_ = nullptr;
  ASSERT_TRUE(Drain());
  ASSERT_NO_FATAL_FAILURE(ExpectReleasedOnRaster());
}

TEST_P(ImageProducerTest, DiscardedCallbackReleasesImageOnRaster) {
  ASSERT_NO_FATAL_FAILURE(DecodeAndHoldUploadCallback());
  producer_.reset();

  // Do not invoke the callback: queue teardown/cancellation must be safe too.
  callback_ = nullptr;
  ASSERT_TRUE(Drain());
  ASSERT_NO_FATAL_FAILURE(ExpectReleasedOnRaster());
  EXPECT_EQ(GetParam() ? 1 : 0, decode_callback_count_);
  EXPECT_EQ(0, upload_callback_count_);
}

TEST_P(ImageProducerTest, SuccessfulCallbackTransfersImageToFrame) {
  ASSERT_NO_FATAL_FAILURE(DecodeAndHoldUploadCallback());
  callback_();
  EXPECT_EQ(1, decode_callback_count_);
  EXPECT_EQ(GetParam() ? 1 : 0, upload_callback_count_);
  ASSERT_TRUE(producer_->NextFrameReady());
  producer_->UpdateCurrentFrame();
  ASSERT_TRUE(producer_->CurrentFrameReady());
  {
    auto frame = producer_->GetCurrentFrame();
    ASSERT_TRUE(frame);
    EXPECT_EQ(kFrameDuration, frame->FrameDuration());
    ASSERT_TRUE(frame->GetGraphicsImage());
    EXPECT_TRUE(frame->GetGraphicsImage()->isTextureBacked());
  }

  callback_ = nullptr;
  ASSERT_TRUE(Drain());
  EXPECT_EQ(0, lifetime_->destruction_count.load());

  producer_.reset();
  ASSERT_TRUE(Drain());
  ASSERT_NO_FATAL_FAILURE(ExpectReleasedOnRaster());
}

INSTANTIATE_TEST_SUITE_P(UploadModes, ImageProducerTest, ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool>& info) {
                           return info.param ? "Priority" : "Regular";
                         });

}  // namespace testing
}  // namespace clay
