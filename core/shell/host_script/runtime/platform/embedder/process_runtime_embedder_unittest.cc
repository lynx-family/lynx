// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/platform/embedder/process_runtime_embedder.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <direct.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "base/include/fml/thread.h"
#include "base/include/no_destructor.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/utils/devtool_lifecycle.h"
#include "core/renderer/utils/devtool_state.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/shell/host_script/runtime/host_script_constants.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace shell {
namespace {

using Domain = ProcessRuntime::Domain;
using Result = ProcessRuntime::Result;
constexpr auto kTimeout = std::chrono::seconds(10);

class ScopedResourceDir {
 public:
  ScopedResourceDir() {
#if defined(_WIN32)
    char base[MAX_PATH] = {0};
    DWORD len = GetTempPathA(MAX_PATH, base);
    dir_ = (len > 0 ? std::string(base, len) : std::string(".")) +
           "\\lynx_embedder_hsr_res_" +
           std::to_string(
               std::chrono::steady_clock::now().time_since_epoch().count());
    _mkdir(dir_.c_str());
#else
    std::string tmpl = "/tmp/lynx_embedder_hsr_res_XXXXXX";
    char* created = ::mkdtemp(tmpl.data());
    if (created) {
      dir_ = created;
    }
#endif
  }

  ~ScopedResourceDir() {
    for (const auto& file : files_) {
      std::remove(file.c_str());
    }
    if (!dir_.empty()) {
#if defined(_WIN32)
      _rmdir(dir_.c_str());
#else
      ::rmdir(dir_.c_str());
#endif
    }
  }

  void WriteFile(const std::string& leaf, const std::string& content) {
    std::string full = dir_ + "/" + leaf;
    std::ofstream out(full, std::ios::binary);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    files_.push_back(std::move(full));
  }

  const std::string& path() const { return dir_; }

 private:
  std::string dir_;
  std::vector<std::string> files_;
};

Result RunLoad(std::string source, std::string url,
               Domain domain = Domain::kBTS) {
  auto promise = std::make_shared<std::promise<Result>>();
  auto future = promise->get_future();
  LoadEmbedderHostScriptRuntime(
      std::move(source), std::move(url),
      [promise](Result result) { promise->set_value(std::move(result)); },
      domain);
  EXPECT_EQ(future.wait_for(kTimeout), std::future_status::ready);
  return future.get();
}

Result RunEval(Domain domain, std::string expression) {
  auto promise = std::make_shared<std::promise<Result>>();
  auto future = promise->get_future();
  EvaluateEmbedderHostScriptRuntime(
      domain, std::move(expression), "test://eval.js",
      [promise](Result result) { promise->set_value(std::move(result)); });
  EXPECT_EQ(future.wait_for(kTimeout), std::future_status::ready);
  return future.get();
}

void RunShutdown() {
  auto promise = std::make_shared<std::promise<Result>>();
  auto future = promise->get_future();
  ShutdownEmbedderHostScriptRuntime(
      [promise](Result result) { promise->set_value(std::move(result)); });
  ASSERT_EQ(future.wait_for(kTimeout), std::future_status::ready);
}

class ProcessRuntimeEmbedderTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    static base::NoDestructor<fml::Thread> ui_thread("EmbedderHSR_Test_UI");
    auto done = std::make_shared<std::promise<void>>();
    auto ready = done->get_future();
    ui_thread->GetTaskRunner()->PostTask([done] {
      base::UIThread::Init();
      done->set_value();
    });
    ASSERT_EQ(ready.wait_for(kTimeout), std::future_status::ready);
  }

  void SetUp() override {
    tasm::DevToolLifecycle::GetInstance().SyncStateFromPlatform(
        tasm::DevToolState::ENABLED);
    tasm::LynxEnv::GetInstance().SetBoolLocalEnv(
        tasm::LynxEnv::kLynxDevToolEnable, true);
    SetEmbedderHostScriptResourceRoot({});
  }

  void TearDown() override {
    RunShutdown();
    SetEmbedderHostScriptResourceRoot({});
    tasm::LynxEnv::GetInstance().SetBoolLocalEnv(
        tasm::LynxEnv::kLynxDevToolEnable, false);
    tasm::DevToolLifecycle::GetInstance().SyncStateFromPlatform(
        tasm::DevToolState::UNAVAILABLE);
  }
};

