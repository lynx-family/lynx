// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/android/painting_context_android.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

#include "base/include/value/array.h"
#include "base/include/value/table.h"
#include "base/trace/native/trace_event.h"
#include "core/animation/animation_backend_evaluator.h"
#include "core/base/android/android_jni.h"
#include "core/base/android/jni_helper.h"
#include "core/renderer/css/css_property.h"
#include "core/renderer/css/css_style_utils.h"
#include "core/renderer/dom/android/lepus_message_consumer.h"
#include "core/renderer/dom/android/lynx_template_bundle_android.h"
#include "core/renderer/starlight/style/css_type.h"
#include "core/renderer/ui_wrapper/common/android/platform_extra_bundle_android.h"
#include "core/renderer/ui_wrapper/common/android/prop_bundle_android.h"
#include "core/renderer/ui_wrapper/layout/android/text_layout_android.h"
#include "core/renderer/ui_wrapper/layout/layout_node.h"
#include "core/renderer/ui_wrapper/layout/textra/text_layout_textra.h"
#include "core/renderer/utils/android/text_utils_android.h"
#include "core/renderer/utils/android/value_converter_android.h"
#include "core/runtime/js/bindings/modules/android/method_invoker.h"
#include "core/shell/lynx_ui_operation_async_queue.h"
#include "core/value_wrapper/value_impl_lepus.h"
#include "gfx/animation/capabilities/android_animation_capabilities_generated.h"
#include "platform/android/lynx_android/src/main/jni/gen/PaintingContext_jni.h"
#include "platform/android/lynx_android/src/main/jni/gen/PaintingContext_register_jni.h"

namespace lynx {
namespace jni {
bool RegisterJNIForPaintingContext(JNIEnv* env) {
  return RegisterNativesImpl(env);
}
}  // namespace jni
}  // namespace lynx

void InvokeCallback(JNIEnv* env, jobject jcaller, jlong context, jint callback,
                    jobject array) {
  if (!context) {
    return;
  }

  const auto& para =
      lynx::tasm::android::ValueConverterAndroid::ConvertJavaOnlyArrayToLepus(
          env, array);
  constexpr const static int32_t sErrCodeIndex = 0;
  constexpr const static int32_t sDataIndex = 1;
  reinterpret_cast<lynx::tasm::PaintingContextAndroid*>(context)
      ->InvokeUIMethodCallback(callback,
                               para.Array()->get(sErrCodeIndex).Int32(),
                               para.Array()->get(sDataIndex));
}

jlong CreatePaintingContext(JNIEnv* env, jobject jcaller,
                            jobject painting_context, jobject text_layout,
                            jlong textra, jint thread_strategy,
                            jboolean enable_context_free) {
  return reinterpret_cast<jlong>(new lynx::tasm::PaintingContextAndroid(
      env, painting_context, text_layout, textra, thread_strategy,
      enable_context_free));
}

jboolean CompletePlatformTransition(JNIEnv* env, jobject jcaller,
                                    jlong playback, jlong executor,
                                    jboolean finished, jboolean discarded) {
  using EventState = lynx::gfx::AnimationPlaybackState::EventState;
  auto* state = reinterpret_cast<lynx::gfx::AnimationPlaybackState*>(playback);
  const bool claimed =
      finished && state->ClaimEvent(executor, EventState::kFinished);
  if (discarded) {
    state->ClaimEvent(executor, EventState::kCanceled);
  }
  state->Release();
  return claimed;
}

// Each command retains one playback reference until Java retires its track.
// Keep the values in sync with KeyframeManager.Playback.
jboolean ClaimKeyframeEvent(JNIEnv* env, jobject jcaller, jlong playback,
                            jlong executor, jint event, jboolean active) {
  using Playback = lynx::gfx::AnimationPlaybackState;
  using State = Playback::EventState;
  auto* state = reinterpret_cast<Playback*>(playback);
  switch (event) {
    case 0:
      state->Release();
      return false;
    case 1:
      return state->ClaimEvent(executor, State::kStarted, active);
    case 2:
      return state->ClaimEvent(executor, State::kFinished);
    case 3:
      return state->ClaimEvent(executor, State::kCanceled);
    case 4:
      // Crossing an iteration boundary leaves the playback state unchanged.
      return state->event_state() == State::kStarted &&
             state->IsCurrentExecutor(executor);
    default:
      return false;
  }
}

namespace {
using Op = lynx::gfx::TransformOperation;
using Type = lynx::starlight::TransformType;
using Unit = lynx::starlight::PlatformLengthUnit;
constexpr size_t kTransformRecord = 7;
constexpr size_t kMatrixRecord = 17;

// Same ordered records as CSSStyleUtils::TransformToLepus and TransformRaw,
// packed once per track to avoid boxed arrays and per-operation JNI calls.
void AppendTransform(std::vector<jfloat>& track,
                     const lynx::gfx::TransformOperations& operations) {
  const auto start = track.size();
  track.push_back(0);
  for (const auto& op : operations.GetOperations()) {
    if (op.type == Op::kIdentity) {
      continue;
    }
    if (op.type == Op::kMatrix || op.type == Op::kMatrix3d) {
      track.push_back(static_cast<float>(
          op.type == Op::kMatrix ? Type::kMatrix : Type::kMatrix3d));
      const auto& matrix = op.matrix.matrix_data;
      track.insert(track.end(), matrix.begin(), matrix.end());
      continue;
    }
    const auto offset = track.size();
    track.resize(offset + kTransformRecord);
    auto* item = track.data() + offset;
    if (op.type == Op::kTranslate) {
      item[0] = static_cast<float>(Type::kTranslate);
      auto length = [](float* out, lynx::gfx::LengthValue v) {
        const bool percent = v.unit == lynx::gfx::LengthUnit::kPercent;
        out[0] = percent ? v.value / 100.f : v.value;
        out[1] = static_cast<float>(percent ? Unit::PERCENTAGE : Unit::NUMBER);
      };
      length(item + 1, op.translate.x);
      length(item + 3, op.translate.y);
      length(item + 5, op.translate.z);
    } else if (op.type == Op::kScale) {
      item[0] = static_cast<float>(Type::kScale);
      item[1] = op.scale.x;
      item[3] = op.scale.y;
    } else if (op.type & lynx::animation::TransitionRotation::kAllAxes) {
      item[0] = static_cast<float>(op.type == Op::kRotateX   ? Type::kRotateX
                                   : op.type == Op::kRotateY ? Type::kRotateY
                                                             : Type::kRotateZ);
      item[1] = op.rotate.degree;
    }
  }
  track[start] = static_cast<float>(track.size() - start - 1);
}

bool ReadTransform(const std::vector<jfloat>& values,
                   lynx::gfx::TransformOperations& operations) {
  auto length = [](const float* v) -> lynx::gfx::LengthValue {
    return v[1] == static_cast<float>(Unit::PERCENTAGE)
               ? lynx::gfx::LengthValue{v[0] * 100.f,
                                        lynx::gfx::LengthUnit::kPercent}
               : lynx::gfx::LengthValue{v[0]};
  };
  for (size_t i = 0; i < values.size();) {
    const auto* item = values.data() + i;
    const auto type = static_cast<Type>(item[0]);
    i += (type == Type::kMatrix || type == Type::kMatrix3d) ? kMatrixRecord
                                                            : kTransformRecord;
    if (i > values.size()) {
      return false;
    }
    switch (type) {
      case Type::kTranslate:
        operations.AppendTranslate(length(item + 1), length(item + 3),
                                   length(item + 5));
        break;
      case Type::kScale:
        operations.AppendScale(item[1], item[3]);
        break;
      case Type::kRotateX:
      case Type::kRotateY:
      case Type::kRotateZ:
        operations.AppendRotate(type == Type::kRotateX   ? Op::kRotateX
                                : type == Type::kRotateY ? Op::kRotateY
                                                         : Op::kRotateZ,
                                item[1]);
        break;
      case Type::kMatrix:
      case Type::kMatrix3d: {
        std::array<float, 16> matrix;
        std::copy_n(item + 1, matrix.size(), matrix.begin());
        operations.AppendMatrix(
            type == Type::kMatrix ? Op::kMatrix : Op::kMatrix3d, matrix);
        break;
      }
      default:
        return false;
    }
  }
  return true;
}
}  // namespace

