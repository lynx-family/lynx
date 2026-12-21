// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <future>
#include <utility>

#include "base/include/closure.h"
#include "base/include/fml/memory/ref_ptr.h"
#include "base/include/fml/message_loop.h"
#include "base/include/fml/synchronization/waitable_event.h"
#include "base/include/fml/task_runner.h"
#include "clay/gfx/gpu_object.h"
#include "clay/testing/thread_test.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/skia/include/core/SkRefCnt.h"

namespace clay {
namespace testing {

using clay::GPUUnrefQueue;

class TestGPUObject : public clay::GPURefObject {
 public:
  TestGPUObject(std::shared_ptr<fml::AutoResetWaitableEvent> latch,
                fml::TaskQueueId* dtor_task_queue_id)
      : latch_(std::move(latch)), dtor_task_queue_id_(dtor_task_queue_id) {}

  TestGPUObject(std::shared_ptr<fml::AutoResetWaitableEvent> latch,
                std::shared_ptr<fml::TaskQueueId> dtor_task_queue_id)
      : latch_(std::move(latch)),
        dtor_task_queue_id_(dtor_task_queue_id.get()),
        dtor_task_queue_id_owner_(std::move(dtor_task_queue_id)) {}

  virtual ~TestGPUObject() {
    if (dtor_task_queue_id_) {
      *dtor_task_queue_id_ = fml::MessageLoop::GetCurrentTaskQueueId();
    }
    latch_->Signal();
  }

 private:
  std::shared_ptr<fml::AutoResetWaitableEvent> latch_;
  fml::TaskQueueId* dtor_task_queue_id_;
  // Keep asynchronous observations alive even when a timed wait fails.
  std::shared_ptr<fml::TaskQueueId> dtor_task_queue_id_owner_;
};

class TestContext : public SkRefCnt {
 public:
  TestContext(std::shared_ptr<fml::AutoResetWaitableEvent> latch,
              fml::TaskQueueId* dtor_task_queue_id)
      : latch_(std::move(latch)), dtor_task_queue_id_(dtor_task_queue_id) {}
  virtual ~TestContext() {
    if (dtor_task_queue_id_) {
      *dtor_task_queue_id_ = fml::MessageLoop::GetCurrentTaskQueueId();
    }
    latch_->Signal();
  }
#ifndef ENABLE_SKITY
  void performDeferredCleanup(std::chrono::milliseconds msNotUsed) {}
  void deleteBackendTexture(const GrBackendTexture& texture) {}
#endif  // ENABLE_SKITY

