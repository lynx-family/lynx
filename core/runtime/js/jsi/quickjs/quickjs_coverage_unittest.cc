// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/include/fml/message_loop.h"
#define private public
#include "core/renderer/utils/lynx_env.h"
#undef private

#include "core/renderer/tasm/testing/event_tracker_mock.h"
#if ENABLE_INSPECTOR
#include "core/runtime/js/jsi/quickjs/quickjs_bts_coverage.h"
#endif  // ENABLE_INSPECTOR
#include "core/runtime/js/jsi/quickjs/quickjs_helper.h"
#include "core/runtime/js/jsi/quickjs/quickjs_runtime.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace {

thread_local std::string g_coverage_dump_for_testing;
thread_local int32_t g_coverage_runtime_id_for_testing = -1;
thread_local int g_coverage_dump_call_count_for_testing = 0;

}  // namespace

extern "C" {

// Host unit-test PrimJS may lag behind the target PrimJS library that provides
// the coverage APIs. These weak fakes exercise Lynx's coverage control flow
// without adding a compatibility implementation to production. A real VM
// implementation, when linked, takes precedence over these definitions.
__attribute__((weak)) LEPUSValue LEPUS_Eval_WITH_COVERAGE(
    LEPUSContext* ctx, const char* input, size_t input_len,
    const char* filename, int eval_flags, int start_line_number,
    int32_t runtime_id) {
  g_coverage_runtime_id_for_testing = runtime_id;
  const char* url = (eval_flags & LEPUS_EVAL_FLAG_STRIP) ? "" : filename;
  g_coverage_dump_for_testing =
      std::string("{\"url\":\"") + url + "\",\"ranges\":[0,1,1]}";
  return LEPUS_Eval2(ctx, input, input_len, filename, eval_flags,
                     start_line_number);
}

__attribute__((weak)) const char* JS_GetCoverageDumpString(LEPUSContext*,
                                                           int32_t runtime_id,
                                                           size_t* length) {
  ++g_coverage_dump_call_count_for_testing;
  if (runtime_id != g_coverage_runtime_id_for_testing ||
      g_coverage_dump_for_testing.empty()) {
    return nullptr;
  }
  *length = g_coverage_dump_for_testing.size();
  auto* dump = static_cast<char*>(std::malloc(*length + 1));
  if (!dump) {
    *length = 0;
    return nullptr;
  }
  std::memcpy(dump, g_coverage_dump_for_testing.c_str(), *length + 1);
  return dump;
}

__attribute__((weak)) void JS_FreeCoverageDumpString(const char* dump) {
  std::free(const_cast<char*>(dump));
}

}  // extern "C"

namespace lynx {
namespace runtime {
namespace js {
namespace test {

namespace {

class ScopedJSCoverageSamplingEnv {
 public:
  explicit ScopedJSCoverageSamplingEnv(std::string value)
      : env_(tasm::LynxEnv::GetInstance()) {
    std::lock_guard<std::recursive_mutex> lock(env_.external_env_mutex_);
    const auto it = env_.external_env_map_.find(
        tasm::LynxEnv::Key::JS_COVERAGE_PAGE_SAMPLING_BASIS_POINTS);
    if (it != env_.external_env_map_.end()) {
      previous_value_ = it->second;
    }
    env_.external_env_map_
        [tasm::LynxEnv::Key::JS_COVERAGE_PAGE_SAMPLING_BASIS_POINTS] =
        std::move(value);
  }

  ~ScopedJSCoverageSamplingEnv() {
    std::lock_guard<std::recursive_mutex> lock(env_.external_env_mutex_);
    if (previous_value_) {
      env_.external_env_map_
          [tasm::LynxEnv::Key::JS_COVERAGE_PAGE_SAMPLING_BASIS_POINTS] =
          *previous_value_;
    } else {
      env_.external_env_map_.erase(
          tasm::LynxEnv::Key::JS_COVERAGE_PAGE_SAMPLING_BASIS_POINTS);
    }
  }

