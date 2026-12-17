// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <memory>
#include <utility>
#include <vector>

#include "devtool/testing/mock/lynx_devtool_mediator_mock.h"
#undef private
#undef protected

#include "devtool/lynx_devtool/js_debug/js/inspector_java_script_debugger_impl.h"
#include "devtool/testing/mock/inspector_client_ng_mock.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace devtool {
namespace testing {
namespace {

constexpr int kViewId = 42;

class ConsoleTaskRunner : public fml::TaskRunner {
 public:
  ConsoleTaskRunner() : TaskRunner(nullptr) {}

  bool RunsTasksOnCurrentThread() override { return on_js_thread; }
  void PostTask(base::closure task) override {
    tasks.push_back(std::move(task));
  }

  bool on_js_thread = true;
  std::vector<base::closure> tasks;
};

class ConsoleClient : public lynx::testing::InspectorClientNGMock {
 public:
  // Leave queued work on the task runner until the test executes it.
  void RequestInterrupt(base::closure&&) override {}

  void SetEnableConsoleInspect(bool enable, int instance_id) override {
    if (enable) {
      enabled_views.push_back(instance_id);
    }
  }

  std::vector<int> enabled_views;
};

class InspectorJavaScriptDebuggerImplTest : public ::testing::Test {
 protected:
  void SetUp() override { mediator_->js_task_runner_ = runner_; }

  void TearDown() override { runner_->on_js_thread = true; }

  void InitInspector(int64_t runtime_id) {
    debugger_->OnInspectorInited(kKeyEngineQuickjs, runtime_id,
                                 "single_group_1", true, client_);
  }

  fml::RefPtr<ConsoleTaskRunner> runner_ =
      fml::MakeRefCounted<ConsoleTaskRunner>();
  std::shared_ptr<lynx::testing::LynxDevToolMediatorMock> mediator_ =
      std::make_shared<lynx::testing::LynxDevToolMediatorMock>();
  std::shared_ptr<ConsoleClient> client_ = std::make_shared<ConsoleClient>();
  std::shared_ptr<InspectorJavaScriptDebuggerImpl> debugger_ =
      std::make_shared<InspectorJavaScriptDebuggerImpl>(mediator_, kViewId);
};

TEST_F(InspectorJavaScriptDebuggerImplTest, PendingFlushDoesNotRetainDebugger) {
  runner_->on_js_thread = false;
  std::weak_ptr<InspectorJavaScriptDebuggerImpl> weak = debugger_;

  debugger_->FlushConsoleMessages();
  EXPECT_TRUE(runner_->tasks.empty());

  debugger_.reset();
  EXPECT_TRUE(weak.expired());
}

TEST_F(InspectorJavaScriptDebuggerImplTest, CoalescesFlushesUntilInitialized) {
  debugger_->FlushConsoleMessages();
  debugger_->FlushConsoleMessages();

  InitInspector(1);
  EXPECT_EQ(client_->enabled_views, std::vector<int>({kViewId}));

  debugger_->OnRuntimeDestroyed(1);
  // The delegate restores the subscription on reload, adding the second entry.
  // Verify that the pending flush doesn't run again and add a third entry.
  InitInspector(2);
  EXPECT_EQ(client_->enabled_views, std::vector<int>({kViewId, kViewId}));
}

TEST_F(InspectorJavaScriptDebuggerImplTest, FlushAfterInitialized) {
  InitInspector(1);
  runner_->on_js_thread = false;

  debugger_->FlushConsoleMessages();
  EXPECT_TRUE(client_->enabled_views.empty());
  ASSERT_EQ(runner_->tasks.size(), 1u);

  runner_->on_js_thread = true;
  runner_->tasks.front()();
  EXPECT_EQ(client_->enabled_views, std::vector<int>({kViewId}));
}

TEST_F(InspectorJavaScriptDebuggerImplTest, V8IgnoresPendingConsoleFlush) {
  debugger_->FlushConsoleMessages();
  debugger_->OnInspectorInited(kKeyEngineV8, 1, "single_group_1", true,
                               client_);
  EXPECT_TRUE(client_->enabled_views.empty());
  EXPECT_TRUE(runner_->tasks.empty());
}

}  // namespace
}  // namespace testing
}  // namespace devtool
}  // namespace lynx
