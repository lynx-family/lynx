// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/hsr_script_controller.h"

#include <chrono>
#include <future>
#include <string>
#include <utility>

#include "base/include/fml/thread.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace devtool {
namespace testing {
namespace {

constexpr auto kWaitTimeout = std::chrono::seconds(5);

struct ControllerOutcome {
  Json::Value result;
  std::string error;
};

ControllerOutcome RunHandle(
    HSRScriptController& controller, HSRScriptRequest request,
    const fml::RefPtr<fml::TaskRunner>& runner,
    fml::TimeDelta timeout = fml::TimeDelta::FromSeconds(5)) {
  auto promise = std::make_shared<std::promise<ControllerOutcome>>();
  auto future = promise->get_future();
  controller.Handle(
      std::move(request),
      [promise](Json::Value result, const std::string& error) {
        promise->set_value({std::move(result), error});
      },
      runner, timeout);
  EXPECT_EQ(future.wait_for(kWaitTimeout), std::future_status::ready);
  return future.get();
}

TEST(HSRScriptControllerTest, RejectsWhenDebugIsDisabled) {
  fml::Thread devtool_thread("HSR_Controller_Test");
  HSRScriptController controller({
      [] { return false; },
      nullptr,
      nullptr,
      nullptr,
  });

  HSRScriptRequest request;
  request.operation = HSRScriptRequest::Operation::kLoadScript;
  request.source_type = HSRScriptRequest::SourceType::kInline;
  request.source = "globalThis.x = 1;";

  auto outcome = RunHandle(controller, request, devtool_thread.GetTaskRunner());
  EXPECT_EQ(outcome.error, "HSR_DEBUG_DISABLED");
}

TEST(HSRScriptControllerTest, RoutesInlineLoadAndEvaluateAcrossDomains) {
  fml::Thread devtool_thread("HSR_Controller_Test");
  HSRScriptRequest::Thread seen_load_thread = HSRScriptRequest::Thread::kBTS;
  std::string seen_load_url;
  std::string seen_eval_source;
  std::string seen_eval_url;
  bool seen_eval_debug = false;

  HSRScriptController controller({
      [] { return true; },
      nullptr,
      [&](HSRScriptRequest::Thread thread, std::string source, std::string url,
          HSRScriptController::ExecutionCallback completion) {
        seen_load_thread = thread;
        seen_load_url = std::move(url);
        EXPECT_EQ(source, "globalThis.answer = 42;");
        completion({true, false, "", ""});
      },
      [&](HSRScriptRequest::Thread thread, std::string source, std::string url,
          bool debug, HSRScriptController::ExecutionCallback completion) {
        seen_eval_debug = debug;
        seen_eval_source = std::move(source);
        seen_eval_url = std::move(url);
        if (thread == HSRScriptRequest::Thread::kUI) {
          completion({true, true, "{\"ok\":true,\"n\":42}", ""});
        } else {
          completion({true, false, "", ""});
        }
      },
  });

  HSRScriptRequest load_req;
  load_req.operation = HSRScriptRequest::Operation::kLoadScript;
  load_req.source_type = HSRScriptRequest::SourceType::kInline;
  load_req.source = "globalThis.answer = 42;";
  load_req.thread = HSRScriptRequest::Thread::kMTS;
  auto load_res =
      RunHandle(controller, load_req, devtool_thread.GetTaskRunner());
  EXPECT_TRUE(load_res.error.empty());
  EXPECT_TRUE(load_res.result.isObject());
  EXPECT_EQ(seen_load_thread, HSRScriptRequest::Thread::kMTS);
  EXPECT_EQ(seen_load_url, "host-script://cdp-main.js");

  HSRScriptRequest empty_eval;
  empty_eval.operation = HSRScriptRequest::Operation::kEvaluate;
  empty_eval.source = "";
  empty_eval.thread = HSRScriptRequest::Thread::kBTS;
  auto undef_res =
      RunHandle(controller, empty_eval, devtool_thread.GetTaskRunner());
  EXPECT_TRUE(undef_res.error.empty());
  EXPECT_EQ(seen_eval_source, "void 0;");
  EXPECT_EQ(seen_eval_url, "host-script://cdp-bts.js");
  EXPECT_FALSE(seen_eval_debug);
  EXPECT_EQ(undef_res.result["valueType"].asString(), "undefined");
  EXPECT_FALSE(undef_res.result.isMember("value"));

  HSRScriptRequest json_eval;
  json_eval.operation = HSRScriptRequest::Operation::kEvaluate;
  json_eval.source = "({ok: true, n: 42})";
  json_eval.thread = HSRScriptRequest::Thread::kUI;
  json_eval.debug = true;
  auto json_res =
      RunHandle(controller, json_eval, devtool_thread.GetTaskRunner());
  EXPECT_TRUE(json_res.error.empty());
  EXPECT_EQ(seen_eval_url, "host-script://cdp-ui.js");
  EXPECT_TRUE(seen_eval_debug);
  EXPECT_EQ(json_res.result["valueType"].asString(), "json");
  EXPECT_EQ(json_res.result["value"]["n"].asInt(), 42);
}

TEST(HSRScriptControllerTest, EnforcesSingleLoadSlotTimeoutAndSourceBounds) {
  fml::Thread devtool_thread("HSR_Controller_Test");
  auto runner = devtool_thread.GetTaskRunner();
  uint64_t hung_request_id = 0;

  HSRScriptController controller({
      [] { return true; },
      [&](const std::string& url, uint64_t request_id) {
        if (url == "https://example.com/hung.js") {
          hung_request_id = request_id;
          return;
        }
        if (url == "https://example.com/oversized.js") {
          controller.OnSourceFetched(
              request_id,
              std::string(HSRScriptController::kMaxSourceBytes + 1, 'a'), "",
              runner);
          return;
        }
        controller.OnSourceFetched(request_id, "globalThis.loaded = 1;", "",
                                   runner);
      },
      [](HSRScriptRequest::Thread, std::string, std::string,
         HSRScriptController::ExecutionCallback completion) {
        completion({true, false, "", ""});
      },
      nullptr,
  });

  HSRScriptRequest bad_url;
  bad_url.operation = HSRScriptRequest::Operation::kLoadScript;
  bad_url.source_type = HSRScriptRequest::SourceType::kUrl;
  bad_url.source =
      std::string("https://example.com/") + static_cast<char>(0xFF);
  EXPECT_EQ(RunHandle(controller, bad_url, runner).error, "INVALID_SCRIPT_URL");

  auto first_promise = std::make_shared<std::promise<ControllerOutcome>>();
  auto first_future = first_promise->get_future();
  HSRScriptRequest hung_req;
  hung_req.operation = HSRScriptRequest::Operation::kLoadScript;
  hung_req.source_type = HSRScriptRequest::SourceType::kUrl;
  hung_req.source = "https://example.com/hung.js";
  controller.Handle(
      hung_req,
      [first_promise](Json::Value result, const std::string& error) {
        first_promise->set_value({std::move(result), error});
      },
      runner, fml::TimeDelta::FromMilliseconds(40));

  HSRScriptRequest concurrent_req = hung_req;
  concurrent_req.source = "https://example.com/ok.js";
  EXPECT_EQ(RunHandle(controller, concurrent_req, runner).error,
            "HSR_LOAD_IN_PROGRESS");

  ASSERT_EQ(first_future.wait_for(kWaitTimeout), std::future_status::ready);
  EXPECT_EQ(first_future.get().error, "HSR_SOURCE_LOAD_TIMEOUT");
  ASSERT_NE(hung_request_id, 0u);
  controller.OnSourceFetched(hung_request_id, "globalThis.late = 1;", "",
                             runner);

  HSRScriptRequest oversized_req;
  oversized_req.operation = HSRScriptRequest::Operation::kLoadScript;
  oversized_req.source_type = HSRScriptRequest::SourceType::kUrl;
  oversized_req.source = "https://example.com/oversized.js";
  EXPECT_EQ(RunHandle(controller, oversized_req, runner).error,
            "INVALID_SCRIPT_SOURCE");

  HSRScriptRequest ok_req;
  ok_req.operation = HSRScriptRequest::Operation::kLoadScript;
  ok_req.source_type = HSRScriptRequest::SourceType::kUrl;
  ok_req.source = "https://example.com/ok.js";
  EXPECT_TRUE(RunHandle(controller, ok_req, runner).error.empty());
}

}  // namespace
}  // namespace testing
}  // namespace devtool
}  // namespace lynx