void PublishTransitionSnapshot(JNIEnv* env, jobject jcaller, jlong snapshot,
                               jfloatArray values, jlong local_time_ms,
                               jboolean started) {
  using Snapshot = lynx::gfx::PlatformTransitionSnapshot;
  auto* output = reinterpret_cast<Snapshot*>(snapshot);
  const auto elapsed = lynx::fml::TimeDelta::FromMilliseconds(local_time_ms);
  const Snapshot::Timeline timeline{lynx::fml::TimePoint::Now() - elapsed,
                                    started != JNI_FALSE};
  const auto size = env->GetArrayLength(values);
  if (size == 1) {
    float opacity;
    env->GetFloatArrayRegion(values, 0, 1, &opacity);
    output->PublishOpacity(opacity, timeline);
  } else {
    std::vector<jfloat> data(size);
    if (size) {
      env->GetFloatArrayRegion(values, 0, size, data.data());
    }
    lynx::gfx::TransformOperations operations;
    Snapshot::Rotation rotation;
    // Only a sampled matrix carries the three trailing View angles.
    if (data.size() == kMatrixRecord + rotation.degrees.size() &&
        data[0] == static_cast<float>(Type::kMatrix3d)) {
      for (size_t i = 0; i < rotation.degrees.size(); ++i) {
        rotation.degrees[i] = data[kMatrixRecord + i];
        if (rotation.degrees[i] != 0) {
          rotation.axes |= 1u << i;
        }
      }
      data.resize(kMatrixRecord);
    }
    if (ReadTransform(data, operations)) {
      output->PublishTransform(operations, rotation, timeline);
    } else {
      output->Publish();
    }
  }
}

namespace lynx {
namespace tasm {

namespace {
constexpr size_t kInitialTreeLayoutStride = 25;
constexpr size_t kInitialTreeXIndex = 0;
constexpr size_t kInitialTreeYIndex = 1;
constexpr size_t kInitialTreeWidthIndex = 2;
constexpr size_t kInitialTreeHeightIndex = 3;
constexpr size_t kInitialTreePaddingIndex = 4;
constexpr size_t kInitialTreeMarginIndex = 8;
constexpr size_t kInitialTreeBorderIndex = 12;
constexpr size_t kInitialTreeBoundsIndex = 16;
constexpr size_t kInitialTreeStickyIndex = 20;
constexpr size_t kInitialTreeMaxHeightIndex = 24;
}  // namespace

PaintingContextAndroidRef::PaintingContextAndroidRef(JNIEnv* env, jobject impl)
    : java_ref_(base::android::ScopedWeakGlobalJavaRef<jobject>(env, impl)) {}

void PaintingContextAndroidRef::InsertPaintingNode(int parent, int child,
                                                   int index) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_INSERT_PAINTING_TASK);

  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PaintingContext_insertNode(env, local_ref.Get(), parent, child, index);
}

void PaintingContextAndroidRef::RemovePaintingNode(int parent, int child,
                                                   int index, bool is_move) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_REMOVE_PAINTING_TASK);

  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PaintingContext_removeNode(env, local_ref.Get(), parent, child);
}

void PaintingContextAndroidRef::DestroyPaintingNode(int parent, int child,
                                                    int index) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_DESTORY_PAINTING_TASK);

  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PaintingContext_destroyNode(env, local_ref.Get(), parent, child);
}

void PaintingContextAndroidRef::UpdateScrollInfo(int32_t container_id,
                                                 bool smooth,
                                                 float estimated_offset,
                                                 bool scrolling) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_UPDATE_SCROLL_INFO_TASK);

  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PaintingContext_updateScrollInfo(env, local_ref.Get(), container_id,
                                        smooth, estimated_offset, scrolling);
}

// state: 1 - Acive 2 - Fail 3 - End
void PaintingContextAndroidRef::SetGestureDetectorState(int64_t idx,
                                                        int32_t gesture_id,
                                                        int32_t state) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_SET_GESTURE_STATE_TASK);

  // Check if the Java reference is null before proceeding.
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();

  // Call the Java method to set gesture detector state.
  Java_PaintingContext_SetGestureDetectorState(env, local_ref.Get(), idx,
                                               gesture_id, state);
}

void PaintingContextAndroidRef::UpdateNodeReadyPatching(
    std::vector<int32_t> ready_ids, std::vector<int32_t> remove_ids,
    bool should_cache_external_memory_candidates) {
  if (ready_ids.empty() && remove_ids.empty()) {
    return;
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              UI_OPERATION_QUEUE_UPDATE_NODE_READY_PATCHING);
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  auto node_ready_ids =
      base::android::JNIHelper::ConvertToJNIIntArray(env, ready_ids);
  auto node_remove_ids =
      base::android::JNIHelper::ConvertToJNIIntArray(env, remove_ids);

  Java_PaintingContext_updateNodeReadyPatchingInternal(
      env, local_ref.Get(), node_ready_ids.Get(), node_remove_ids.Get(),
      static_cast<jboolean>(should_cache_external_memory_candidates));
}

void PaintingContextAndroidRef::RequestExternalMemoryReport(int64_t delay_ms) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PaintingContext_requestExternalMemoryReport(
      env, local_ref.Get(), static_cast<jlong>(delay_ms));
}

void PaintingContextAndroidRef::UpdateNodeReloadPatching(
    std::vector<int32_t> reload_ids) {
  if (reload_ids.empty()) {
    return;
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              UI_OPERATION_QUEUE_UPDATE_NODE_RELOAD_PATCHING);
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  size_t size = reload_ids.size();
  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jintArray> node_reload_ids(
      env, env->NewIntArray(size));
  env->SetIntArrayRegion(node_reload_ids.Get(), 0, size, &reload_ids[0]);
  Java_PaintingContext_updateNodeReloadPatching(env, local_ref.Get(),
                                                node_reload_ids.Get());
}

void PaintingContextAndroidRef::UpdateEventInfo(bool has_touch_pseudo) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_UPDATE_EVENT_INFO);

  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PaintingContext_updateEventInfo(env, local_ref.Get(),
                                       static_cast<jboolean>(has_touch_pseudo));
}

void PaintingContextAndroidRef::UpdateFlattenStatus(int id, bool flatten) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_UPDATE_FLATTEN_STATUS);

  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PaintingContext_updateFlattenStatus(env, local_ref.Get(), id, flatten);
}

