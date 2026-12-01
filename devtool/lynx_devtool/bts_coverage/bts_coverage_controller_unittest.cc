// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/bts_coverage/bts_coverage_controller.h"

// cspell:ignore STRNE
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "base/include/fml/message_loop.h"
#include "base/include/fml/thread.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/rapidjson/document.h"

#if ENABLE_INSPECTOR
namespace lynx::devtool {
namespace {

constexpr char kCoverage[] =
    R"({"result":[{"scriptId":"1","url":"app.js","functions":[{"functionName":"f","isBlockCoverage":true,"ranges":[[0,5,1]]}]}]})";

class BtsCoverageControllerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    runner_ =
        fml::MessageLoop::EnsureInitializedForCurrentThread().GetTaskRunner();
    ASSERT_TRUE(controller_.Start(id_, error_)) << error_;
  }

  void TearDown() override {
    if (controller_.GetStatus().recording) End();
  }

  BtsCoverageController::Result End(int64_t timeout_ms = 100) {
    auto reply =
        std::make_shared<std::promise<BtsCoverageController::Result>>();
    auto result = reply->get_future();
    if (!controller_.End(
            id_, timeout_ms, runner_,
            [reply](auto value) { reply->set_value(std::move(value)); },
            error_)) {
      ADD_FAILURE() << error_;
      return {};
    }
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (result.wait_for(std::chrono::milliseconds(0)) !=
           std::future_status::ready) {
      if (std::chrono::steady_clock::now() >= deadline) {
        ADD_FAILURE() << "Coverage end did not complete";
        return {};
      }
      fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return result.get();
  }

  BtsCoverageController& controller_ = BtsCoverageController::GetInstance();
  fml::RefPtr<fml::TaskRunner> runner_;
  std::string id_, error_;
};

TEST_F(BtsCoverageControllerTest, RejectsConflictsAndRetainsResultForRetry) {
  std::string other;
  EXPECT_FALSE(controller_.Start(other, error_));
  EXPECT_FALSE(controller_.End(
      "foreign", 100, runner_, [](auto) {}, error_));
  EXPECT_TRUE(controller_.GetStatus().recording);
  EXPECT_EQ(controller_.GetStatus().recording_id, id_);
  EXPECT_FALSE(controller_.GetResult(id_));
  const auto first = End();
  EXPECT_FALSE(first.data_loss);
  EXPECT_TRUE(controller_.GetStatus().ended);
  const auto capture = controller_.GetResult(id_);
  ASSERT_TRUE(capture);
  EXPECT_EQ(capture->json, first.json);
  EXPECT_FALSE(controller_.GetResult("foreign"));
  EXPECT_EQ(End().json, first.json);
  ASSERT_TRUE(controller_.Start(other, error_));
  EXPECT_FALSE(controller_.GetResult(id_));
  EXPECT_FALSE(controller_.GetResult(other));
  id_ = other;
}

TEST_F(BtsCoverageControllerTest, ReadsPageUrlSetAfterFirstEvaluation) {
  std::string page_url;
  EXPECT_GT(controller_.RecordScript(
                1, 42, page_url, {"app.js", "hello", 5},
                [](int32_t, size_t) { return std::string(kCoverage); },
                [&page_url] { return page_url; }),
            0);
  page_url = "https://example.test/demo";
  const auto capture = End();
  rapidjson::Document parsed;
  parsed.Parse(capture.json.c_str());
  ASSERT_FALSE(parsed.HasParseError());
  ASSERT_EQ(parsed["records"].Size(), 1u);
  EXPECT_STREQ(parsed["records"][0u]["pageUrl"].GetString(), page_url.c_str());
}

TEST_F(BtsCoverageControllerTest, MatchesSameUrlEvaluationsToExactSources) {
  int calls = 0;
  auto dump = [&](int32_t, size_t) {
    ++calls;
    return std::string(kCoverage);
  };
  // Exercise two-, three-, and four-byte UTF-8 characters in the JSON source.
  const std::string source =
      "const text = '\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80';\n";
  EXPECT_GT(controller_.RecordScript(
                1, 42, "page", {"app.js", source.data(), source.size()}, dump),
            0);
  EXPECT_GT(
      controller_.RecordScript(1, 42, "page", {"app.js", "other", 5}, dump), 0);
  bool done = false;
  BtsCoverageController::Result result;
  ASSERT_TRUE(controller_.End(
      id_, 100, runner_,
      [&](auto value) {
        result = std::move(value);
        done = true;
      },
      error_));
  EXPECT_LT(
      controller_.RecordScript(1, 42, "page", {"late.js", "late", 4}, dump), 0);
  controller_.RuntimeDestroyed(1);  // Save before the queued snapshot runs.
  fml::MessageLoop::GetCurrent().RunExpiredTasksNow();
  ASSERT_TRUE(done);
  EXPECT_EQ(calls, 2);
  EXPECT_FALSE(result.data_loss);
  rapidjson::Document json;
  json.Parse(result.json.c_str());
  ASSERT_FALSE(json.HasParseError());
  EXPECT_STREQ(json["offsetUnit"].GetString(), "utf8-byte");
  ASSERT_EQ(json["records"].Size(), 1u);
  const auto& record = json["records"][0u];
  ASSERT_EQ(record["sources"].Size(), 2u);
  ASSERT_EQ(record["coverage"]["result"].Size(), 2u);
  EXPECT_EQ(record["sources"][0u]["source"].GetString(), source);
  EXPECT_STRNE(record["sources"][0u]["scriptId"].GetString(),
               record["sources"][1u]["scriptId"].GetString());
  for (unsigned i = 0; i < 2; ++i) {
    EXPECT_STREQ(record["sources"][i]["scriptId"].GetString(),
                 record["coverage"]["result"][i]["scriptId"].GetString());
  }
}

TEST_F(BtsCoverageControllerTest, ReusedRuntimeAddressGetsANewTarget) {
  auto dump = [](int32_t, size_t) { return std::string(kCoverage); };
  ASSERT_GT(
      controller_.RecordScript(1, 42, "first", {"app.js", "first", 5}, dump),
      0);
  controller_.RuntimeDestroyed(1);
  ASSERT_GT(
      controller_.RecordScript(1, 43, "second", {"app.js", "other", 5}, dump),
      0);

  const auto result = End();
  rapidjson::Document json;
  json.Parse(result.json.c_str());
  ASSERT_FALSE(json.HasParseError());
  const auto& records = json["records"];
  ASSERT_EQ(records.Size(), 2u);
  EXPECT_STREQ("42", records[0u]["runtimeId"].GetString());
  EXPECT_STREQ("43", records[1u]["runtimeId"].GetString());
  EXPECT_STRNE(records[0u]["targetId"].GetString(),
               records[1u]["targetId"].GetString());
}

TEST_F(BtsCoverageControllerTest, KeepsOuterScriptWhenEvalAddsCoverage) {
  const auto id = controller_.RecordScript(
      1, 42, "page", {"page.js", "eval('x');", 10}, [](int32_t, size_t) {
        return std::string(
            R"({"result":[{"scriptId":"1","url":"page.js","functions":[{"functionName":"outer","ranges":[[0,10,1]]}]},{"scriptId":"2","url":"<input>","functions":[{"functionName":"nested","ranges":[[0,1,1]]}]}]})");
      });
  ASSERT_GT(id, 0);
  const auto capture = End();
  rapidjson::Document json;
  json.Parse(capture.json.c_str());
  ASSERT_FALSE(json.HasParseError());
  const auto& record = json["records"][0u];
  const auto& coverage = record["coverage"]["result"];
  ASSERT_EQ(coverage.Size(), 1u);
  EXPECT_STREQ(coverage[0u]["url"].GetString(), "page.js");
  EXPECT_STREQ(coverage[0u]["scriptId"].GetString(),
               std::to_string(id).c_str());
  EXPECT_STREQ(coverage[0u]["functions"][0u]["functionName"].GetString(),
               "outer");
  EXPECT_STREQ(record["diagnostics"][0u].GetString(),
               "coverage_source_unavailable");
  EXPECT_TRUE(capture.data_loss);
}

TEST_F(BtsCoverageControllerTest, ExportsLargeCapturesWithoutDataLoss) {
  constexpr size_t kMiB = 1024 * 1024;
  const std::string source(7 * kMiB, '\x01');
  const auto dump = [](int32_t, size_t limit) {
    EXPECT_LT(limit, (128 - 14) * kMiB);
    return std::string(kCoverage);
  };
  ASSERT_GT(controller_.RecordScript(
                1, 42, "page", {"app.js", source.data(), source.size()}, dump),
            0);
  ASSERT_GT(controller_.RecordScript(
                2, 43, "page", {"app.js", source.data(), source.size()}, dump),
            0);

  const auto capture = End(10000);
  EXPECT_GT(capture.json.size(), 80 * kMiB);
  EXPECT_FALSE(capture.data_loss);
}

TEST_F(BtsCoverageControllerTest, KeepsMeasuredScriptsWithinEncodedByteLimit) {
  constexpr size_t kMiB = 1024 * 1024;
  // Each control character requires six bytes in the encoded source.
  const std::string source(7 * kMiB, '\x01');
  const std::string large_dump =
      std::string(
          R"({"result":[{"url":"app.js","functions":[{"functionName":")") +
      std::string(2 * kMiB, 'x') + R"(","ranges":[[0,5,1]]}]}]})";
  int accepted = 0;
  for (int i = 0; i < 4; ++i) {
    if (controller_.RecordScript(
            1, 42, "page", {"app.js", source.data(), source.size()},
            [&](int32_t, size_t) { return large_dump; }) > 0) {
      ++accepted;
    }
  }
  ASSERT_EQ(accepted, 4);
  auto small_dump = [](int32_t, size_t) { return std::string(kCoverage); };
  ASSERT_GT(controller_.RecordScript(2, 43, "page", {"app.js", "other", 5},
                                     small_dump),
            0);
  const auto capture = End(10000);
  EXPECT_TRUE(capture.data_loss);
  EXPECT_GT(capture.json.size(), 80 * kMiB);
  EXPECT_LE(capture.json.size(), 128 * kMiB);
  rapidjson::Document json;
  json.Parse(capture.json.c_str());
  ASSERT_FALSE(json.HasParseError());
  ASSERT_TRUE(json["dataLossOccurred"].GetBool());
  ASSERT_EQ(json["records"].Size(), 2u);
  for (const auto& record : json["records"].GetArray()) {
    const auto& coverage = record["coverage"]["result"];
    const auto& sources = record["sources"];
    const rapidjson::SizeType expected_count =
        std::string_view(record["runtimeId"].GetString()) == "42" ? 2u : 1u;
    ASSERT_EQ(sources.Size(), expected_count);
    ASSERT_EQ(coverage.Size(), expected_count);
    for (rapidjson::SizeType i = 0; i < expected_count; ++i) {
      EXPECT_STREQ(sources[i]["scriptId"].GetString(),
                   coverage[i]["scriptId"].GetString());
    }
  }
}

