// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <array>
#include <initializer_list>

#include "clay/ui/event/key_event.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

struct ModifierKeys {
  LogicalKeyboardKey left;
  LogicalKeyboardKey right;
  LogicalKeyboardKey generic;
  uint32_t flag;
};

constexpr std::array<ModifierKeys, 4> kModifierKeys{{
    {LogicalKeyboardKey::kShiftLeft, LogicalKeyboardKey::kShiftRight,
     LogicalKeyboardKey::kShift, kKeyModifierShift},
    {LogicalKeyboardKey::kControlLeft, LogicalKeyboardKey::kControlRight,
     LogicalKeyboardKey::kControl, kKeyModifierControl},
    {LogicalKeyboardKey::kAltLeft, LogicalKeyboardKey::kAltRight,
     LogicalKeyboardKey::kAlt, kKeyModifierAlt},
    {LogicalKeyboardKey::kMetaLeft, LogicalKeyboardKey::kMetaRight,
     LogicalKeyboardKey::kMeta, kKeyModifierMeta},
}};

class KeyModifierStateTest : public ::testing::Test {
 protected:
  void SetUp() override { ReleaseAllModifiers(); }
  void TearDown() override { ReleaseAllModifiers(); }

  static void Update(LogicalKeyboardKey key, KeyEventType type,
                     bool synthesized = false) {
    const KeyEvent event(0, type, uint64_t{0}, static_cast<uint64_t>(key),
                         synthesized, "");
    UpdateKeyModifierState(event);
  }

  static void ReleaseAllModifiers() {
    for (const auto& keys : kModifierKeys) {
      Update(keys.left, KeyEventType::kUp);
      Update(keys.right, KeyEventType::kUp);
      Update(keys.generic, KeyEventType::kUp);
    }
  }
};

TEST_F(KeyModifierStateTest, StartsWithoutModifiers) {
  EXPECT_EQ(GetKeyModifierState(), kKeyModifierNone);
}

TEST_F(KeyModifierStateTest, TracksEverySideOnKeyDownAndKeyUp) {
  for (const auto& keys : kModifierKeys) {
    for (const auto key : {keys.left, keys.right}) {
      SCOPED_TRACE(static_cast<uint64_t>(key));
      Update(key, KeyEventType::kDown);
      EXPECT_EQ(GetKeyModifierState(), keys.flag);
      Update(key, KeyEventType::kUp);
      EXPECT_EQ(GetKeyModifierState(), kKeyModifierNone);
    }
  }
}

TEST_F(KeyModifierStateTest, ReleasingOneSideKeepsTheOtherSideHeld) {
  for (const auto& keys : kModifierKeys) {
    for (const auto first : {keys.left, keys.right}) {
      const auto second = first == keys.left ? keys.right : keys.left;
      SCOPED_TRACE(static_cast<uint64_t>(first));
      Update(first, KeyEventType::kDown);
      Update(second, KeyEventType::kDown);
      Update(first, KeyEventType::kUp);
      EXPECT_EQ(GetKeyModifierState(), keys.flag);
      Update(second, KeyEventType::kUp);
      EXPECT_EQ(GetKeyModifierState(), kKeyModifierNone);
    }
  }
}

TEST_F(KeyModifierStateTest, GenericKeysUseTheLeftSide) {
  for (const auto& keys : kModifierKeys) {
    Update(keys.generic, KeyEventType::kDown);
    EXPECT_EQ(GetKeyModifierState(), keys.flag);
    Update(keys.left, KeyEventType::kUp);
    EXPECT_EQ(GetKeyModifierState(), kKeyModifierNone);
    Update(keys.left, KeyEventType::kDown);
    Update(keys.generic, KeyEventType::kUp);
    EXPECT_EQ(GetKeyModifierState(), kKeyModifierNone);
    Update(keys.generic, KeyEventType::kDown);
    Update(keys.right, KeyEventType::kDown);
    Update(keys.generic, KeyEventType::kUp);
    EXPECT_EQ(GetKeyModifierState(), keys.flag);
    Update(keys.right, KeyEventType::kUp);
  }
}

TEST_F(KeyModifierStateTest, RepeatedEventsDoNotRequireExtraKeyUps) {
  for (const auto& keys : kModifierKeys) {
    Update(keys.right, KeyEventType::kRepeat);
    EXPECT_EQ(GetKeyModifierState(), keys.flag);
    Update(keys.right, KeyEventType::kDown);
    Update(keys.right, KeyEventType::kDown);
    Update(keys.right, KeyEventType::kRepeat);
    EXPECT_EQ(GetKeyModifierState(), keys.flag);
    Update(keys.right, KeyEventType::kUp);
    Update(keys.right, KeyEventType::kUp);
    EXPECT_EQ(GetKeyModifierState(), kKeyModifierNone);
  }
}

TEST_F(KeyModifierStateTest, CombinesModifiersAndReleasesThemIndependently) {
  uint32_t expected = kKeyModifierNone;
  for (const auto& keys : kModifierKeys) {
    Update(keys.left, KeyEventType::kDown);
    expected |= keys.flag;
    EXPECT_EQ(GetKeyModifierState(), expected);
  }
  for (const auto& keys : kModifierKeys) {
    Update(keys.left, KeyEventType::kUp);
    expected &= ~keys.flag;
    EXPECT_EQ(GetKeyModifierState(), expected);
  }
}

TEST_F(KeyModifierStateTest, NonModifierKeysPreserveHeldModifiers) {
  for (const auto& keys : kModifierKeys) {
    Update(keys.left, KeyEventType::kDown);
    for (const auto type :
         {KeyEventType::kDown, KeyEventType::kRepeat, KeyEventType::kUp}) {
      Update(LogicalKeyboardKey::kKeyA, type);
      EXPECT_EQ(GetKeyModifierState(), keys.flag);
    }
    Update(keys.left, KeyEventType::kUp);
  }
}

TEST_F(KeyModifierStateTest, TextCommitEventsDoNotChangeModifierState) {
  for (const auto& keys : kModifierKeys) {
    for (const auto type :
         {KeyEventType::kCommitText, KeyEventType::kCommitComposingText}) {
      Update(keys.left, type);
      EXPECT_EQ(GetKeyModifierState(), kKeyModifierNone);
      Update(keys.left, KeyEventType::kDown);
      Update(keys.left, type);
      EXPECT_EQ(GetKeyModifierState(), keys.flag);
      Update(keys.left, KeyEventType::kUp);
    }
  }
}

TEST_F(KeyModifierStateTest, SynthesizedKeyUpsReleaseHeldModifiers) {
  for (const auto& keys : kModifierKeys) {
    Update(keys.left, KeyEventType::kDown);
    Update(keys.right, KeyEventType::kDown);
    Update(keys.left, KeyEventType::kUp, true);
    EXPECT_EQ(GetKeyModifierState(), keys.flag);
    Update(keys.right, KeyEventType::kUp, true);
    EXPECT_EQ(GetKeyModifierState(), kKeyModifierNone);
  }
}

}  // namespace
}  // namespace clay