void PaintingContextAndroidRef::ListReusePaintingNode(
    int sign, const std::string& item_key) {
  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  const auto key =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, item_key);
  Java_PaintingContext_reuseListNode(env, local_ref.Get(), sign, key.Get());
}

void PaintingContextAndroidRef::ListCellWillAppear(
    int sign, const std::string& item_key) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_LIST_CELL_WILL_APPEAR);
  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  const auto key =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, item_key);

  Java_PaintingContext_listCellAppear(env, local_ref.Get(), sign, key.Get());
}

void PaintingContextAndroidRef::ListCellDisappear(int sign, bool isExist,
                                                  const std::string& item_key) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_LIST_CELL_DISAPPEAR);
  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  const auto key =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, item_key);
  Java_PaintingContext_listCellDisappear(env, local_ref.Get(), sign, isExist,
                                         key.Get());
}

void PaintingContextAndroidRef::InsertListItemPaintingNode(int list_sign,
                                                           int child_sign) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              UI_OPERATION_QUEUE_INSERT_LIST_PAINTING_TASK);

  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PaintingContext_insertListItemNode(env, local_ref.Get(), list_sign,
                                          child_sign);
}

void PaintingContextAndroidRef::RemoveListItemPaintingNode(int list_sign,
                                                           int child_sign) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              UI_OPERATION_QUEUE_REMOVE_LIST_PAINTING_TASK);

  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PaintingContext_removeListItemNode(env, local_ref.Get(), list_sign,
                                          child_sign);
}

void PaintingContextAndroidRef::UpdateContentOffsetForListContainer(
    int32_t container_id, float content_size, float target_content_offset_x,
    float target_content_offset_y, bool is_init_scroll_offset,
    bool from_layout) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_UPDATE_OFFSET_FOR_LIST);

  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PaintingContext_updateContentSizeAndOffset(
      env, local_ref.Get(), container_id, content_size, target_content_offset_x,
      target_content_offset_y);
}

void PaintingContextAndroidRef::SetNeedMarkPaintEndTiming(
    const tasm::PipelineID& pipeline_id) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jstring> pipeline_id_ref =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, pipeline_id);
  Java_PaintingContext_setNeedMarkPaintEndTiming(env, local_ref.Get(),
                                                 pipeline_id_ref.Get());
}

void PaintingContextAndroidRef::MarkUIOperationQueueFlushForRecreateEngine(
    bool enable) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PaintingContext_markUIOperationQueueFlushForRecreateEngine(
      env, local_ref.Get(), enable);
}

void PaintingContextAndroid::SetKeyframes(
    fml::RefPtr<PropBundle> keyframes_data) {
  if (keyframes_data == nullptr) {
    return;
  }

  Enqueue([impl = impl_, keyframes_data]() {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_SET_KEYFRAME_TASK);

    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }

    PropBundleAndroid* pda =
        static_cast<PropBundleAndroid*>(keyframes_data.get());
    if (pda == nullptr) {
      return;
    }

    JNIEnv* env = base::android::AttachCurrentThread();
    Java_PaintingContext_setKeyframes(env, local_ref.Get(), pda->jni_object());
  });
}

const gfx::AnimationBackendCapabilities&
PaintingContextAndroid::GetPlatformAnimationCapabilities() {
  if constexpr (LYNX_HAS_PLATFORM_ANIMATION_BACKEND) {
    return gfx::GetAndroidAnimationBackendCapabilities();
  }
  return PaintingCtxPlatformImpl::GetPlatformAnimationCapabilities();
}

namespace {

// Android reads one packed array per property, once at
// handoff. Playback on the UI thread does not call JNI on every frame.
base::android::ScopedLocalJavaRef<jfloatArray> EncodeAnimationTrack(
    JNIEnv* env, const gfx::PlatformAnimationProperty& property) {
  const bool transform =
      property.property == gfx::AnimationPropertyType::kTransform;
  // Offset and easing precede the opacity or length-prefixed transform.
  constexpr size_t kValueOffset = 6;
  std::vector<jfloat> frames;
  frames.reserve(property.keyframes.size() *
                 (kValueOffset + 1 + (transform ? kTransformRecord : 0)));
  for (const auto& frame : property.keyframes) {
    const auto offset = frames.size();
    frames.resize(offset + kValueOffset);
    auto* data = frames.data() + offset;
    data[0] = static_cast<float>(frame->Offset());
    if (frame.get() != property.keyframes.back().get()) {
      const auto timing =
          animation::NormalizeTimingFunction(frame->timing_function());
      data[1] = static_cast<float>(timing.timing_func);
      if (timing.timing_func == gfx::TimingFunctionType::kSteps) {
        data[2] = static_cast<float>(timing.steps_type);
        data[3] = timing.x1;
      } else {
        data[2] = timing.x1;
        data[3] = timing.y1;
        data[4] = timing.x2;
        data[5] = timing.y2;
      }
    }
    if (transform) {
      AppendTransform(frames,
                      static_cast<const gfx::TransformKeyframe*>(frame.get())
                          ->ResolvedValue());
    } else {
      frames.push_back(
          static_cast<const gfx::FloatKeyframe*>(frame.get())->Value());
    }
  }
  base::android::ScopedLocalJavaRef<jfloatArray> result(
      env, env->NewFloatArray(frames.size()));
  env->SetFloatArrayRegion(result.Get(), 0, frames.size(), frames.data());
  return result;
}

}  // namespace

void PaintingContextAndroid::ApplyPlatformAnimationCommands(
    int id, fml::RefPtr<gfx::PlatformAnimationCommandBatch> commands) {
  if constexpr (!LYNX_HAS_PLATFORM_ANIMATION_BACKEND) {
    return;
  }
  Enqueue([impl = impl_, id, commands = std::move(commands)]() {
    base::android::ScopedLocalJavaRef<jobject> ui(*impl);
    JNIEnv* env = base::android::AttachCurrentThread();
    for (const auto& command : *commands) {
      const bool transition = command.kind == gfx::AnimationKind::kTransition;
      const bool cancel =
          command.type == gfx::PlatformAnimationCommandType::kCancel;
      if (cancel ||
          command.type == gfx::PlatformAnimationCommandType::kDetach) {
        auto* snapshot = command.transition_snapshot.get();
        if (!ui.IsNull()) {
          Java_PaintingContext_stopPlatformAnimation(
              env, ui.Get(), id, command.animation_id, command.generation,
              transition, cancel, reinterpret_cast<jlong>(snapshot),
              snapshot && snapshot->capture_timeline(),
              snapshot && snapshot->keep_platform_effect());
        }
        const gfx::PlatformTransitionSnapshot::Value* value = nullptr;
        if (snapshot && !snapshot->Read(value)) {
          snapshot->Publish();
        }
        continue;
      }
      const auto& playback = command.playback;
      if (!playback || !playback->IsCurrentExecutor(command.executor)) {
        continue;
      }
      if (ui.IsNull()) {
        playback->ClaimEvent(
            command.executor,
            gfx::AnimationPlaybackState::EventState::kCanceled);
        continue;
      }
      base::android::ScopedLocalJavaRef<jfloatArray> opacity, transform;
      for (const auto& track : command.properties) {
        if (track.property == gfx::AnimationPropertyType::kOpacity) {
          opacity = EncodeAnimationTrack(env, track);
        } else if (track.property == gfx::AnimationPropertyType::kTransform) {
          transform = EncodeAnimationTrack(env, track);
        }
      }
      const auto& data = command.animation_data;
      const auto handle = reinterpret_cast<jlong>(playback.get());
      if (transition) {
        if (command.properties.size() != 1 ||
            command.properties.front().keyframes.size() != 2 ||
            (opacity.IsNull() && transform.IsNull())) {
          continue;
        }
        playback->AddRef();
        Java_PaintingContext_startPlatformTransition(
            env, ui.Get(), id, command.animation_id, command.generation,
            !transform.IsNull(),
            transform.IsNull() ? opacity.Get() : transform.Get(), data.duration,
            data.delay, handle, command.executor);
      } else {
        const auto name = command.name.string_view();
        auto bytes = base::android::JNIConvertHelper::ConvertToJNIByteArray(
            env, name.data(), name.size());
        playback->AddRef();
        Java_PaintingContext_applyPlatformKeyframe(
            env, ui.Get(), id, command.animation_id, command.generation,
            bytes.Get(), opacity.Get(), transform.Get(), data.duration,
            data.delay, data.iteration_count, static_cast<jint>(data.direction),
            static_cast<jint>(data.fill_mode),
            data.play_state == gfx::AnimationPlayStateType::kPaused,
            playback->CurrentTime().ToSecondsF() * 1000, handle,
            command.executor);
      }
    }
  });
}

