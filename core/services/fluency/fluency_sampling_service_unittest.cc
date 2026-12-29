// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/services/fluency/fluency_sampling_service.h"

#include <atomic>
#include <string>
#include <thread>

#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace {

std::string Policy(int64_t version, const std::string& rules) {
  return "{\"config_version\":" + std::to_string(version) + ",\"rules\":[" +
         rules + "]}";
}

constexpr char kLowRule[] =
    R"({"event":"lynxsdk_fluency_event","page_id":"low/template.js","sample_rate":1})";
constexpr char kHighRule[] =
    R"({"event":"lynxsdk_fluency_event","page_id":"high/template.js","sample_rate":0})";

TEST(FluencySamplingServiceTest, SamplesExactPageAndUsesAbsoluteRate) {
  FluencySamplingService service;
  EXPECT_FALSE(service.SamplePage("low/template.js"));
  ASSERT_TRUE(
      service.Install(Policy(1, std::string(kLowRule) + "," + kHighRule)));
  const auto low = service.SamplePage("low/template.js");
  ASSERT_TRUE(low);
  EXPECT_TRUE(low->collect);
  EXPECT_EQ(low->sample_rate, 1);
  EXPECT_EQ(low->config_version, 1);
  const auto high = service.SamplePage("high/template.js");
  ASSERT_TRUE(high);
  EXPECT_FALSE(high->collect);
  EXPECT_EQ(high->sample_rate, 0);
  EXPECT_FALSE(service.SamplePage("Low/template.js"));
  EXPECT_FALSE(service.SamplePage("https://example.com/low/template.js"));
}

TEST(FluencySamplingServiceTest, RejectsInvalidUpdatesWithoutDroppingPolicy) {
  FluencySamplingService service;
  ASSERT_TRUE(service.Install(Policy(4, kLowRule)));
  EXPECT_FALSE(service.Install(Policy(4, "")));
  EXPECT_FALSE(service.Install(Policy(3, "")));
  EXPECT_FALSE(service.Install(Policy(9007199254740992LL, "")));
  EXPECT_FALSE(
      service.Install(Policy(5, std::string(kLowRule) + "," + kLowRule)));
  EXPECT_FALSE(service.Install(Policy(
      5,
      R"({"event":"lynxsdk_fluency_event","page_id":"../template.js","sample_rate":1})")));
  EXPECT_FALSE(service.Install(Policy(
      5,
      R"({"event":"lynxsdk_fluency_event","page_id":"low/template.js","sample_rate":2})")));
  EXPECT_FALSE(service.Install(Policy(
      5, R"({"event":"other","page_id":"low/template.js","sample_rate":1})")));
  EXPECT_FALSE(service.Install(Policy(5, "") + std::string("\0", 1)));
  EXPECT_FALSE(
      service.Install(R"({"config_version":5,"config_version":5,"rules":[]})"));
  const auto old = service.SamplePage("low/template.js");
  ASSERT_TRUE(old);
  EXPECT_EQ(old->config_version, 4);
  ASSERT_TRUE(service.Install(Policy(5, "")));
  EXPECT_FALSE(service.SamplePage("low/template.js"));
}

TEST(FluencySamplingServiceTest, ConcurrentReadSeesOneVersion) {
  constexpr char kSkipRule[] =
      R"({"event":"lynxsdk_fluency_event","page_id":"low/template.js","sample_rate":0})";
  FluencySamplingService service;
  ASSERT_TRUE(service.Install(Policy(1, kLowRule)));
  std::atomic<bool> consistent{true};
  std::thread updater([&]() {
    for (int version = 2; version <= 500; ++version) {
      if (!service.Install(
              Policy(version, version % 2 ? kLowRule : kSkipRule))) {
        consistent = false;
      }
    }
  });
  for (int i = 0; i < 2000; ++i) {
    const auto result = service.SamplePage("low/template.js");
    if (!result || result->collect != (result->config_version % 2 != 0) ||
        result->sample_rate != (result->collect ? 1.0 : 0.0)) {
      consistent = false;
    }
  }
  updater.join();
  EXPECT_TRUE(consistent);
}

TEST(FluencySamplingServiceTest, SupportsLargePolicyAndRejectsOverLimit) {
  FluencySamplingService service;
  std::string rules;
  for (int i = 0; i < 50000; ++i) {
    if (i > 0) {
      rules += ',';
    }
    rules += R"({"event":"lynxsdk_fluency_event","page_id":"pages/)" +
             std::to_string(i) + R"(/template.js","sample_rate":0.005})";
  }
  ASSERT_TRUE(service.Install(Policy(1, rules)));
  const auto decision = service.SamplePage("pages/49999/template.js");
  ASSERT_TRUE(decision);
  EXPECT_DOUBLE_EQ(decision->sample_rate, 0.005);
  rules += ',';
  rules += kLowRule;
  EXPECT_FALSE(service.Install(Policy(2, rules)));
  EXPECT_FALSE(service.SamplePage("low/template.js"));
}

}  // namespace
}  // namespace tasm
}  // namespace lynx