TEST_F(ProcessRuntimeEmbedderTest, RequiresBothLifecycleAndDevToolSwitch) {
  tasm::LynxEnv::GetInstance().SetBoolLocalEnv(
      tasm::LynxEnv::kLynxDevToolEnable, false);
  EXPECT_FALSE(IsEmbedderHostScriptDebugEnabled());
  EXPECT_EQ(RunEval(Domain::kBTS, "1 + 1").error,
            kHostScriptErrHsrDebugDisabled);

  tasm::LynxEnv::GetInstance().SetBoolLocalEnv(
      tasm::LynxEnv::kLynxDevToolEnable, true);
  tasm::DevToolLifecycle::GetInstance().SyncStateFromPlatform(
      tasm::DevToolState::ATTACHED);
  EXPECT_FALSE(IsEmbedderHostScriptDebugEnabled());
  EXPECT_EQ(RunLoad("globalThis.x = 1;", "test://bts.js").error,
            kHostScriptErrHsrDebugDisabled);
}

TEST_F(ProcessRuntimeEmbedderTest,
       LazilyInitializesThreeDomainsAndSupportsCrossThreadEvalAndResources) {
  ScopedResourceDir resources;
  resources.WriteFile("fixture.json", "{\"case\":\"desktop\"}");
  SetEmbedderHostScriptResourceRoot(resources.path());

  auto bts_eval = RunEval(Domain::kBTS, "__hostScriptThread.thread");
  auto mts_eval = RunEval(Domain::kMTS, "__hostScriptThread.thread");
  auto ui_eval = RunEval(Domain::kUI, "__hostScriptThread.thread");
  ASSERT_TRUE(bts_eval.success) << bts_eval.error;
  ASSERT_TRUE(mts_eval.success) << mts_eval.error;
  ASSERT_TRUE(ui_eval.success) << ui_eval.error;
  EXPECT_EQ(bts_eval.value_json, "\"bts\"");
  EXPECT_EQ(mts_eval.value_json, "\"mts\"");
  EXPECT_EQ(ui_eval.value_json, "\"ui\"");
  EXPECT_NE(bts_eval.executing_thread, ui_eval.executing_thread);

#if !defined(_WIN32)
  auto load = RunLoad(
      R"(
        globalThis.__summary = null;
        Promise.all([
          resources.readText("fixture.json"),
          runOnUIThread(() => __hostScriptThread.thread),
          runOnMainThread(() => __hostScriptThread.thread),
        ]).then(([text, uiName, mtsName]) => {
          globalThis.__summary = JSON.parse(text).case + ":" + uiName + ":" + mtsName;
        });
      )",
      "test://bts-entry.js", Domain::kBTS);
  ASSERT_TRUE(load.success) << load.error;

  Result polled;
  for (int i = 0; i < 100; ++i) {
    polled = RunEval(Domain::kBTS, "globalThis.__summary");
    ASSERT_TRUE(polled.success) << polled.error;
    if (polled.value_json != "null") break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_EQ(polled.value_json, "\"desktop:ui:mts\"");
#else
  ASSERT_TRUE(RunLoad("globalThis.__summary = 'desktop';",
                      "test://bts-entry.js", Domain::kBTS)
                  .success);
#endif

  tasm::LynxEnv::GetInstance().SetBoolLocalEnv(
      tasm::LynxEnv::kLynxDevToolEnable, false);
  UpdateEmbedderHostScriptDebugState(false);
  EXPECT_EQ(RunEval(Domain::kBTS, "globalThis.__summary").error,
            kHostScriptErrHsrDebugDisabled);

  tasm::LynxEnv::GetInstance().SetBoolLocalEnv(
      tasm::LynxEnv::kLynxDevToolEnable, true);
  UpdateEmbedderHostScriptDebugState(true);
  auto fresh = RunEval(Domain::kBTS, "typeof globalThis.__summary");
  ASSERT_TRUE(fresh.success) << fresh.error;
  EXPECT_EQ(fresh.value_json, "\"undefined\"");
}

}  // namespace
}  // namespace shell
}  // namespace lynx