void PaintingContextAndroid::ConsumeGesture(int64_t idx, int32_t gesture_id,
                                            const pub::Value& params) {
  auto lepus_map = pub::ValueUtils::ConvertValueToLepusValue(params);

  Enqueue([impl = impl_, idx, gesture_id, map = std::move(lepus_map)]() {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_CONSUME_GESTURE);

    // Check if the Java reference is null before proceeding.
    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }

    JNIEnv* env = base::android::AttachCurrentThread();

    auto j_map =
        tasm::android::ValueConverterAndroid::ConvertLepusToJavaOnlyMap(map);
    // Call the Java method to consume gesture or not
    Java_PaintingContext_consumeGesture(env, local_ref.Get(), idx, gesture_id,
                                        j_map.jni_object());
  });
}

PaintingContextAndroid::PaintingContextAndroid(JNIEnv* env, jobject impl,
                                               jobject text_layout,
                                               jlong textra,
                                               jint thread_strategy,
                                               bool enable_context_free)
    : impl_(std::make_shared<base::android::ScopedWeakGlobalJavaRef<jobject>>(
          env, impl)),
      thread_strategy_(thread_strategy),
      enable_context_free_(enable_context_free) {
  platform_ref_ = std::make_shared<PaintingContextAndroidRef>(env, impl);
  // layout in element
  if (textra != 0) {
    text_layout_impl_ =
        std::make_unique<TextLayoutTextra>(static_cast<intptr_t>(textra));
  } else if (text_layout != nullptr) {
    text_layout_impl_ = std::make_unique<TextLayoutAndroid>(env, text_layout);
  }
}

void PaintingContextAndroid::SetUIOperationQueue(
    const std::shared_ptr<shell::UIOperationQueueInterface>& queue) {
  queue_ = std::static_pointer_cast<shell::DynamicUIOperationQueue>(queue);
}

void PaintingContextAndroid::UpdateTextBundle(int id, intptr_t bundle) {
  if (!queue_) {
    return;
  }

  Enqueue([impl = impl_, id, bundle]() {
    JNIEnv* env = base::android::AttachCurrentThread();
    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }

    Java_PaintingContext_updateTextBundle(env, local_ref.Get(), id,
                                          static_cast<jlong>(bundle));
  });
}

void PaintingContextAndroid::DestroyTextBundle(int id) {
  if (!queue_) {
    return;
  }

  Enqueue([impl = impl_, id]() {
    JNIEnv* env = base::android::AttachCurrentThread();
    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }

    Java_PaintingContext_destroyTextBundle(env, local_ref.Get(), id);
  });
}

void PaintingContextAndroid::InvokeNativeRunnable(
    const base::android::ScopedGlobalJavaRef<jobject>& runnable, JNIEnv* env) {
  static const base::android::ScopedGlobalJavaRef<jclass> kRunnableClassRef =
      base::android::GetGlobalClass(env, "java/lang/Runnable");
  static jmethodID kMethodRunID = nullptr;
  if (!kMethodRunID) {
    kMethodRunID = base::android::GetMethod(
        env, kRunnableClassRef.Get(), lynx::base::android::INSTANCE_METHOD,
        "run", "()V");
  }
  env->CallVoidMethod(runnable.Get(), kMethodRunID);
  lynx::base::android::CheckException(env);
}

void PaintingContextAndroid::CreatePaintingNode(
    int id, const std::string& tag,
    const fml::RefPtr<PropBundle>& painting_data, bool flatten,
    bool create_node_async, uint32_t node_index) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, PAINTING_CONTEXT_ANDROID_CREAT_NODE);
  if (!config_.enable_native_schedule_create_view_async) {
    JNIEnv* env = base::android::AttachCurrentThread();
    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl_);
    if (local_ref.IsNull()) {
      return;
    }
    PropBundleAndroid* pda =
        static_cast<PropBundleAndroid*>(painting_data.get());
    const auto tag_ref = base::android::JNIConvertHelper::ConvertToJNIStringUTF(
        env, tag.c_str());
    TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_ENQUEUE_CREATE_VIEW);
    // we now split props into initialProps & initialStyles.
    // if using mapBuffer, css styles parts in stored in initialStyles,
    // otherwise initialStyles is null and css styles info & attribute info is
    // stored in initialProps.
    // TODO(@nihao.royal): after attribute is converted into integer format, we
    // can merge initialStyles and initialProps.
    base::android::ScopedGlobalJavaRef<jobject> task_ref =
        Java_PaintingContext_createNode(
            env, local_ref.Get(), id, tag_ref.Get(), pda->jni_object(),
            pda->GetStyleMapBuffer().Get(), flatten, node_index);
    if (lynx::base::android::HasJNIException()) {
      base::ErrorStorage::GetInstance().AddCustomInfoToError(
          {{"node_index", std::to_string(node_index)}});
    }
    Enqueue([this, task_ref = std::move(task_ref)]() {
      TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_CREATE_PAINTING_NODE);
      if (task_ref.IsNull()) {
        return;
      }
      JNIEnv* env = base::android::AttachCurrentThread();
      InvokeNativeRunnable(task_ref, env);
    });
    return;
  }

  // Sync create
  if (!create_node_async) {
    Enqueue(
        [impl = impl_, id, tag, painting_data, flatten, node_index]() mutable {
          JNIEnv* env = base::android::AttachCurrentThread();
          base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
          if (local_ref.IsNull()) {
            return;
          }
          PropBundleAndroid* pda =
              static_cast<PropBundleAndroid*>(painting_data.get());
          const auto tag_ref =
              base::android::JNIConvertHelper::ConvertToJNIStringUTF(
                  env, tag.c_str());
          Java_PaintingContext_createPaintingNodeSync(
              env, local_ref.Get(), id, tag_ref.Get(), pda->jni_object(),
              pda->GetStyleMapBuffer().Get(), flatten, node_index);
          if (lynx::base::android::HasJNIException()) {
            base::ErrorStorage::GetInstance().AddCustomInfoToError(
                {{"node_index", std::to_string(node_index)}});
          }
        });
    return;
  }

  // Async Create
  auto task = create_view_scheduler_.Schedule(
      [impl = impl_, id, tag, painting_data, flatten,
       node_index]() -> base::android::ScopedGlobalJavaRef<jobject> {
        base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
        if (local_ref.IsNull()) {
          return {};
        }
        JNIEnv* env = base::android::AttachCurrentThread();
        PropBundleAndroid* pda =
            static_cast<PropBundleAndroid*>(painting_data.get());
        const auto tag_ref =
            base::android::JNIConvertHelper::ConvertToJNIStringUTF(env,
                                                                   tag.c_str());
        auto runnable = base::android::ScopedGlobalJavaRef<jobject>(
            env, Java_PaintingContext_createPaintingNodeAsync(
                     env, local_ref.Get(), id, tag_ref.Get(), pda->jni_object(),
                     pda->GetStyleMapBuffer().Get(), flatten, node_index)
                     .Get());
        if (lynx::base::android::HasJNIException()) {
          base::ErrorStorage::GetInstance().AddCustomInfoToError(
              {{"node_index", std::to_string(node_index)}});
        }
        return runnable;
      },
      enable_context_free_);
  Enqueue([this, task = std::move(task)]() {
    JNIEnv* env = base::android::AttachCurrentThread();
    auto runnable = create_view_scheduler_.Consume(task);
    if (runnable && !runnable->IsNull()) {
      InvokeNativeRunnable(*runnable, env);
    }
  });
}