TEST_F(BtsCoverageControllerTest, TimeoutKeepsReadsCompletedBeforeStall) {
  fml::Thread worker("coverage-test");
  std::promise<void> entered, release, finished;
  auto gate = release.get_future().share();
  int dump_calls = 0;
  worker.GetTaskRunner()->PostTask([&] {
    auto dump = [&](int32_t, size_t) {
      if (++dump_calls == 2) {
        entered.set_value();
        gate.wait();
      }
      return std::string(kCoverage);
    };
    controller_.RecordScript(1, 42, "page", {"app.js", "abcde", 5}, dump);
    controller_.RecordScript(1, 42, "page", {"app.js", "other", 5}, dump);
    controller_.RecordScript(1, 42, "page", {"app.js", "third", 5}, dump);
    controller_.RuntimeDestroyed(1);
    finished.set_value();
  });
  EXPECT_EQ(entered.get_future().wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  const auto result = End(1);
  release.set_value();
  EXPECT_EQ(finished.get_future().wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  EXPECT_EQ(dump_calls, 2);
  EXPECT_TRUE(result.data_loss);
  rapidjson::Document json;
  json.Parse(result.json.c_str());
  ASSERT_FALSE(json.HasParseError());
  EXPECT_EQ(json["missingRuntimeCount"].GetUint64(), 1u);
  ASSERT_EQ(json["records"].Size(), 1u);
  const auto& record = json["records"][0u];
  ASSERT_EQ(record["sources"].Size(), 1u);
  ASSERT_EQ(record["coverage"]["result"].Size(), 1u);
  EXPECT_STREQ(record["sources"][0u]["source"].GetString(), "abcde");
  EXPECT_STREQ(record["sources"][0u]["scriptId"].GetString(),
               record["coverage"]["result"][0u]["scriptId"].GetString());
  EXPECT_NE(result.json.find("coverage_snapshot_incomplete"),
            std::string::npos);
  EXPECT_EQ(End().json, result.json);
}

TEST_F(BtsCoverageControllerTest, KeepsValidSourcesAndReportsGaps) {
  auto invalid_dump = [](int32_t, size_t) { return std::string("invalid"); };
  EXPECT_GT(controller_.RecordScript(1, 42, "page", {"app.js", "abcde", 5},
                                     invalid_dump),
            0);
  const std::string large(8 * 1024 * 1024 + 1, 'x');
  EXPECT_LT(
      controller_.RecordScript(
          1, 42, "page", {"huge.js", large.data(), large.size()}, invalid_dump),
      0);
  controller_.RecordScript(1, 42, "page",
                           {"app.js", nullptr, 0, "bytecode_only_unsupported"},
                           invalid_dump);
  const auto result = End();
  EXPECT_TRUE(result.data_loss);
  EXPECT_NE(result.json.find("source_capture_limit_exceeded"),
            std::string::npos);
  EXPECT_NE(result.json.find("coverage_dump_unavailable_or_invalid"),
            std::string::npos);
  EXPECT_NE(result.json.find("bytecode_only_unsupported"), std::string::npos);
  EXPECT_NE(result.json.find("abcde"), std::string::npos);
}

}  // namespace
}  // namespace lynx::devtool
#endif  // ENABLE_INSPECTOR