 private:
  std::shared_ptr<fml::AutoResetWaitableEvent> latch_;
  fml::TaskQueueId* dtor_task_queue_id_;
};

class GpuObjectTest : public ThreadTest {
 public:
  GpuObjectTest()
      : unref_task_runner_(CreateNewThread()),
#if OS_WIN || OS_MAC
        unref_queue_(fml::MakeRefCounted<GPUUnrefQueue>(
            unref_task_runner(), false, fml::TimeDelta::FromMilliseconds(0))) {
#else
        unref_queue_(fml::MakeRefCounted<GPUUnrefQueue>(
            unref_task_runner(), true, fml::TimeDelta::FromMilliseconds(0))) {
#endif
    // The unref queues must be created in the same thread of the
    // unref_task_runner so the queue can access the same-thread-only WeakPtr
    // of the GrContext constructed during the creation.
    std::promise<bool> queues_created;
    unref_task_runner_->PostTask([this, &queues_created]() {
      unref_queue_ = fml::MakeRefCounted<GPUUnrefQueue>(unref_task_runner());
      queues_created.set_value(true);
    });
    queues_created.get_future().wait();
    ::testing::FLAGS_gtest_death_test_style = "threadsafe";
  }

  fml::RefPtr<fml::TaskRunner> unref_task_runner() {
    return unref_task_runner_;
  }
  fml::RefPtr<GPUUnrefQueue> unref_queue() { return unref_queue_; }

 private:
  fml::RefPtr<fml::TaskRunner> unref_task_runner_;
  fml::RefPtr<GPUUnrefQueue> unref_queue_;
};

TEST_F(GpuObjectTest, QueueSimple) {
  std::shared_ptr<fml::AutoResetWaitableEvent> latch =
      std::make_shared<fml::AutoResetWaitableEvent>();
  fml::TaskQueueId dtor_task_queue_id(0);
  clay::GPURefObject* ref_object =
      new TestGPUObject(latch, &dtor_task_queue_id);
  unref_queue()->Unref(ref_object);

  // Drain the queue on the unref task runner thread.
  unref_task_runner()->PostTask(
      [unref_queue = unref_queue(), ref_object]() { unref_queue->Drain(); });
  latch->Wait();
  ASSERT_EQ(dtor_task_queue_id, unref_task_runner()->GetTaskQueueId());
}

TEST_F(GpuObjectTest, ObjectDestructor) {
  std::shared_ptr<fml::AutoResetWaitableEvent> latch =
      std::make_shared<fml::AutoResetWaitableEvent>();
  fml::TaskQueueId dtor_task_queue_id(0);
  auto object = fml::MakeRefCounted<TestGPUObject>(latch, &dtor_task_queue_id);
  {
    clay::GPUObject<TestGPUObject> gpu_object(std::move(object), unref_queue());
  }

  // Drain the queue on the unref task runner thread.
  unref_task_runner()->PostTask(
      [unref_queue = unref_queue()]() { unref_queue->Drain(); });

  latch->Wait();
  ASSERT_EQ(dtor_task_queue_id, unref_task_runner()->GetTaskQueueId());
}

// A GPUObject only protects the reference it owns, not other plain references
// retained by a callback. Reproduce the old image-upload ownership pattern with
// a deterministic drain between callback execution and callback destruction.
TEST_F(GpuObjectTest, PlainCallbackReferenceOutlivesQueuedReference) {
  auto latch = std::make_shared<fml::AutoResetWaitableEvent>();
  fml::TaskQueueId dtor_task_queue_id(0);
  auto object = fml::MakeRefCounted<TestGPUObject>(latch, &dtor_task_queue_id);
  lynx::base::closure callback = [object = std::move(object),
                                  queue = unref_queue()] {
    GPUObject<TestGPUObject> gpu_object(object, queue);
  };
  callback();

  std::promise<void> drained;
  unref_task_runner()->PostTask([queue = unref_queue(), &drained] {
    queue->Drain();
    drained.set_value();
  });
  drained.get_future().wait();

  callback = nullptr;
  ASSERT_FALSE(latch->WaitWithTimeout(fml::TimeDelta::FromSeconds(2)));
  ASSERT_EQ(dtor_task_queue_id, GetCurrentTaskRunner()->GetTaskQueueId());
  ASSERT_NE(dtor_task_queue_id, unref_task_runner()->GetTaskQueueId());
}

TEST_F(GpuObjectTest, CallbackOwnsGPUObjectBeforeExecution) {
  // Model both an expired producer (callback runs but does not cache the image)
  // and a discarded task (callback is destroyed without ever running).
  for (bool run_callback : {false, true}) {
    SCOPED_TRACE(run_callback);
    auto latch = std::make_shared<fml::AutoResetWaitableEvent>();
    auto dtor_task_queue_id = std::make_shared<fml::TaskQueueId>(0);
    std::promise<lynx::base::closure> callback_created;
    unref_task_runner()->PostTask([&, queue = unref_queue()] {
      auto object =
          fml::MakeRefCounted<TestGPUObject>(latch, dtor_task_queue_id);
      callback_created.set_value(
          [gpu_object = GPUObject(std::move(object), queue)] {});
    });
    auto callback = callback_created.get_future().get();
    if (run_callback) {
      callback();
    }

    // Draining before the callback's destruction must not leave a plain
    // reference whose last unref can run on this thread.
    std::promise<void> drained;
    unref_task_runner()->PostTask([queue = unref_queue(), &drained] {
      queue->Drain();
      drained.set_value();
    });
    drained.get_future().wait();
    callback = nullptr;
    unref_task_runner()->PostTask([queue = unref_queue()] { queue->Drain(); });
    ASSERT_FALSE(latch->WaitWithTimeout(fml::TimeDelta::FromSeconds(2)));
    ASSERT_EQ(*dtor_task_queue_id, unref_task_runner()->GetTaskQueueId());
  }
}

TEST_F(GpuObjectTest, CallbackTransfersGPUObjectToCache) {
  auto latch = std::make_shared<fml::AutoResetWaitableEvent>();
  auto dtor_task_queue_id = std::make_shared<fml::TaskQueueId>(0);
  GPUObject<TestGPUObject> cached_object;
  std::promise<lynx::base::closure> callback_created;
  unref_task_runner()->PostTask([&, queue = unref_queue()] {
    auto object = fml::MakeRefCounted<TestGPUObject>(latch, dtor_task_queue_id);
    callback_created.set_value(
        [gpu_object = GPUObject(std::move(object), queue),
         &cached_object]() mutable { cached_object = std::move(gpu_object); });
  });
  auto callback = callback_created.get_future().get();
  callback();
  callback = nullptr;
  ASSERT_NE(cached_object.object(), nullptr);
  cached_object.reset();
  unref_task_runner()->PostTask([queue = unref_queue()] { queue->Drain(); });
  ASSERT_FALSE(latch->WaitWithTimeout(fml::TimeDelta::FromSeconds(2)));
  ASSERT_EQ(*dtor_task_queue_id, unref_task_runner()->GetTaskQueueId());
}

TEST_F(GpuObjectTest, ObjectReset) {
  std::shared_ptr<fml::AutoResetWaitableEvent> latch =
      std::make_shared<fml::AutoResetWaitableEvent>();
  fml::TaskQueueId dtor_task_queue_id(0);
  clay::GPUObject<TestGPUObject> gpu_object(
      fml::MakeRefCounted<TestGPUObject>(latch, &dtor_task_queue_id),
      unref_queue());
  // Verify that explicitly resetting the GPU object queues and unref.
  gpu_object.reset();
  ASSERT_EQ(gpu_object.object(), nullptr);

  // Drain the queue on the unref task runner thread.
  unref_task_runner()->PostTask(
      [unref_queue = unref_queue()]() { unref_queue->Drain(); });

  latch->Wait();
  ASSERT_EQ(dtor_task_queue_id, unref_task_runner()->GetTaskQueueId());
}

TEST_F(GpuObjectTest, AutoPendingDrain) {
  std::shared_ptr<fml::AutoResetWaitableEvent> latch =
      std::make_shared<fml::AutoResetWaitableEvent>();
  fml::TaskQueueId dtor_task_queue_id(0);
  unref_queue()->StartAutoPendingDrain();
  auto object = fml::MakeRefCounted<TestGPUObject>(latch, &dtor_task_queue_id);
  {
    // This object will be auto drained.
    clay::GPUObject<TestGPUObject> gpu_object(std::move(object), unref_queue());
  }

  latch->Wait();
  ASSERT_EQ(dtor_task_queue_id, unref_task_runner()->GetTaskQueueId());
}

TEST_F(GpuObjectTest, UnrefStartsAutoPendingDrainAfterDelay) {
  constexpr auto drain_delay = fml::TimeDelta::FromMilliseconds(8);
  fml::RefPtr<GPUUnrefQueue> delayed_unref_queue;
  std::promise<bool> queue_created;
  unref_task_runner()->PostTask([&]() {
    delayed_unref_queue = fml::MakeRefCounted<GPUUnrefQueue>(
        unref_task_runner(), false, drain_delay);
    queue_created.set_value(true);
  });
  queue_created.get_future().wait();

  std::shared_ptr<fml::AutoResetWaitableEvent> latch =
      std::make_shared<fml::AutoResetWaitableEvent>();
  fml::TaskQueueId dtor_task_queue_id(0);
  auto object = fml::MakeRefCounted<TestGPUObject>(latch, &dtor_task_queue_id);
  {
    clay::GPUObject<TestGPUObject> gpu_object(std::move(object),
                                              delayed_unref_queue);
  }

  // Unref should start auto draining without an explicit call to
  // StartAutoPendingDrain or Drain.
  ASSERT_FALSE(latch->WaitWithTimeout(fml::TimeDelta::FromSeconds(2)));
  ASSERT_EQ(dtor_task_queue_id, unref_task_runner()->GetTaskQueueId());
}

TEST_F(GpuObjectTest, ObjectResetTwice) {
  std::shared_ptr<fml::AutoResetWaitableEvent> latch =
      std::make_shared<fml::AutoResetWaitableEvent>();
  fml::TaskQueueId dtor_task_queue_id(0);
  clay::GPUObject<TestGPUObject> gpu_object(
      fml::MakeRefCounted<TestGPUObject>(latch, &dtor_task_queue_id),
      unref_queue());

  gpu_object.reset();
  ASSERT_EQ(gpu_object.object(), nullptr);
  gpu_object.reset();
  ASSERT_EQ(gpu_object.object(), nullptr);

  // Drain the queue on the unref task runner thread.
  unref_task_runner()->PostTask(
      [unref_queue = unref_queue()]() { unref_queue->Drain(); });

  latch->Wait();
  ASSERT_EQ(dtor_task_queue_id, unref_task_runner()->GetTaskQueueId());
}

TEST_F(GpuObjectTest, UnrefContextInTaskRunnerThread) {
  std::shared_ptr<fml::AutoResetWaitableEvent> latch =
      std::make_shared<fml::AutoResetWaitableEvent>();
  fml::RefPtr<clay::UnrefQueue<TestContext>> unref_queue;
  fml::TaskQueueId dtor_task_queue_id(0);
  unref_task_runner()->PostTask([&]() {
    auto context = sk_make_sp<TestContext>(latch, &dtor_task_queue_id);
    unref_queue =
        fml::MakeRefCounted<clay::UnrefQueue<TestContext>>(unref_task_runner());
    unref_queue->SetContext(std::move(context));
    latch->Signal();
  });
  latch->Wait();

  // Delete the unref queue, it will schedule a task to unref the context in
  // the task runner's thread.
  unref_queue = nullptr;
  latch->Wait();
  // Verify that the context was destroyed in the task runner's thread.
  ASSERT_EQ(dtor_task_queue_id, unref_task_runner()->GetTaskQueueId());
}

}  // namespace testing
}  // namespace clay