void PaintingContextAndroid::SetContextHasAttached() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY,
              PAINTING_CONTEXT_ANDROID_SET_CONTEXT_ATTACHED);
  if (enable_context_free_) {
    enable_context_free_ = false;
    create_view_scheduler_.DispatchDeferred();
  }
}

void PaintingContextAndroid::UpdateLayout(
    int id, float x, float y, float width, float height, const float* paddings,
    const float* margins, const float* borders, const float* bounds,
    const float* sticky, float max_height, uint32_t node_index,
    bool display_none) {
  patching_ids_.emplace_back(id);
  patching_node_index_.emplace_back(node_index);
  if (bounds != nullptr) {
    patching_bounds_.emplace_back(
        std::array<float, 4>{bounds[0], bounds[1], bounds[2], bounds[3]});
  }
  if (sticky != nullptr) {
    patching_stickies_.emplace_back(std::array<float, 10>{
        sticky[0], sticky[1], sticky[2], sticky[3], sticky[4], sticky[5],
        sticky[6], sticky[7], sticky[8], sticky[9]});
  }
  patching_ints_.emplace_back(
      std::array<int, static_cast<size_t>(IntValueIndex::SIZE)>{
          static_cast<int>(round(x)),
          static_cast<int>(round(y)),
          static_cast<int>(round(width)),
          static_cast<int>(round(height)),
          static_cast<int>(paddings[0]),
          static_cast<int>(paddings[1]),
          static_cast<int>(paddings[2]),
          static_cast<int>(paddings[3]),
          static_cast<int>(margins[0]),
          static_cast<int>(margins[1]),
          static_cast<int>(margins[2]),
          static_cast<int>(margins[3]),
          static_cast<int>(borders[0]),
          static_cast<int>(borders[1]),
          static_cast<int>(borders[2]),
          static_cast<int>(borders[3]),
          bounds != nullptr,
          sticky != nullptr,
          static_cast<int>(max_height),
          static_cast<int>(display_none)});
}

void PaintingContextAndroid::RecordInitialLynxUITreeForReplay(
    std::vector<InitialLynxUITreeNodeForReplay> nodes) {
  Enqueue([impl = impl_, nodes = std::move(nodes)]() {
    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }
    JNIEnv* env = base::android::AttachCurrentThread();
    const size_t size = nodes.size();
    if (size > static_cast<size_t>(std::numeric_limits<jsize>::max()) ||
        size > static_cast<size_t>(std::numeric_limits<jsize>::max()) /
                   kInitialTreeLayoutStride) {
      return;
    }
    const jsize java_size = static_cast<jsize>(size);
    const size_t layout_size = size * kInitialTreeLayoutStride;
    const jsize java_layout_size = static_cast<jsize>(layout_size);

    std::vector<jint> signs(size);
    std::vector<jint> parent_signs(size);
    std::vector<jint> child_indexes(size);
    std::vector<jboolean> has_bounds(size);
    std::vector<jboolean> has_sticky(size);
    std::vector<jfloat> layouts(layout_size);

    auto put_quad = [](std::vector<jfloat>& values, size_t offset,
                       const std::array<float, 4>& quad) {
      values[offset] = quad[0];
      values[offset + 1] = quad[1];
      values[offset + 2] = quad[2];
      values[offset + 3] = quad[3];
    };

    base::android::ScopedLocalJavaRef<jclass> string_class(
        env, env->FindClass("java/lang/String"));
    base::android::ScopedLocalJavaRef<jclass> object_class(
        env, env->FindClass("java/lang/Object"));
    base::android::ScopedLocalJavaRef<jobjectArray> tag_names(
        env, env->NewObjectArray(java_size, string_class.Get(), nullptr));
    base::android::ScopedLocalJavaRef<jobjectArray> bundles(
        env, env->NewObjectArray(java_size, object_class.Get(), nullptr));
    base::android::ScopedLocalJavaRef<jobjectArray> styles(
        env, env->NewObjectArray(java_size, object_class.Get(), nullptr));

    for (size_t index = 0; index < size; ++index) {
      const auto& node = nodes[index];
      const jsize java_index = static_cast<jsize>(index);
      signs[index] = node.id;
      parent_signs[index] = node.has_parent ? node.parent : -1;
      child_indexes[index] = node.has_parent ? node.index : -1;
      has_bounds[index] = static_cast<jboolean>(node.has_bounds);
      has_sticky[index] = static_cast<jboolean>(node.has_sticky);

      const size_t layout_offset = index * kInitialTreeLayoutStride;
      layouts[layout_offset + kInitialTreeXIndex] = node.x;
      layouts[layout_offset + kInitialTreeYIndex] = node.y;
      layouts[layout_offset + kInitialTreeWidthIndex] = node.width;
      layouts[layout_offset + kInitialTreeHeightIndex] = node.height;
      put_quad(layouts, layout_offset + kInitialTreePaddingIndex,
               node.paddings);
      put_quad(layouts, layout_offset + kInitialTreeMarginIndex, node.margins);
      put_quad(layouts, layout_offset + kInitialTreeBorderIndex, node.borders);
      put_quad(layouts, layout_offset + kInitialTreeBoundsIndex, node.bounds);
      put_quad(layouts, layout_offset + kInitialTreeStickyIndex, node.sticky);
      layouts[layout_offset + kInitialTreeMaxHeightIndex] = node.max_height;

      auto tag_ref = base::android::JNIConvertHelper::ConvertToJNIStringUTF(
          env, node.tag.c_str());
      env->SetObjectArrayElement(tag_names.Get(), java_index, tag_ref.Get());

      PropBundleAndroid* pda =
          static_cast<PropBundleAndroid*>(node.painting_data.get());
      if (pda != nullptr) {
        env->SetObjectArrayElement(bundles.Get(), java_index,
                                   pda->jni_object());
        auto styles_ref = pda->GetStyleMapBuffer();
        env->SetObjectArrayElement(styles.Get(), java_index, styles_ref.Get());
      }
    }

    base::android::ScopedLocalJavaRef<jintArray> signs_ref(
        env, env->NewIntArray(java_size));
    base::android::ScopedLocalJavaRef<jintArray> parent_signs_ref(
        env, env->NewIntArray(java_size));
    base::android::ScopedLocalJavaRef<jintArray> child_indexes_ref(
        env, env->NewIntArray(java_size));

    base::android::ScopedLocalJavaRef<jbooleanArray> has_bounds_ref(
        env, env->NewBooleanArray(java_size));
    base::android::ScopedLocalJavaRef<jbooleanArray> has_sticky_ref(
        env, env->NewBooleanArray(java_size));

    base::android::ScopedLocalJavaRef<jfloatArray> layouts_ref(
        env, env->NewFloatArray(java_layout_size));
    if (java_size > 0) {
      env->SetIntArrayRegion(signs_ref.Get(), 0, java_size, signs.data());
      env->SetIntArrayRegion(parent_signs_ref.Get(), 0, java_size,
                             parent_signs.data());
      env->SetIntArrayRegion(child_indexes_ref.Get(), 0, java_size,
                             child_indexes.data());
      env->SetBooleanArrayRegion(has_bounds_ref.Get(), 0, java_size,
                                 has_bounds.data());
      env->SetBooleanArrayRegion(has_sticky_ref.Get(), 0, java_size,
                                 has_sticky.data());
      env->SetFloatArrayRegion(layouts_ref.Get(), 0, java_layout_size,
                               layouts.data());
    }

    Java_PaintingContext_recordInitialTreeForReplay(
        env, local_ref.Get(), signs_ref.Get(), tag_names.Get(), bundles.Get(),
        styles.Get(), parent_signs_ref.Get(), child_indexes_ref.Get(),
        layouts_ref.Get(), has_bounds_ref.Get(), has_sticky_ref.Get());
  });
}

