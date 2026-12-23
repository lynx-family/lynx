// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef GFX_ANIMATION_PLATFORM_ANIMATION_H_
#define GFX_ANIMATION_PLATFORM_ANIMATION_H_

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>

#include "base/include/fml/memory/ref_counted.h"
#include "base/include/fml/memory/ref_ptr.h"
#include "base/include/fml/time/time_point.h"
#include "base/include/value/base_string.h"
#include "base/include/vector.h"
#include "gfx/animation/animation_keyframe.h"
#include "gfx/animation/animation_types.h"

namespace lynx {
namespace gfx {

using AnimationId = uint64_t;

enum class AnimationKind : uint8_t {
  kKeyframe = 0,
  kTransition,
};

enum class AnimationBackendType : uint8_t {
  kNone = 0,
  kIOS,
  kAndroid,
};

enum class PlatformAnimationCommandType : uint8_t {
  kHandoff = 0,
  kUpdate,
  kCancel,
  // Release the platform executor when Core takes over. A transition detach
  // can capture the displayed value for a new target or preserve playback.
  kDetach,
};

// Shared across the animation and UI threads. Executors own neither the clock
// nor the lifecycle: rebuilding one must not restart the logical animation.
class AnimationPlaybackState final
    : public fml::RefCountedThreadSafe<AnimationPlaybackState> {
 public:
  // Tracks claimed lifecycle events, independently of the timing phase.
  // A timing update can allow kFinished to transition back to kStarted.
  enum class EventState { kNotStarted, kStarted, kFinished, kCanceled };

  AnimationPlaybackState(fml::TimeDelta current_time, bool paused,
                         EventState event_state)
      : current_time_(current_time),
        paused_(paused),
        event_state_(event_state) {}

  // Return the animation's local playback position at reference_time, a point
  // on the system monotonic clock. The result and the argument have different
  // time origins. Inspector controls can query several animations at one point.
  fml::TimeDelta CurrentTime(
      fml::TimePoint reference_time = fml::TimePoint::Now()) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return CurrentTimeLocked(reference_time);
  }

  // Capture the local playback position at the supplied monotonic clock point
  // before changing pause state, so paused time does not advance the animation.
  void SetPaused(bool paused,
                 fml::TimePoint reference_time = fml::TimePoint::Now()) {
    std::lock_guard<std::mutex> lock(mutex_);
    current_time_ = CurrentTimeLocked(reference_time);
    reference_time_ = reference_time;
    paused_ = paused;
  }

  // Set the local playback position to current_time at the monotonic clock
  // point reference_time. This changes the position without changing pause
  // state.
  void SetCurrentTime(fml::TimeDelta current_time,
                      fml::TimePoint reference_time = fml::TimePoint::Now()) {
    std::lock_guard<std::mutex> lock(mutex_);
    current_time_ = current_time;
    reference_time_ = reference_time;
  }

  // On transition handoff the platform supplies a local position. Only
  // Core's VSync samples advance it, including at the default rate.
  void ResumeTimeline(fml::TimeDelta current_time, double playback_rate) {
    std::lock_guard<std::mutex> lock(mutex_);
    current_time_ = current_time;
    playback_rate_ = playback_rate;
    frame_origin_ = fml::TimePoint::Min();
    uses_frame_time_ = true;
  }

  // Core sampler only. Inspector commands never establish the frame origin.
  bool UsesFrameTime() const { return uses_frame_time_; }

  fml::TimePoint ScaleFrameTime(fml::TimePoint frame_time) {
    if (playback_rate_ == 1.0) {
      return frame_time;
    }
    if (frame_origin_ == fml::TimePoint::Min()) {
      frame_origin_ = frame_time;
    }
    return frame_origin_ + (frame_time - frame_origin_) * playback_rate_;
  }

  uint64_t ChangeExecutor() {
    std::lock_guard<std::mutex> lock(mutex_);
    return ++executor_;
  }

  bool IsCurrentExecutor(uint64_t executor) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return executor == executor_;
  }