 private:
  tasm::LynxEnv& env_;
  std::optional<std::string> previous_value_;
};

class CoverageRuntimeDelegate : public JSRuntimeDelegate {
 public:
  std::shared_ptr<Buffer> GetBytecode(const std::string&) override {
    ++get_bytecode_call_count;
    return std::make_shared<StringBuffer>("unexpected cached bytecode");
  }

  void OnJSIException(const JSIException&) override {}

  int get_bytecode_call_count{0};
};

}  // namespace

TEST(QuickjsRuntimeCoverageTest, SourceBypassesCacheAndProducesCoverageDump) {
  fml::MessageLoop::EnsureInitializedForCurrentThread();
  ScopedJSCoverageSamplingEnv sampling_env(
      std::to_string(tasm::LynxEnv::kJSCoverageSamplingBasisPointsMax));
  auto runtime_delegate = std::make_shared<CoverageRuntimeDelegate>();
  auto runtime = std::make_unique<QuickjsRuntime>();
  auto vm = runtime->createVM(nullptr);
  auto context = runtime->createContext(vm);

  constexpr int32_t kRuntimeId = 42;
  JSRuntimeExternalParams external_params;
  external_params.runtime_id = kRuntimeId;
  external_params.enable_user_bytecode = true;
  external_params.bytecode_source_url = "coverage-template.js";
  external_params.delegate = runtime_delegate;
  runtime->SetExternalParams(std::move(external_params));
  runtime->InitRuntime(context);

  constexpr char kSourceUrl[] = "coverage-source.js";
  auto preparation = runtime->prepareJavaScript(
      std::make_shared<StringBuffer>(
          "globalThis.coverageResult = 'instrumented';"),
      kSourceUrl);
  ASSERT_NE(preparation, nullptr);
  const auto* quickjs_preparation =
      static_cast<const QuickjsJavaScriptPreparation*>(preparation.get());
  EXPECT_EQ(quickjs_preparation->Bytecode(), nullptr);
  EXPECT_NE(quickjs_preparation->Source(), nullptr);
  EXPECT_EQ(runtime_delegate->get_bytecode_call_count, 0);

  const auto result = runtime->evaluatePreparedJavaScript(*preparation);
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(runtime->global()
                .getProperty(*runtime, "coverageResult")
                ->getString(*runtime)
                .utf8(*runtime),
            "instrumented");

  size_t dump_length = 0;
  const char* coverage_dump = JS_GetCoverageDumpString(
      runtime->getJSContext(), kRuntimeId, &dump_length);
  ASSERT_NE(coverage_dump, nullptr);
  EXPECT_GT(dump_length, 0u);
  EXPECT_NE(std::string(coverage_dump, dump_length).find(kSourceUrl),
            std::string::npos);
  JS_FreeCoverageDumpString(coverage_dump);
}

TEST(QuickjsRuntimeCoverageTest, CoverageIdIsCreatedOnFirstDumpAndStaysStable) {
  fml::MessageLoop::EnsureInitializedForCurrentThread();
  ScopedJSCoverageSamplingEnv sampling_env(
      std::to_string(tasm::LynxEnv::kJSCoverageSamplingBasisPointsMax));
  auto runtime = std::make_unique<QuickjsRuntime>();

  auto vm = runtime->createVM(nullptr);
  auto context = runtime->createContext(vm);
  constexpr int32_t kRuntimeId = 43;
  JSRuntimeExternalParams external_params;
  external_params.runtime_id = kRuntimeId;
  runtime->SetExternalParams(std::move(external_params));
  runtime->InitRuntime(context);

  const auto result = runtime->evaluateJavaScript(
      std::make_shared<StringBuffer>("globalThis.coverageIdTest = true;"),
      "coverage-id.js");
  ASSERT_TRUE(result.has_value());

  // Exercise repeated dumps through the public lifecycle hook so the test
  // validates reported behavior without exposing QuickjsRuntime internals.
  auto report_event = tasm::report::EventTrackerWaitableEvent::Await();
  report_event->Reset();
  runtime->BeforeDestroy();
  report_event->Wait();
  ASSERT_EQ(tasm::report::EventTrackerWaitableEvent::stack_.size(), 1u);
  const auto first_dump_props =
      tasm::report::EventTrackerWaitableEvent::stack_.front().GetPropsAsMap();
  const auto first_coverage_id = first_dump_props.find("coverage_id");
  ASSERT_NE(first_coverage_id, first_dump_props.end());
  EXPECT_FALSE(first_coverage_id->second.GetStringValue().empty());
  EXPECT_EQ(
      first_coverage_id->second.GetStringValue().find(
          std::to_string(reinterpret_cast<uintptr_t>(runtime.get())) + "_"),
      0u);

  report_event->Reset();
  runtime->BeforeDestroy();
  report_event->Wait();
  ASSERT_EQ(tasm::report::EventTrackerWaitableEvent::stack_.size(), 1u);
  const auto second_dump_props =
      tasm::report::EventTrackerWaitableEvent::stack_.front().GetPropsAsMap();
  const auto second_coverage_id = second_dump_props.find("coverage_id");
  ASSERT_NE(second_coverage_id, second_dump_props.end());
  EXPECT_EQ(second_coverage_id->second.GetStringValue(),
            first_coverage_id->second.GetStringValue());
}

TEST(QuickjsRuntimeCoverageTest, CoverageDisabledRuntimeDoesNotDumpCoverage) {
  fml::MessageLoop::EnsureInitializedForCurrentThread();
  ScopedJSCoverageSamplingEnv sampling_env("0");
  auto runtime = std::make_unique<QuickjsRuntime>();

  auto vm = runtime->createVM(nullptr);
  auto context = runtime->createContext(vm);
  runtime->InitRuntime(context);

  g_coverage_dump_call_count_for_testing = 0;
  runtime->BeforeDestroy();
  EXPECT_EQ(g_coverage_dump_call_count_for_testing, 0);
}

#if ENABLE_INSPECTOR
namespace {
thread_local std::vector<std::string> recorded_urls;
thread_local bool runtime_finished = false;

void FinishTestRuntime(const Runtime&) { runtime_finished = true; }

constexpr QuickjsBtsCoverageCallbacks kTestCallbacks{
    [](Runtime&, const QuickjsBtsCoverageScript& script,
       QuickjsBtsCoverageCallbacks::Dump) -> int32_t {
      recorded_urls.emplace_back(script.url);
      return 100 + static_cast<int32_t>(recorded_urls.size());
    },
    FinishTestRuntime};
constexpr QuickjsBtsCoverageCallbacks kTestStoppingCallbacks{nullptr,
                                                             FinishTestRuntime};

class ScopedBtsCoverageCallbacks {
 public:
  ScopedBtsCoverageCallbacks() {
    recorded_urls.clear();
    runtime_finished = false;
    SetQuickjsBtsCoverageCallbacks(&kTestCallbacks);
  }
  ~ScopedBtsCoverageCallbacks() { SetQuickjsBtsCoverageCallbacks(nullptr); }
};
}  // namespace

TEST(QuickjsRuntimeCoverageTest, LocalRecordingKeepsScriptUrlInStripMode) {
  fml::MessageLoop::EnsureInitializedForCurrentThread();
  ScopedJSCoverageSamplingEnv sampling_env("0");
  auto runtime = std::make_unique<QuickjsRuntime>();
  runtime->InitRuntime(runtime->createContext(runtime->createVM(nullptr)));

  ScopedBtsCoverageCallbacks coverage;
  constexpr char kSource[] = "globalThis.stripCoverageValue = 1;";
  constexpr char kUrl[] = "strip-mode.js";
  const auto result = detail::QuickjsHelper::evalBuf(
      runtime.get(), runtime->getJSContext(), kSource, sizeof(kSource) - 1,
      kUrl, LEPUS_EVAL_TYPE_GLOBAL | LEPUS_EVAL_FLAG_STRIP, 0, false);
  ASSERT_TRUE(result.has_value());
  ASSERT_EQ(recorded_urls, (std::vector<std::string>{kUrl}));
  size_t length = 0;
  const char* dump =
      JS_GetCoverageDumpString(runtime->getJSContext(), 101, &length);
  ASSERT_NE(dump, nullptr);
  EXPECT_NE(std::string(dump, length).find(kUrl), std::string::npos);
  JS_FreeCoverageDumpString(dump);
}

TEST(QuickjsRuntimeCoverageTest, LocalRecordingSkipsNonPageRuntime) {
  fml::MessageLoop::EnsureInitializedForCurrentThread();
  ScopedJSCoverageSamplingEnv sampling_env("0");
  auto runtime = std::make_unique<QuickjsRuntime>();
  JSRuntimeExternalParams params;
  params.runtime_id = tasm::PageOptions::kUnknownInstanceID;
  runtime->SetExternalParams(params);
  runtime->InitRuntime(runtime->createContext(runtime->createVM(nullptr)));
  ScopedBtsCoverageCallbacks coverage;
  const auto source = std::make_shared<StringBuffer>("globalThis.value = 1;");
  ASSERT_TRUE(runtime->evaluateJavaScript(source, "host.js").has_value());
  EXPECT_TRUE(recorded_urls.empty());

  params.is_shared_global_context = true;
  runtime->SetExternalParams(params);
  ASSERT_TRUE(runtime->evaluateJavaScript(source, "shared.js").has_value());
  EXPECT_EQ(recorded_urls, (std::vector<std::string>{"shared.js"}));
}

TEST(QuickjsRuntimeCoverageTest,
     JoiningExistingRuntimeUsesPreparedSourceAndResumesNormalEvaluation) {
  fml::MessageLoop::EnsureInitializedForCurrentThread();
  ScopedJSCoverageSamplingEnv sampling_env("0");
  auto runtime = std::make_unique<QuickjsRuntime>();
  auto context = runtime->createContext(runtime->createVM(nullptr));
  runtime->InitRuntime(context);

  QuickjsJavaScriptPreparation prepared(
      std::make_shared<StringBuffer>("globalThis.localCoverageValue = 1;"),
      std::make_shared<StringBuffer>("invalid cached bytecode"), "first.js", 0);
  {
    ScopedBtsCoverageCallbacks coverage;
    ASSERT_TRUE(runtime->evaluatePreparedJavaScript(prepared).has_value());
    ASSERT_TRUE(
        runtime
            ->evaluateJavaScript(std::make_shared<StringBuffer>(
                                     "globalThis.localCoverageValue = 2;"),
                                 "second.js")
            .has_value());
    SetQuickjsBtsCoverageCallbacks(&kTestStoppingCallbacks);
    ASSERT_TRUE(
        runtime
            ->evaluateJavaScript(std::make_shared<StringBuffer>(
                                     "globalThis.localCoverageValue = 3;"),
                                 "while-stopping.js")
            .has_value());
    runtime->BeforeDestroy();
    EXPECT_TRUE(runtime_finished);
  }
  ASSERT_TRUE(
      runtime
          ->evaluateJavaScript(std::make_shared<StringBuffer>(
                                   "globalThis.localCoverageValue = 3;"),
                               "after-stop.js")
          .has_value());
  EXPECT_EQ(recorded_urls, (std::vector<std::string>{"first.js", "second.js"}));
}
#endif  // ENABLE_INSPECTOR

}  // namespace test
}  // namespace js
}  // namespace runtime
}  // namespace lynx