void PaintingContextAndroid::UpdatePaintingNode(
    int id, bool tend_to_flatten,
    const fml::RefPtr<PropBundle>& painting_data) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, CATALYZER_UPDATE_PAINTING_NODE);
  Enqueue([impl = impl_, id, tend_to_flatten, painting_data]() {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_UPDATE_PAINTING_NODE);

    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }

    PropBundleAndroid* pda =
        static_cast<PropBundleAndroid*>(painting_data.get());
    JNIEnv* env = base::android::AttachCurrentThread();
    // we now split props into attributes & styles.
    // if using mapBuffer, css styles parts in stored in styles, otherwise
    // styles is null and css styles info & attribute info is stored in
    // attributes.
    // TODO(@nihao.royal): after attribute is converted into integer format, we
    // can merge attributes and styles.
    Java_PaintingContext_updateProps(env, local_ref.Get(), id, tend_to_flatten,
                                     pda->jni_object(),
                                     pda->GetStyleMapBuffer().Get());
  });
}

void PaintingContextAndroid::SetFrameAppBundle(
    int sign, const std::shared_ptr<LynxTemplateBundle>& bundle) {
  Enqueue([impl = impl_, sign, bundle]() mutable {
    JNIEnv* env = base::android::AttachCurrentThread();
    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }
    // TODO(zhoupeng.z): adopt shared_ptr directly to avoid copy
    auto bundle_ref = ConstructJTemplateBundleFromNative(*bundle);
    Java_PaintingContext_setFrameAppBundle(env, local_ref.Get(), sign,
                                           bundle_ref.Get());
  });
}

void PaintingContextAndroid::UpdatePlatformExtraBundle(
    int32_t id, PlatformExtraBundle* bundle) {
  if (!bundle) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedGlobalJavaRef<jobject> java_bundle_ref(
      env, static_cast<PlatformExtraBundleAndroid*>(bundle)
               ->GetPlatformBundle()
               .Get());
  Enqueue([impl = impl_, id, java_bundle_ref = std::move(java_bundle_ref)]() {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_UPDATE_EXTRA_BUNDLE);

    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }

    JNIEnv* env = base::android::AttachCurrentThread();
    Java_PaintingContext_updateExtraData(env, local_ref.Get(), id,
                                         java_bundle_ref.Get());
  });
}

void PaintingContextAndroid::Flush() {
  if (GetEnableVsyncAlignedFlush()) {
    return;
  }
  FlushImmediately();
}

void PaintingContextAndroid::FlushImmediately() {
  BeforeFlush();
  queue_->Flush();
}

void PaintingContextAndroid::HandleValidate(int tag) {
  Enqueue([impl = impl_, tag]() {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_UPDATE_EXTRA_BUNDLE);

    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }

    JNIEnv* env = base::android::AttachCurrentThread();
    Java_PaintingContext_validate(env, local_ref.Get(), tag);
  });
}

void PaintingContextAndroid::FinishLayoutOperation(
    const std::shared_ptr<PipelineOptions>& options) {
  Enqueue([impl = impl_, options = options]() {
    TRACE_EVENT(LYNX_TRACE_CATEGORY,
                UI_OPERATION_QUEUE_FINISH_LAYOUT_OPERATION);

    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }
    JNIEnv* env = base::android::AttachCurrentThread();
    Java_PaintingContext_FinishLayoutOperation(
        env, local_ref.Get(), options->list_comp_id_, options->operation_id,
        options->is_first_screen);
  });

  Enqueue([weak_queue = std::weak_ptr<shell::DynamicUIOperationQueue>(queue_),
           native_update_data_order = options->native_update_data_order_]() {
    if (auto queue = weak_queue.lock()) {
      if (native_update_data_order == queue->GetNativeUpdateDataOrder()) {
        queue->UpdateStatus(shell::UIOperationStatus::ALL_FINISH);
      }
    }
  });

  if (options->native_update_data_order_ ==
      queue_->GetNativeUpdateDataOrder()) {
    queue_->UpdateStatus(shell::UIOperationStatus::LAYOUT_FINISH);
  }
  if (GetEnableVsyncAlignedFlush()) {
    RequestPlatformLayout();
  }
}

void PaintingContextAndroid::RequestPlatformLayout() {
  base::android::ScopedLocalJavaRef<jobject> local_ref(*impl_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PaintingContext_requestLayout(env, local_ref.Get());
}

void PaintingContextAndroid::FinishTasmOperation(
    const std::shared_ptr<PipelineOptions>& options) {
  {
    if (config_.enable_native_schedule_create_view_async) {
      Enqueue([this]() mutable {
        TRACE_EVENT(LYNX_TRACE_CATEGORY,
                    PAINTING_CONTEXT_ANDROID_RESET_PAINTING_NODE_CONTAINER);
        create_view_scheduler_.ResetBatch();
      });
    }
  }
  Enqueue([impl = impl_, options]() {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, UI_OPERATION_QUEUE_FINISH_TASM_OPERATION);

    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }

    JNIEnv* env = base::android::AttachCurrentThread();

    Java_PaintingContext_finishTasmOperation(env, local_ref.Get(),
                                             options->operation_id);
  });
  if (options->native_update_data_order_ ==
      queue_->GetNativeUpdateDataOrder()) {
    queue_->UpdateStatus(shell::UIOperationStatus::TASM_FINISH);
  }
}