  EventState event_state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return event_state_;
  }

  bool ClaimEvent(uint64_t executor, EventState event_state,
                  bool allow_reentry = true) {
    std::lock_guard<std::mutex> lock(mutex_);
    // Ignore callbacks from an executor that no longer owns the animation.
    if (executor != executor_) {
      return false;
    }
    // Do not emit the same lifecycle event again while its event state is
    // unchanged.
    if (event_state_ == event_state) {
      return false;
    }
    // Cancellation is terminal for this logical animation.
    if (event_state_ == EventState::kCanceled) {
      return false;
    }
    // Removing an already finished animation must not emit a cancel event.
    if (event_state == EventState::kCanceled &&
        event_state_ == EventState::kFinished) {
      return false;
    }
    // When reentry is disabled, allow only the initial start from kNotStarted.
    // Rebuilding a completed fill must not emit another start event.
    if (!allow_reentry && event_state == EventState::kStarted &&
        event_state_ != EventState::kNotStarted) {
      return false;
    }
    event_state_ = event_state;
    return true;
  }

 private:
  fml::TimeDelta CurrentTimeLocked(fml::TimePoint reference_time) const {
    if (paused_ || uses_frame_time_) {
      return current_time_;
    }
    return current_time_ + (reference_time - reference_time_);
  }

  mutable std::mutex mutex_;
  // These fields form an anchor: at monotonic clock point reference_time_, the
  // animation's local playback position is current_time_. While running, add
  // elapsed monotonic time to that position; while paused, keep it unchanged.
  // current_time_ is a duration on the animation timeline, not a clock
  // timestamp.
  fml::TimeDelta current_time_;
  // System monotonic clock point corresponding to current_time_, not the
  // animation's start time or its local playback position.
  fml::TimePoint reference_time_{fml::TimePoint::Now()};
  double playback_rate_{1.0};
  fml::TimePoint frame_origin_{fml::TimePoint::Min()};
  bool uses_frame_time_{false};
  bool paused_;
  EventState event_state_;
  // Execution ownership token, incremented when switching between New Animator
  // and platform execution. Commands and callbacks carrying an older token
  // must not act on this logical animation.
  uint64_t executor_{0};
};

using TimingFunctionCapabilityMask = uint8_t;
inline constexpr TimingFunctionCapabilityMask kTimingFunctionLinear = 1 << 0;
inline constexpr TimingFunctionCapabilityMask kTimingFunctionCubicBezier = 1
                                                                           << 1;
inline constexpr TimingFunctionCapabilityMask kTimingFunctionSteps = 1 << 2;
inline constexpr TimingFunctionCapabilityMask kAllTimingFunctions =
    kTimingFunctionLinear | kTimingFunctionCubicBezier | kTimingFunctionSteps;

using TransformAxisCapabilityMask = uint8_t;
inline constexpr TransformAxisCapabilityMask kTransformAxisX = 1 << 0;
inline constexpr TransformAxisCapabilityMask kTransformAxisY = 1 << 1;
inline constexpr TransformAxisCapabilityMask kTransformAxisZ = 1 << 2;
inline constexpr TransformAxisCapabilityMask kTransformAxesXY =
    kTransformAxisX | kTransformAxisY;
inline constexpr TransformAxisCapabilityMask kTransformAxesXYZ =
    kTransformAxesXY | kTransformAxisZ;

using TransformUnitCapabilityMask = uint8_t;
inline constexpr TransformUnitCapabilityMask kTransformUnitNumber = 1 << 0;
inline constexpr TransformUnitCapabilityMask kTransformUnitPercent = 1 << 1;
inline constexpr TransformUnitCapabilityMask kAllTransformUnits =
    kTransformUnitNumber | kTransformUnitPercent;

using TransformMatrixCapabilityMask = uint8_t;
inline constexpr TransformMatrixCapabilityMask kTransformMatrix2D = 1 << 0;
inline constexpr TransformMatrixCapabilityMask kTransformMatrix3D = 1 << 1;
inline constexpr TransformMatrixCapabilityMask kAllTransformMatrices =
    kTransformMatrix2D | kTransformMatrix3D;

