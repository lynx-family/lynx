// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_exposure.h"

#include <memory>
#include <utility>

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/testing/stubs/exposure_platform_stubs.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx::tasm::harmony {
namespace {

lepus::Value Dataset(int version) {
  auto dataset = lepus::Dictionary::Create();
  dataset->SetValue("version", version);
  return lepus::Value(std::move(dataset));
}

class HarmonyUIExposureTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // Keep pending callbacks tied to explicit exposure requests in these tests.
    auto frame_rate_options = lepus::Dictionary::Create();
    frame_rate_options->SetValue("forPageRect", 0);
    exposure_->SetObserverFrameRate(
        lepus::Value(std::move(frame_rate_options)));
    target_.dataset = Dataset(1);
    exposure_->AddUIToExposedMap(&target_, "row", {}, true);
    exposure_->OnRootAttachedToViewTree();
  }

  void ExpectEvent(const CustomEvent& event, const char* name, int version) {
    EXPECT_EQ(event.Name(), name);
    EXPECT_EQ(event.ID(), target_.Sign());
    EXPECT_EQ(event.ParamName(), "detail");
    const auto& detail = event.ParamValue();
    EXPECT_EQ(detail.GetProperty("sign").Number(), target_.Sign());
    EXPECT_EQ(detail.GetProperty("unique-id").StdString(), "row");
    EXPECT_EQ(detail.GetProperty("exposure-id").StdString(), "card");
    EXPECT_EQ(detail.GetProperty("exposure-scene").StdString(), "feed");
    EXPECT_EQ(detail.GetProperty("dataset").GetProperty("version").Number(),
              version);
    EXPECT_EQ(detail.GetProperty("dataSet").GetProperty("version").Number(),
              version);
  }

  UIBase target_{42};
  UIOwner owner_{target_};
  UIObserver observer_;
  std::shared_ptr<UIExposure> exposure_ =
      std::make_shared<UIExposure>(&observer_, &owner_);
};

TEST_F(HarmonyUIExposureTest, DisappearUsesLastVisibleDataset) {
  target_.dataset = Dataset(2);
  target_.visible = true;
  exposure_->ExecExposureCheck();
  ASSERT_EQ(owner_.events.size(), 1u);
  ExpectEvent(owner_.events[0], "uiappear", 2);

  target_.dataset = Dataset(3);
  exposure_->ExecExposureCheck();
  ASSERT_EQ(owner_.events.size(), 1u);

  target_.dataset = Dataset(4);
  target_.visible = false;
  exposure_->ExecExposureCheck();
  exposure_->ExecExposureCheck();
  ASSERT_EQ(owner_.events.size(), 2u);
  ExpectEvent(owner_.events[1], "uidisappear", 3);
  EXPECT_EQ(owner_.global_event_count, 0);
}

TEST_F(HarmonyUIExposureTest, RefreshDispatchesPreviousExitBeforeCurrentEntry) {
  target_.dataset = Dataset(2);
  target_.visible = true;
  exposure_->ExecExposureCheck();

  target_.dataset = Dataset(3);
  exposure_->RefreshUIInExposedMap(&target_, "row");
  exposure_->ExecExposureCheck();
  exposure_->ExecExposureCheck();

  ASSERT_EQ(owner_.events.size(), 3u);
  ExpectEvent(owner_.events[0], "uiappear", 2);
  ExpectEvent(owner_.events[1], "uidisappear", 2);
  ExpectEvent(owner_.events[2], "uiappear", 3);
  EXPECT_EQ(owner_.global_event_count, 0);
}

TEST_F(HarmonyUIExposureTest, ReattachDoesNotOverrideSilentStop) {
  target_.visible = true;
  exposure_->ExecExposureCheck();
  auto options = lepus::Dictionary::Create();
  options->SetValue("sendEvent", false);
  exposure_->StopExposure(lepus::Value(std::move(options)));
  exposure_->OnRootDetachedFromViewTree();
  target_.visible = false;
  target_.dataset = Dataset(2);
  ASSERT_TRUE(owner_.VSyncMonitor()->RunScheduledCallback());
  ASSERT_FALSE(owner_.VSyncMonitor()->HasScheduledCallback());

  exposure_->OnRootAttachedToViewTree();
  EXPECT_FALSE(owner_.VSyncMonitor()->HasScheduledCallback());
  exposure_->ExecExposureCheck();
  ASSERT_EQ(owner_.events.size(), 1u);
  ExpectEvent(owner_.events[0], "uiappear", 1);

  exposure_->ResumeExposure();
  ASSERT_TRUE(owner_.VSyncMonitor()->RunScheduledCallback());
  EXPECT_FALSE(owner_.VSyncMonitor()->HasScheduledCallback());
  ASSERT_EQ(owner_.events.size(), 2u);
  ExpectEvent(owner_.events[1], "uidisappear", 1);
}

TEST_F(HarmonyUIExposureTest, ResumeWaitsForDetachedRootBeforeReentry) {
  target_.visible = true;
  exposure_->ExecExposureCheck();
  exposure_->StopExposure({});
  ASSERT_EQ(owner_.events.size(), 2u);
  ExpectEvent(owner_.events[1], "uidisappear", 1);

  exposure_->OnRootDetachedFromViewTree();
  target_.dataset = Dataset(2);
  ASSERT_TRUE(owner_.VSyncMonitor()->RunScheduledCallback());
  ASSERT_FALSE(owner_.VSyncMonitor()->HasScheduledCallback());

  exposure_->ResumeExposure();
  EXPECT_FALSE(owner_.VSyncMonitor()->HasScheduledCallback());
  exposure_->ExecExposureCheck();
  ASSERT_EQ(owner_.events.size(), 2u);

  exposure_->OnRootAttachedToViewTree();
  ASSERT_TRUE(owner_.VSyncMonitor()->RunScheduledCallback());
  EXPECT_FALSE(owner_.VSyncMonitor()->HasScheduledCallback());
  ASSERT_EQ(owner_.events.size(), 3u);
  ExpectEvent(owner_.events[2], "uiappear", 2);
}

}  // namespace
}  // namespace lynx::tasm::harmony
