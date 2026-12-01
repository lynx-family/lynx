// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <memory>
#include <utility>

#include "clay/flow/animation/animation_host.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

class TestLayer : public Layer {
 public:
  void Preroll(PrerollContext*) override {}
  void Paint(PaintContext&) const override {}
};

class AnimationHostTest : public ::testing::Test, public AnimatorTarget {
 protected:
  AnimationHandler* GetAnimationHandler() override { return &handler_; }
  FloatSize PercentageResolutionSize() override { return {}; }
  void GetProperty(ClayAnimationPropertyType, float& value) override {
    value = 0.f;
  }

  ValueAnimator* AddTransition(AnimationMutator& mutator, bool notified) {
    auto manager = std::make_unique<TransitionManager>(this);
    TransitionData data;
    data.property = ClayAnimationPropertyType::kOpacity;
    data.duration = 100;
    manager->AppendData(data);
    manager->TransitionTo(data.property, 1.f);
    auto animators = manager->GetStartedAnimators();
    if (animators.size() != 1u) {
      return nullptr;
    }
    auto* animator = animators.front();
    animator->SetStartListenersCalled(notified);
    mutator.AddTransitionManager(std::move(manager));
    return animator;
  }

  static auto AddOpacity(AnimationHost& host, Layer& layer, ElementId element) {
    auto mutator =
        std::make_shared<OpacityMutator>(element, layer.unique_id(), 1.f);
    host.AddAnimationMutator(&layer, mutator);
    return mutator;
  }
  static auto AddPicture(AnimationHost& host, Layer& layer, ElementId element) {
    auto mutator =
        std::make_shared<PictureMutator>(element, layer.unique_id(), nullptr);
    host.AddAnimationMutator(&layer, mutator);
    return mutator;
  }

  AnimationHandler handler_;
  std::shared_ptr<AnimationHost> previous = std::make_shared<AnimationHost>();
  std::shared_ptr<AnimationHost> current = std::make_shared<AnimationHost>();
};

TEST_F(AnimationHostTest, NonPictureSyncsByLayerRatherThanElement) {
  TestLayer reused, added;
  const ElementId element(1);
  ASSERT_NE(AddTransition(*AddOpacity(*previous, reused, element), true),
            nullptr);
  auto* matched =
      AddTransition(*AddOpacity(*current, reused, ElementId(2)), false);
  auto* unmatched = AddTransition(*AddOpacity(*current, added, element), false);
  ASSERT_NE(matched, nullptr);
  ASSERT_NE(unmatched, nullptr);
  current->MergeAnimations(previous.get());
  EXPECT_TRUE(matched->StartListenersCalled());
  EXPECT_FALSE(unmatched->StartListenersCalled());
}

TEST_F(AnimationHostTest, PicturesSyncInPreviousSnapshotOrder) {
  TestLayer first, second, replacement, other_element;
  const ElementId element(1, 100);
  AnimationMutators registered;
  for (auto* layer : {&first, &second}) {
    registered.emplace(layer->unique_id(),
                       AddPicture(*previous, *layer, element));
  }
  // The legacy contract is the traversal of a copied table, not insertion
  // order (which differs between standard library implementations).
  const AnimationMutators snapshot = registered;
  bool last = false;
  for (const auto& entry : snapshot) {
    ASSERT_NE(AddTransition(*entry.second, last), nullptr);
    last = !last;
  }
  auto* picture =
      AddTransition(*AddPicture(*current, replacement, element), false);
  auto* unmatched = AddTransition(
      *AddPicture(*current, other_element, ElementId(1, 101)), false);
  ASSERT_NE(picture, nullptr);
  ASSERT_NE(unmatched, nullptr);
  current->MergeAnimations(previous.get());
  EXPECT_TRUE(picture->StartListenersCalled());
  EXPECT_FALSE(unmatched->StartListenersCalled());
}

TEST_F(AnimationHostTest, RetainsRunningMutatorOnceAndSkipsInactiveLayers) {
  TestLayer running, idle, missing;
  const ElementId element(1);
  auto active = AddOpacity(*previous, running, element);
  ASSERT_NE(AddTransition(*active, true), nullptr);
  AddOpacity(*previous, idle, element);
  for (auto* layer : {&running, &idle, &missing}) {
    current->AddRetainedLayerId(layer->unique_id());
  }
  current->MergeAnimations(previous.get());
  ASSERT_TRUE(current->HasAnimation(running.unique_id()));
  EXPECT_EQ(current->GetAnimationMutator(running.unique_id()), active);
  EXPECT_FALSE(current->HasAnimation(idle.unique_id()));
  EXPECT_FALSE(current->HasAnimation(missing.unique_id()));
  // A later merge must not retry a retained ID that was previously idle.
  ASSERT_NE(
      AddTransition(*previous->GetAnimationMutator(idle.unique_id()), true),
      nullptr);
  current->MergeAnimations(previous.get());
  EXPECT_FALSE(current->HasAnimation(idle.unique_id()));
}

}  // namespace
}  // namespace clay