struct TransformValueCapability {
  // Units are declared per axis; a zero mask means the axis is unsupported.
  TransformUnitCapabilityMask translate_x_units{0};
  TransformUnitCapabilityMask translate_y_units{0};
  TransformUnitCapabilityMask translate_z_units{0};
  TransformAxisCapabilityMask rotate_axes{0};
  TransformAxisCapabilityMask scale_axes{0};
  TransformAxisCapabilityMask skew_axes{0};
  TransformMatrixCapabilityMask matrix_dimensions{0};
};

struct AnimationPropertyCapability {
  AnimationKind kind{AnimationKind::kKeyframe};
  AnimationPropertyType property{AnimationPropertyType::kNone};
  KeyframeValueType value_type{KeyframeValueType::kUnknown};
  bool supports_per_keyframe_timing{false};
  TimingFunctionCapabilityMask timing_functions{kAllTimingFunctions};
  TransformValueCapability transform;
};

using AnimationEventCapabilityMask = uint8_t;
inline constexpr AnimationEventCapabilityMask kAnimationEventStart = 1 << 0;
inline constexpr AnimationEventCapabilityMask kAnimationEventEnd = 1 << 1;
inline constexpr AnimationEventCapabilityMask kAnimationEventCancel = 1 << 2;
inline constexpr AnimationEventCapabilityMask kAnimationEventIteration = 1 << 3;

struct AnimationEventCapability {
  AnimationKind kind{AnimationKind::kKeyframe};
  AnimationEventCapabilityMask events{0};
};

// Read-only entries borrowed from backend-owned storage. The storage must
// outlive every copy of this view.
template <typename T>
class AnimationCapabilityView {
 public:
  constexpr AnimationCapabilityView() = default;
  constexpr AnimationCapabilityView(const T* data, std::size_t size)
      : data_(data), size_(size) {}
  template <std::size_t N>
  constexpr AnimationCapabilityView(const T (&data)[N])
      : AnimationCapabilityView(data, N) {}

  constexpr const T* data() const { return data_; }
  constexpr std::size_t size() const { return size_; }
  constexpr const T* begin() const { return data_; }
  constexpr const T* end() const { return size_ ? data_ + size_ : data_; }

 private:
  const T* data_{nullptr};
  std::size_t size_{0};
};

struct AnimationBackendCapabilities {
  AnimationBackendType backend{AnimationBackendType::kNone};
  AnimationCapabilityView<AnimationPropertyCapability> properties;
  // Event support belongs to the whole animation, independently of properties.
  AnimationCapabilityView<AnimationEventCapability> event_capabilities;

  bool SupportsEvents(AnimationKind kind,
                      AnimationEventCapabilityMask required) const {
    if (required == 0) {
      return true;
    }
    for (const auto& capability : event_capabilities) {
      if (capability.kind == kind) {
        return (required & ~capability.events) == 0;
      }
    }
    return false;
  }

  const AnimationPropertyCapability* FindProperty(
      AnimationKind kind, AnimationPropertyType property,
      KeyframeValueType value_type) const {
    for (const auto& capability : properties) {
      if (capability.kind == kind && capability.property == property &&
          capability.value_type == value_type) {
        return &capability;
      }
    }
    return nullptr;
  }
};

struct PlatformAnimationProperty {
  AnimationPropertyType property{AnimationPropertyType::kNone};
  // Keyframes move into the immutable command batch. Platform providers retain
  // the batch, so individual keyframes need no separate shared ownership.
  base::Vector<std::unique_ptr<const Keyframe>> keyframes;
  // The vector owns heap storage and does not refer to this record's address.
  using TriviallyRelocatable = bool;
};