std::vector<float> PaintingContextAndroid::getBoundingClientOrigin(int id) {
  std::vector<float> res;
  base::android::ScopedLocalJavaRef<jobject> local_ref(*impl_);
  if (local_ref.IsNull()) {
    return res;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jfloatArray> result =
      Java_PaintingContext_getBoundingClientOrigin(env, local_ref.Get(), id);
  jsize size = env->GetArrayLength(result.Get());
  jfloat* arr = env->GetFloatArrayElements(result.Get(), nullptr);
  for (auto i = 0; i < size; i++) {
    res.push_back(arr[i]);
  }
  // `arr` is read-only here; avoid copying it back to the Java heap.
  env->ReleaseFloatArrayElements(result.Get(), arr, JNI_ABORT);
  return res;
}

std::vector<float> PaintingContextAndroid::getWindowSize(int id) {
  std::vector<float> res;

  base::android::ScopedLocalJavaRef<jobject> local_ref(*impl_);
  if (local_ref.IsNull()) {
    return res;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jfloatArray> result =
      Java_PaintingContext_getWindowSize(env, local_ref.Get(), id);
  jsize size = env->GetArrayLength(result.Get());
  jfloat* arr = env->GetFloatArrayElements(result.Get(), nullptr);
  for (auto i = 0; i < size; i++) {
    res.push_back(arr[i]);
  }
  env->ReleaseFloatArrayElements(result.Get(), arr, 0);
  return res;
}

std::vector<float> PaintingContextAndroid::GetRectToWindow(int id) {
  std::vector<float> res;

  base::android::ScopedLocalJavaRef<jobject> local_ref(*impl_);
  if (local_ref.IsNull()) {
    return res;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jfloatArray> result =
      Java_PaintingContext_getRectToWindow(env, local_ref.Get(), id);
  jsize size = env->GetArrayLength(result.Get());
  jfloat* arr = env->GetFloatArrayElements(result.Get(), nullptr);
  for (auto i = 0; i < size; i++) {
    res.push_back(arr[i]);
  }
  env->ReleaseFloatArrayElements(result.Get(), arr, 0);
  return res;
}

std::vector<float> PaintingContextAndroid::GetRectToLynxView(int64_t id) {
  std::vector<float> res;

  base::android::ScopedLocalJavaRef<jobject> local_ref(*impl_);
  if (local_ref.IsNull()) {
    return res;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jfloatArray> result =
      Java_PaintingContext_getRectToLynxView(env, local_ref.Get(), id);
  jsize size = env->GetArrayLength(result.Get());
  jfloat* arr = env->GetFloatArrayElements(result.Get(), nullptr);
  for (auto i = 0; i < size; i++) {
    res.push_back(arr[i]);
  }
  env->ReleaseFloatArrayElements(result.Get(), arr, 0);
  return res;
}

void PaintingContextAndroid::getAbsolutePosition(int id, float* position) {
  if (position == nullptr) {
    return;
  }
  position[0] = 0.f;
  position[1] = 0.f;
  base::android::ScopedLocalJavaRef<jobject> local_ref(*impl_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jfloatArray> result =
      Java_PaintingContext_getRectToLynxView(env, local_ref.Get(), id);
  if (result.IsNull()) {
    return;
  }
  jsize size = env->GetArrayLength(result.Get());
  jfloat* arr = env->GetFloatArrayElements(result.Get(), nullptr);
  if (arr == nullptr) {
    return;
  }
  for (auto i = 0; i < size && i < 2; i++) {
    position[i] = arr[i];
  }
  env->ReleaseFloatArrayElements(result.Get(), arr, JNI_ABORT);
}

void PaintingContextAndroid::GetRectToScreen(int id, float* rect) {
  if (rect == nullptr) {
    return;
  }
  rect[0] = 0.f;
  rect[1] = 0.f;
  rect[2] = -1.f;
  rect[3] = -1.f;
  base::android::ScopedLocalJavaRef<jobject> local_ref(*impl_);
  if (local_ref.IsNull()) {
    return;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jfloatArray> result =
      Java_PaintingContext_getRectToScreen(env, local_ref.Get(), id);
  if (result.IsNull()) {
    return;
  }
  jsize size = env->GetArrayLength(result.Get());
  jfloat* arr = env->GetFloatArrayElements(result.Get(), nullptr);
  if (arr == nullptr) {
    return;
  }
  for (auto i = 0; i < size && i < 4; i++) {
    rect[i] = arr[i];
  }
  env->ReleaseFloatArrayElements(result.Get(), arr, JNI_ABORT);
}

std::vector<float> PaintingContextAndroid::ScrollBy(int64_t id, float width,
                                                    float height) {
  std::vector<float> res;

  base::android::ScopedLocalJavaRef<jobject> local_ref(*impl_);
  if (local_ref.IsNull()) {
    return res;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jfloatArray> result =
      Java_PaintingContext_scrollBy(env, local_ref.Get(), id, width, height);
  jsize size = env->GetArrayLength(result.Get());
  jfloat* arr = env->GetFloatArrayElements(result.Get(), nullptr);
  for (auto i = 0; i < size; i++) {
    res.push_back(arr[i]);
  }
  env->ReleaseFloatArrayElements(result.Get(), arr, 0);
  return res;
}

int32_t PaintingContextAndroid::GetTagInfo(const std::string& tag_name) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(*impl_);
  if (local_ref.IsNull()) {
    return false;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jstring> tag_ref =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, tag_name);
  return Java_PaintingContext_getTagInfo(env, local_ref.Get(), tag_ref.Get());
}

bool PaintingContextAndroid::IsFlatten(base::MoveOnlyClosure<bool, bool> func) {
  if (func != nullptr) {
    return func(false);
  }
  return false;
}

shell::UIOperation PaintingContextAndroid::CreateInvokeUIMethodOperation(
    int64_t id, std::string method, lepus::Value lepus_params,
    std::function<void(int32_t code, const pub::Value& data)> callback) {
  auto impl = impl_;
  const auto context = reinterpret_cast<jlong>(this);
  const auto callback_id = AddInvokeUIMethodCallback(std::move(callback));
  lepus_params = lepus_params.ToLepusValue();
  return
      [this, impl, id, method = std::move(method),
       lepus_params = std::move(lepus_params), context, callback_id]() mutable {
        base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
        if (local_ref.IsNull()) {
          RemoveInvokeUIMethodCallback(callback_id);
          return;
        }

        JNIEnv* env = base::android::AttachCurrentThread();
        const auto& j_method =
            base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, method);
        auto j_map =
            tasm::android::ValueConverterAndroid::ConvertLepusToJavaOnlyMap(
                lepus_params);
        Java_PaintingContext_invoke(env, local_ref.Get(), id, j_method.Get(),
                                    j_map.jni_object(), context, callback_id);
      };
}

void PaintingContextAndroid::Invoke(
    int64_t id, const std::string& method, const pub::Value& params,
    const std::function<void(int32_t code, const pub::Value& data)>& callback) {
  auto operation = CreateInvokeUIMethodOperation(
      id, method, pub::ValueUtils::ConvertValueToLepusValue(params), callback);
  operation();
}

void PaintingContextAndroid::EnqueueInvoke(
    int64_t id, const std::string& method, const pub::Value& params,
    const std::function<void(int32_t code, const pub::Value& data)>& callback) {
  Enqueue(CreateInvokeUIMethodOperation(
      id, method, pub::ValueUtils::ConvertValueToLepusValue(params), callback));
}

void PaintingContextAndroid::InvokeUIMethodCallback(int32_t id, int32_t code,
                                                    const lepus::Value params) {
  auto callback = TakeInvokeUIMethodCallback(id);
  if (!callback) {
    return;
  }
  callback(code, PubLepusValue(params));
}

int32_t PaintingContextAndroid::AddInvokeUIMethodCallback(
    std::function<void(int32_t code, const pub::Value& data)> callback) {
  std::lock_guard<std::mutex> lock(invoke_callback_mutex_);
  const auto callback_id = ++invoke_callback_id_;
  invoke_callback_maps_[callback_id] = std::move(callback);
  return callback_id;
}

void PaintingContextAndroid::RemoveInvokeUIMethodCallback(int32_t callback_id) {
  std::lock_guard<std::mutex> lock(invoke_callback_mutex_);
  invoke_callback_maps_.erase(callback_id);
}

std::function<void(int32_t code, const pub::Value& data)>
PaintingContextAndroid::TakeInvokeUIMethodCallback(int32_t callback_id) {
  std::lock_guard<std::mutex> lock(invoke_callback_mutex_);
  auto iter = invoke_callback_maps_.find(callback_id);
  if (iter == invoke_callback_maps_.end()) {
    return {};
  }
  auto callback = std::move(iter->second);
  invoke_callback_maps_.erase(iter);
  return callback;
}

void PaintingContextAndroid::UpdateLayoutPatching() {
  if (!patching_ids_.empty()) {
    Enqueue([impl = impl_, patching_ids = std::move(patching_ids_),
             patching_ints = std::move(patching_ints_),
             patching_bounds = std::move(patching_bounds_),
             patching_stickies = std::move(patching_stickies_),
             patching_node_index = std::move(patching_node_index_)]() {
      TRACE_EVENT(LYNX_TRACE_CATEGORY,
                  UI_OPERATION_QUEUE_UPDATE_LAYOUT_PATCHING);

      base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
      if (local_ref.IsNull()) {
        return;
      }

      JNIEnv* env = base::android::AttachCurrentThread();
      size_t patching_count = patching_ids.size();
      base::android::ScopedLocalJavaRef<jintArray> j_ids(
          env, env->NewIntArray(patching_count));
      env->SetIntArrayRegion(j_ids.Get(), 0, patching_count, &patching_ids[0]);
      base::android::ScopedLocalJavaRef<jintArray> j_node_index(
          env, env->NewIntArray(patching_count));
      env->SetIntArrayRegion(j_node_index.Get(), 0, patching_count,
                             &patching_node_index[0]);

      // rect, paddings, margins, bounds, sticky, max_height
      base::android::ScopedLocalJavaRef<jintArray> j_ints(
          env, env->NewIntArray(static_cast<int>(IntValueIndex::SIZE) *
                                patching_count));
      env->SetIntArrayRegion(
          j_ints.Get(), 0,
          static_cast<int>(IntValueIndex::SIZE) * patching_count,
          &patching_ints[0][0]);

      jfloatArray jni_bounds = nullptr, jni_stickies = nullptr;
      base::android::ScopedLocalJavaRef<jfloatArray> j_bounds(
          env, env->NewFloatArray(4 * patching_bounds.size()));
      if (!patching_bounds.empty()) {
        env->SetFloatArrayRegion(j_bounds.Get(), 0, 4 * patching_bounds.size(),
                                 &patching_bounds[0][0]);
        jni_bounds = j_bounds.Get();
      }
      base::android::ScopedLocalJavaRef<jfloatArray> j_stickies(
          env, env->NewFloatArray(10 * patching_stickies.size()));
      if (!patching_stickies.empty()) {
        env->SetFloatArrayRegion(j_stickies.Get(), 0,
                                 10 * patching_stickies.size(),
                                 &patching_stickies[0][0]);
        jni_stickies = j_stickies.Get();
      }

      Java_PaintingContext_UpdateLayoutPatching(
          env, local_ref.Get(), j_ids.Get(), j_ints.Get(), jni_bounds,
          jni_stickies, j_node_index.Get());
    });
  }
}

// TODO(huzhanbo.luc): remove this later
void PaintingContextAndroid::OnFirstMeaningfulLayout() {}

void PaintingContextAndroid::Enqueue(shell::UIOperation op) {
  queue_->EnqueueUIOperation(std::move(op));
}

void PaintingContextAndroid::EnqueueHighPriorityUIOperation(
    shell::UIOperation op) {
  queue_->EnqueueHighPriorityUIOperation(std::move(op));
}

void PaintingContextAndroid::BeforeFlush() {
  if (enable_context_free_) {
    return;
  }
  // Pop all scheduled AsyncCreateUI tasks and initialize iterable container
  {
    EnqueueHighPriorityUIOperation([impl = impl_] {
      base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
      if (local_ref.IsNull()) {
        return;
      }
      JNIEnv* env = base::android::AttachCurrentThread();
      Java_PaintingContext_rebuildViewTree(env, local_ref.Get());
    });

    if (config_.enable_native_schedule_create_view_async) {
      if (auto batch = create_view_scheduler_.TakeBatch()) {
        EnqueueHighPriorityUIOperation([this,
                                        batch = std::move(batch)]() mutable {
          TRACE_EVENT(LYNX_TRACE_CATEGORY,
                      PAINTING_CONTEXT_ANDROID_REINIT_PAINTING_NODE_CONTAINER);
          create_view_scheduler_.ActivateBatch(std::move(batch));
        });
      }
    }
  }
}

std::unique_ptr<pub::Value> PaintingContextAndroid::GetTextInfo(
    const std::string& content, const pub::Value& info) {
  return TextUtilsAndroidHelper::GetTextInfo(content, info);
}

void PaintingContextAndroid::StopExposure(const pub::Value& options) {
  auto lepus_options = pub::ValueUtils::ConvertValueToLepusValue(options);

  Enqueue([impl = impl_, options = std::move(lepus_options)]() {
    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }

    JNIEnv* env = base::android::AttachCurrentThread();

    auto java_options =
        tasm::android::ValueConverterAndroid::ConvertLepusToJavaOnlyMap(
            options);
    if (options.IsEmpty()) {
      java_options.PushBoolean("sendEvent", true);
    }
    Java_PaintingContext_stopExposure(env, local_ref.Get(),
                                      java_options.jni_object());
  });
}

void PaintingContextAndroid::ResumeExposure() {
  Enqueue([impl = impl_]() {
    base::android::ScopedLocalJavaRef<jobject> local_ref(*impl);
    if (local_ref.IsNull()) {
      return;
    }

    JNIEnv* env = base::android::AttachCurrentThread();
    Java_PaintingContext_resumeExposure(env, local_ref.Get());
  });
}

}  // namespace tasm
}  // namespace lynx