// A platform transition detach has one UI-thread writer and a Core reader.
class PlatformTransitionSnapshot final
    : public fml::RefCountedThreadSafe<PlatformTransitionSnapshot> {
 public:
  enum class Capture { kPresentation, kTimeline, kTimelineWithHold };
  struct Rotation {
    std::array<float, 3> degrees{};
    uint8_t axes{0};
  };
  struct Timeline {
    // Local CSS time at capture, including any elapsed delay.
    fml::TimeDelta current_time;
    bool started;
    double playback_rate{1.0};
  };
  struct Value {
    float opacity{0};
    TransformOperations transform;
    Rotation rotation;
  };

  explicit PlatformTransitionSnapshot(Capture capture = Capture::kPresentation)
      : capture_(capture) {}
  bool capture_timeline() const { return capture_ != Capture::kPresentation; }
  bool keep_platform_effect() const {
    return capture_ == Capture::kTimelineWithHold;
  }
  const Timeline& timeline() const { return timeline_; }

  void Publish() { status_.store(State::kMissing, std::memory_order_release); }

  void PublishOpacity(float value, Timeline timeline = {fml::TimeDelta::Zero(),
                                                        false, 1.0}) {
    value_.opacity = value;
    timeline_ = timeline;
    status_.store(State::kReady, std::memory_order_release);
  }

  void PublishTransform(const TransformOperations& transform, Rotation rotation,
                        Timeline timeline) {
    value_.transform = transform;
    value_.rotation = rotation;
    timeline_ = timeline;
    status_.store(State::kReady, std::memory_order_release);
  }

  bool Read(const Value*& value) const {
    const auto state = status_.load(std::memory_order_acquire);
    value = state == State::kReady ? &value_ : nullptr;
    return state != State::kPending;
  }

 private:
  enum class State : uint8_t { kPending, kMissing, kReady };
  Value value_{};
  Timeline timeline_{};
  const Capture capture_;
  std::atomic<State> status_{State::kPending};
};

struct PlatformAnimationCommand {
  PlatformAnimationCommand() = default;
  PlatformAnimationCommand(PlatformAnimationCommand&&) = default;
  PlatformAnimationCommand& operator=(PlatformAnimationCommand&&) = default;
  PlatformAnimationCommand(const PlatformAnimationCommand&) = delete;
  PlatformAnimationCommand& operator=(const PlatformAnimationCommand&) = delete;

  PlatformAnimationCommandType type{PlatformAnimationCommandType::kHandoff};
  AnimationId animation_id{0};
  uint32_t generation{0};
  AnimationKind kind{AnimationKind::kKeyframe};
  bool use_uikit{false};
  bool begin_from_current_state{false};
  base::String name;
  // An update may reuse the previous keyframes when only playback or list order
  // changed. The executor must still rebuild size-dependent platform values.
  bool reuse_keyframes{false};
  // A CSS keyframe animation effect is routed atomically. A CSS transition is
  // already represented as one independently routed property animation.
  base::Vector<PlatformAnimationProperty> properties;
  // The evaluator normalizes timing_func before platform handoff.
  AnimationData animation_data;
  // Shared playback and lifecycle state for routed animations.
  fml::RefPtr<AnimationPlaybackState> playback;
  // Snapshot of playback's execution ownership token, not an animator or thread
  // ID. IsCurrentExecutor() rejects stale work after execution switches between
  // New Animator and the platform. Unlike generation, this token does not
  // change for updates that keep the same execution backend.
  uint64_t executor{0};
  fml::RefPtr<PlatformTransitionSnapshot> transition_snapshot;

  // All owning members refer to heap storage, never to this command's address.
  using TriviallyRelocatable = bool;
};

// A submitted batch is immutable. UI providers retain it to reuse its frames.
class PlatformAnimationCommandBatch final
    : public fml::RefCountedThreadSafeStorage,
      public base::Vector<PlatformAnimationCommand> {
 private:
  void ReleaseSelf() const override { delete this; }
};

}  // namespace gfx
}  // namespace lynx

#endif  // GFX_ANIMATION_PLATFORM_ANIMATION_H_
