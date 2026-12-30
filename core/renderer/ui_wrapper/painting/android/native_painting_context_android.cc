// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/android/native_painting_context_android.h"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/include/fml/memory/ref_ptr.h"
#include "base/include/fml/synchronization/waitable_event.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/ui_wrapper/common/android/platform_extra_bundle_android.h"
#include "core/renderer/ui_wrapper/layout/android/text_layout_android.h"
#include "core/renderer/ui_wrapper/layout/textra/text_layout_textra.h"
#include "core/renderer/ui_wrapper/painting/android/native_painting_context_platform_android_ref.h"
#include "core/renderer/ui_wrapper/painting/android/platform_renderer_android.h"
#include "core/renderer/ui_wrapper/painting/android/platform_renderer_context.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"
#include "core/renderer/utils/android/text_utils_android.h"
#include "core/shell/lynx_shell.h"
#include "core/value_wrapper/value_wrapper_utils.h"
#include "gfx/public/display_list.h"
#include "platform/android/lynx_android/src/main/jni/gen/NativePaintingContext_jni.h"
#include "platform/android/lynx_android/src/main/jni/gen/NativePaintingContext_register_jni.h"

// TODO: implement necessary functions for native ui renderer.
jlong CreatePaintingContext(JNIEnv *env, jobject jcaller, jobject jThis,
                            jlong platformRendererContextPtr,
                            jobject textLayout, jlong textra) {
  // This native object will be managed by NativePaintingContextAndroid with
  // unique_ptr.
  return reinterpret_cast<jlong>(new lynx::tasm::NativePaintingCtxAndroid(
      env, textLayout, textra,
      reinterpret_cast<lynx::tasm::PlatformRendererContext *>(
          platformRendererContextPtr)));
}

void SetLynxEngineActorForPlatformContextRef(JNIEnv *env, jobject /*jcaller*/,
                                             jlong nativePtr, jlong ptr) {
  // Get the NativePaintingCtxAndroid instance from the native pointer
  if (nativePtr == 0 || ptr == 0) {
    return;
  }

  lynx::tasm::NativePaintingCtxAndroid *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);

  auto *shell = reinterpret_cast<lynx::shell::LynxShell *>(ptr);
  if (shell == nullptr) {
    return;
  }
  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref == nullptr) {
    return;
  }
  platform_ref->SetLynxEngineActorForPlatformContextRef(
      shell->GetEngineActor());
}

jint DispatchPlatformInputEvent(JNIEnv *env, jobject /*jcaller*/,
                                jlong nativePtr, jintArray iEventData,
                                jfloatArray fEventData, jlong eventTime) {
  // Get the NativePaintingCtxAndroid instance from the native pointer
  if (nativePtr == 0 || iEventData == nullptr || fEventData == nullptr) {
    return lynx::tasm::kEventBehaviorEventThrough;
  }

  lynx::tasm::NativePaintingCtxAndroid *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);

  jsize i_event_data_size = env->GetArrayLength(iEventData);
  if (i_event_data_size < 4) {
    return lynx::tasm::kEventBehaviorEventThrough;
  }
  jint *i_event_data = env->GetIntArrayElements(iEventData, JNI_FALSE);
  if (i_event_data == nullptr) {
    return lynx::tasm::kEventBehaviorEventThrough;
  }
  if (i_event_data[3] < 0 ||
      i_event_data[3] > env->GetArrayLength(fEventData) / 3) {
    env->ReleaseIntArrayElements(iEventData, i_event_data, 0);
    return lynx::tasm::kEventBehaviorEventThrough;
  }
  jfloat *f_event_data = env->GetFloatArrayElements(fEventData, JNI_FALSE);
  if (f_event_data == nullptr) {
    env->ReleaseIntArrayElements(iEventData, i_event_data, 0);
    return lynx::tasm::kEventBehaviorEventThrough;
  }
  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref == nullptr) {
    env->ReleaseIntArrayElements(iEventData, i_event_data, 0);
    env->ReleaseFloatArrayElements(fEventData, f_event_data, 0);
    return lynx::tasm::kEventBehaviorEventThrough;
  }

  int32_t event_target_root_id = kRootId;
  if (i_event_data_size > 4) {
    event_target_root_id = i_event_data[4];
  }
  platform_ref->DispatchPlatformInputEvent(i_event_data, f_event_data,
                                           event_target_root_id, eventTime);
  jint result = lynx::tasm::kEventBehaviorEventThrough;
  if ((platform_ref->GetCachedPlatformEventBehavior() &
       lynx::tasm::kEventBehaviorRawInputExclusive) ||
      platform_ref->GetEventTargetHelper()->GetEventRootTree(
          event_target_root_id)) {
    result = platform_ref->GetCachedPlatformEventBehavior();
  }
  env->ReleaseIntArrayElements(iEventData, i_event_data, 0);
  env->ReleaseFloatArrayElements(fEventData, f_event_data, 0);
  return result;
}

jint HitTestAndCachePlatformEventBehavior(JNIEnv *env, jobject /*jcaller*/,
                                          jlong nativePtr, jint rootSign,
                                          jfloat pointX, jfloat pointY) {
  if (nativePtr == 0) {
    return lynx::tasm::kEventBehaviorNone;
  }
  auto *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);
  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref == nullptr) {
    return lynx::tasm::kEventBehaviorNone;
  }
  return platform_ref->HitTestAndCachePlatformEventBehavior(rootSign, pointX,
                                                            pointY);
}

void DispatchPlatformLongPress(JNIEnv *env, jobject /*jcaller*/,
                               jlong nativePtr) {
  if (nativePtr == 0) {
    return;
  }

  lynx::tasm::NativePaintingCtxAndroid *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);

  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref == nullptr) {
    return;
  }
  platform_ref->DispatchPlatformLongPress();
}

void DispatchPlatformTap(JNIEnv *env, jobject /*jcaller*/, jlong nativePtr) {
  if (nativePtr == 0) {
    return;
  }

  lynx::tasm::NativePaintingCtxAndroid *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);

  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref == nullptr) {
    return;
  }
  platform_ref->DispatchPlatformTap();
}

void SetIntersectionObserverHostAttached(JNIEnv *, jobject, jlong native_ptr,
                                         jboolean attached) {
  auto *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(native_ptr);
  auto ref = std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
      context->GetPlatformRef());
  if (ref) {
    ref->SetIntersectionObserverHostAttached(attached == JNI_TRUE);
  }
}

void SetPlatformEventRootActive(JNIEnv *env, jobject /*jcaller*/,
                                jlong nativePtr, jint rootSign,
                                jboolean active) {
  if (nativePtr == 0) {
    return;
  }
  auto *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);
  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref) {
    platform_ref->SetPlatformEventRootActive(rootSign, active == JNI_TRUE);
  }
}

void SetPlatformEventRootOffset(JNIEnv *env, jobject /*jcaller*/,
                                jlong nativePtr, jint rootSign, jfloat offsetX,
                                jfloat offsetY) {
  if (nativePtr == 0) {
    return;
  }
  auto *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);
  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref) {
    platform_ref->SetPlatformEventRootOffset(rootSign, offsetX, offsetY);
  }
}

void SetPlatformEventRootSize(JNIEnv *, jobject, jlong nativePtr, jint rootSign,
                              jfloat width, jfloat height) {
  auto *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);
  if (context == nullptr) {
    return;
  }
  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref) {
    platform_ref->SetPlatformEventRootSize(rootSign, width, height);
  }
}

jintArray GetPlatformEventTargetInfo(JNIEnv *env, jobject /*jcaller*/,
                                     jlong nativePtr) {
  if (nativePtr == 0) {
    return nullptr;
  }
  auto *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);
  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref == nullptr) {
    return nullptr;
  }

  auto event_target_info = platform_ref->GetPlatformEventTargetInfo();
  auto result = env->NewIntArray(static_cast<jsize>(event_target_info.size()));
  if (result == nullptr) {
    return nullptr;
  }
  env->SetIntArrayRegion(result, 0,
                         static_cast<jsize>(event_target_info.size()),
                         event_target_info.data());
  return result;
}

jfloatArray GetPlatformConsumeSlideEventAngles(JNIEnv *env, jobject /*jcaller*/,
                                               jlong nativePtr) {
  if (nativePtr == 0) {
    return nullptr;
  }
  auto *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);
  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref == nullptr) {
    return nullptr;
  }

  const auto &angles = platform_ref->GetCachedConsumeSlideEventAngles();
  auto result = env->NewFloatArray(static_cast<jsize>(angles.size()));
  if (result == nullptr || angles.empty()) {
    return result;
  }
  env->SetFloatArrayRegion(result, 0, static_cast<jsize>(angles.size()),
                           angles.data());
  return result;
}

jboolean CanRespondPlatformFocus(JNIEnv *env, jobject /*jcaller*/,
                                 jlong nativePtr) {
  if (nativePtr == 0) {
    return JNI_FALSE;
  }
  auto *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);
  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref == nullptr) {
    return JNI_FALSE;
  }
  return platform_ref->CanRespondPlatformFocus() ? JNI_TRUE : JNI_FALSE;
}

jintArray GetMeaningfulPaintingAreaRecords(JNIEnv *env, jobject /*jcaller*/,
                                           jlong nativePtr) {
  if (nativePtr == 0) {
    return nullptr;
  }

  auto *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);
  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref == nullptr) {
    return nullptr;
  }

  auto records = platform_ref->CollectMeaningfulPaintingAreaRecords();
  auto result = env->NewIntArray(static_cast<jsize>(records.size()));
  if (result == nullptr || records.empty()) {
    return result;
  }
  env->SetIntArrayRegion(result, 0, static_cast<jsize>(records.size()),
                         records.data());
  return result;
}

void Destroy(JNIEnv *env, jobject /*jcaller*/, jlong nativePtr) {
  if (nativePtr == 0) {
    return;
  }
  auto *context =
      reinterpret_cast<lynx::tasm::NativePaintingCtxAndroid *>(nativePtr);
  auto platform_ref =
      std::static_pointer_cast<lynx::tasm::NativePaintingCtxAndroidRef>(
          context->GetPlatformRef());
  if (platform_ref) {
    platform_ref->Destroy();
  }
}

namespace lynx {
namespace jni {
bool RegisterJNIForNativePaintingContext(JNIEnv *env) {
  return RegisterNativesImpl(env);
}
}  // namespace jni

namespace tasm {
namespace {

std::array<float, 4> CopyMetrics(const float *source) {
  std::array<float, 4> result = {0.f, 0.f, 0.f, 0.f};
  if (source != nullptr) {
    std::copy_n(source, result.size(), result.data());
  }
  return result;
}

}  // namespace

NativePaintingCtxAndroid::NativePaintingCtxAndroid(
    JNIEnv *env, jobject text_layout, jlong textra,
    PlatformRendererContext *view_manager)
    : view_manager_(view_manager) {
  platform_ref_ = std::make_shared<NativePaintingCtxAndroidRef>(
      std::make_unique<PlatformRendererAndroidFactory>(view_manager_),
      std::unique_ptr<PlatformRendererContext>(view_manager_));
  if (textra != 0) {
    text_layout_impl_ =
        std::make_unique<TextLayoutTextra>(static_cast<intptr_t>(textra));
  } else {
    text_layout_impl_ = std::make_unique<TextLayoutAndroid>(env, text_layout);
  }
}

void NativePaintingCtxAndroid::SetUIOperationQueue(
    const std::shared_ptr<shell::UIOperationQueueInterface> &queue) {
  queue_ = std::static_pointer_cast<shell::DynamicUIOperationQueue>(queue);
}

void NativePaintingCtxAndroid::CreatePaintingNode(
    int id, const std::string &tag,
    const fml::RefPtr<PropBundle> &painting_data, bool flatten,
    bool create_node_async, uint32_t node_index) {}

void NativePaintingCtxAndroid::UpdatePaintingNode(
    int id, bool, const fml::RefPtr<PropBundle> &painting_data) {
  if (!painting_data) {
    return;
  }

  auto platform_ref = platform_ref_;
  Enqueue([platform_ref, id, painting_data]() mutable {
    auto android_ref =
        std::static_pointer_cast<NativePaintingCtxAndroidRef>(platform_ref);
    if (!android_ref) {
      return;
    }

    android_ref->UpdateAttributes(id, painting_data);
  });
}

std::unique_ptr<pub::Value> NativePaintingCtxAndroid::GetTextInfo(
    const std::string &content, const pub::Value &info) {
  return TextUtilsAndroidHelper::GetTextInfo(content, info);
}

void NativePaintingCtxAndroid::StopExposure(const pub::Value &options) {
  auto runner = base::UIThread::GetRunner();
  if (!runner) {
    return;
  }

  auto lepus_options = pub::ValueUtils::ConvertValueToLepusValue(options);
  runner->PostTask(
      [ref = platform_ref_, options = std::move(lepus_options)]() mutable {
        auto android_ref =
            std::static_pointer_cast<NativePaintingCtxAndroidRef>(ref);
        if (android_ref) {
          android_ref->StopExposure(options);
        }
      });
}

void NativePaintingCtxAndroid::ResumeExposure() {
  auto runner = base::UIThread::GetRunner();
  if (!runner) {
    return;
  }
  runner->PostTask([ref = platform_ref_]() mutable {
    auto android_ref =
        std::static_pointer_cast<NativePaintingCtxAndroidRef>(ref);
    if (android_ref) {
      android_ref->ResumeExposure();
    }
  });
}

void NativePaintingCtxAndroid::CreatePlatformExtendedRenderer(
    int id, const base::String &tag_name,
    const fml::RefPtr<PropBundle> &init_data,
    const PlatformRendererInitConfig &init_config) {
  auto ref =
      std::static_pointer_cast<NativePaintingCtxAndroidRef>(platform_ref_);
  auto preparation = ref->PrepareRenderer(id, PlatformRendererType::kUnknown,
                                          tag_name, init_data, init_config);
  Enqueue([ref, id, tag_name, init_config, data_ref = init_data,
           preparation = std::move(preparation)]() {
    ref->CreatePreparedRenderer(id, PlatformRendererType::kUnknown, tag_name,
                                data_ref, init_config, preparation);
  });
}

void NativePaintingCtxAndroid::UpdateLayout(
    int tag, float x, float y, float width, float height, const float *paddings,
    const float *margins, const float *borders, const float *bounds,
    const float *sticky, float max_height, uint32_t node_index,
    bool display_none) {
  (void)bounds;
  (void)sticky;
  (void)max_height;
  (void)node_index;
  (void)display_none;
  auto padding_values = CopyMetrics(paddings);
  auto margin_values = CopyMetrics(margins);
  auto border_values = CopyMetrics(borders);
  Enqueue([ref = platform_ref_, tag, x, y, width, height, padding_values,
           margin_values, border_values]() {
    auto android_ref =
        std::static_pointer_cast<NativePaintingCtxAndroidRef>(ref);
    if (android_ref) {
      android_ref->UpdateLayoutMetrics(
          tag, x, y, width, height, padding_values.data(), margin_values.data(),
          border_values.data());
    }
  });
}

void NativePaintingCtxAndroid::UpdatePlatformExtraBundle(
    int32_t id, PlatformExtraBundle *bundle) {
  if (!bundle) {
    return;
  }
  JNIEnv *env = base::android::AttachCurrentThread();
  base::android::ScopedGlobalJavaRef<jobject> java_bundle_ref(
      env, static_cast<PlatformExtraBundleAndroid *>(bundle)
               ->GetPlatformBundle()
               .Get());
  Enqueue([view_manager = view_manager_, id,
           java_bundle_ref = std::move(java_bundle_ref)]() {
    view_manager->UpdatePlatformRendererExtraData(id, java_bundle_ref.Get());
  });
}

void NativePaintingCtxAndroid::SetKeyframes(
    fml::RefPtr<PropBundle> keyframes_data) {}

struct NativePaintingCtxAndroid::PreparationBatch {
  PlatformRendererContext::PreparationScheduler::BatchRef snapshot;
};

void NativePaintingCtxAndroid::Enqueue(shell::UIOperation op) {
  if (!preparation_batch_) {
    preparation_batch_ = std::make_shared<PreparationBatch>();
    queue_->EnqueueUIOperation(
        [scheduler = view_manager_->GetPreparationScheduler(),
         batch = preparation_batch_]() {
          scheduler->ActivateBatch(batch->snapshot);
        });
  }
  queue_->EnqueueUIOperation(std::move(op));
}

void NativePaintingCtxAndroid::BeforeFlush() {
  auto scheduler = view_manager_->GetPreparationScheduler();
  auto snapshot = scheduler->TakeBatch();
  if (!preparation_batch_) {
    return;
  }
  preparation_batch_->snapshot = snapshot;
  queue_->EnqueueHighPriorityUIOperation(
      [scheduler, snapshot = std::move(snapshot)]() mutable {
        scheduler->ActivateBatch(std::move(snapshot));
      });
  queue_->EnqueueUIOperation([scheduler]() { scheduler->ResetBatch(); });
  preparation_batch_.reset();
}

void NativePaintingCtxAndroid::Flush() {
  BeforeFlush();
  queue_->Flush();
}

void NativePaintingCtxAndroid::HandleValidate(int tag) {}

void NativePaintingCtxAndroid::FinishTasmOperation(
    const std::shared_ptr<PipelineOptions> &options) {
  if (view_manager_) {
    Enqueue([view_manager = view_manager_, options]() {
      view_manager->FinishTasmOperation(options->operation_id);
    });
  }
  if (options->native_update_data_order_ ==
      queue_->GetNativeUpdateDataOrder()) {
    queue_->UpdateStatus(shell::UIOperationStatus::TASM_FINISH);
  }
}

void NativePaintingCtxAndroid::FinishLayoutOperation(
    const std::shared_ptr<PipelineOptions> &options) {
  if (view_manager_) {
    Enqueue([view_manager = view_manager_, options]() {
      view_manager->FinishLayoutOperation(options->list_comp_id_,
                                          options->operation_id,
                                          options->is_first_screen);
    });
  }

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
}

std::vector<float> NativePaintingCtxAndroid::getBoundingClientOrigin(int id) {
  return std::vector<float>();
}

std::vector<float> NativePaintingCtxAndroid::getWindowSize(int id) {
  (void)id;
  float size[2] = {0.f, 0.f};
  auto android_ref =
      std::static_pointer_cast<NativePaintingCtxAndroidRef>(platform_ref_);
  if (android_ref) {
    android_ref->GetScreenSize(size);
  }
  return {size[0], size[1]};
}

std::vector<float> NativePaintingCtxAndroid::GetRectToWindow(int id) {
  return std::vector<float>();
}

std::vector<float> NativePaintingCtxAndroid::GetRectToLynxView(int64_t id) {
  auto runner = base::UIThread::GetRunner();
  if (runner == nullptr) {
    return {};
  }

  auto android_ref =
      std::static_pointer_cast<NativePaintingCtxAndroidRef>(platform_ref_);
  if (android_ref == nullptr) {
    return {};
  }
  if (runner->RunsTasksOnCurrentThread()) {
    return android_ref->GetRectToLynxView(static_cast<int32_t>(id));
  }

  struct RectQueryResult {
    fml::AutoResetWaitableEvent event;
    std::vector<float> value;
  };
  auto result = std::make_shared<RectQueryResult>();
  runner->PostTask([android_ref, id, result]() {
    result->value = android_ref->GetRectToLynxView(static_cast<int32_t>(id));
    result->event.Signal();
  });

  if (result->event.WaitWithTimeout(fml::TimeDelta::FromSeconds(1))) {
    return {};
  }
  return std::move(result->value);
}

std::vector<float> NativePaintingCtxAndroid::ScrollBy(int64_t id, float width,
                                                      float height) {
  return std::vector<float>();
}

// For BTS
void NativePaintingCtxAndroid::Invoke(
    int64_t id, const std::string &method, const pub::Value &params,
    const std::function<void(int32_t, const pub::Value &)> &callback) {
  auto runner = base::UIThread::GetRunner();
  if (!runner) {
    return;
  }
  const auto &lepus_params = pub::ValueUtils::ConvertValueToLepusValue(params);
  base::MoveOnlyClosure<void, int32_t, const pub::Value &> cb =
      [callback](int32_t code, const pub::Value &data) {
        callback(code, data);
      };
  // Since invokeUIMethod may not necessarily trigger the pipeline, we will
  // temporarily use TaskRunner to throw the UI thread for execution instead of
  // Enqueue.
  runner->PostTask([ref = platform_ref_, id, method,
                    params = lepus_params.ToLepusValue(),
                    cb = std::move(cb)]() mutable {
    auto android_ref =
        std::static_pointer_cast<NativePaintingCtxAndroidRef>(ref);
    if (android_ref) {
      android_ref->InvokeUIMethod(id, method, params, std::move(cb));
    }
  });
}

// For MTS
void NativePaintingCtxAndroid::EnqueueInvoke(
    int64_t id, const std::string &method, const pub::Value &params,
    const std::function<void(int32_t, const pub::Value &)> &callback) {
  const auto &lepus_params = pub::ValueUtils::ConvertValueToLepusValue(params);
  base::MoveOnlyClosure<void, int32_t, const pub::Value &> cb =
      [callback](int32_t code, const pub::Value &data) {
        callback(code, data);
      };
  Enqueue([ref = platform_ref_, id, method,
           params = lepus_params.ToLepusValue(), cb = std::move(cb)]() mutable {
    auto android_ref =
        std::static_pointer_cast<NativePaintingCtxAndroidRef>(ref);
    if (android_ref) {
      android_ref->InvokeUIMethod(id, method, params, std::move(cb));
    }
  });
}

int32_t NativePaintingCtxAndroid::GetTagInfo(const std::string &tag_name) {
  return view_manager_->GetTagInfo(tag_name);
}

bool NativePaintingCtxAndroid::IsFlatten(
    base::MoveOnlyClosure<bool, bool> func) {
  return false;
}

bool NativePaintingCtxAndroid::NeedAnimationProps() { return false; }

void NativePaintingCtxAndroid::CreatePlatformRenderer(
    int id, PlatformRendererType type, const fml::RefPtr<PropBundle> &init_data,
    const PlatformRendererInitConfig &init_config) {
  auto ref =
      std::static_pointer_cast<NativePaintingCtxAndroidRef>(platform_ref_);
  auto preparation =
      ref->PrepareRenderer(id, type, base::String(), init_data, init_config);
  Enqueue([ref, id, type, init_config, data_ref = init_data,
           preparation = std::move(preparation)]() {
    ref->CreatePreparedRenderer(id, type, base::String(), data_ref, init_config,
                                preparation);
  });
}

void NativePaintingCtxAndroid::EnqueueDisplayList(int id,
                                                  DisplayList display_list) {
  Enqueue([ref = platform_ref_, id, dl = std::move(display_list)]() mutable {
    std::static_pointer_cast<NativePaintingCtxAndroidRef>(ref)
        ->UpdateDisplayList(id, std::move(dl));
  });
}

void NativePaintingCtxAndroid::EnqueueDisplayLists(
    DisplayListUpdateBatch batch) {
  Enqueue([ref = platform_ref_, batch = std::move(batch)]() mutable {
    std::static_pointer_cast<NativePaintingCtxAndroidRef>(ref)
        ->UpdateDisplayLists(std::move(batch));
  });
}

void NativePaintingCtxAndroid::UpdatePlatformEventBundle(
    int32_t id, PlatformEventBundle bundle) {
  Enqueue([ref = platform_ref_, id, bundle = std::move(bundle)]() mutable {
    auto android_ref =
        std::static_pointer_cast<NativePaintingCtxAndroidRef>(ref);
    if (android_ref) {
      android_ref->UpdatePlatformEventBundle(id, std::move(bundle));
    }
  });
}

void NativePaintingCtxAndroid::EnqueueReconstructEventTargetTreeRecursively() {
  auto platform_ref =
      std::static_pointer_cast<NativePaintingCtxPlatformRef>(platform_ref_);
  if (platform_ref && platform_ref->HasScheduledEventTargetTreeUpdate()) {
    return;
  }
  bool expected = false;
  if (!event_target_tree_update_enqueued_->compare_exchange_strong(expected,
                                                                   true)) {
    return;
  }
  Enqueue([enqueued = event_target_tree_update_enqueued_,
           ref = std::move(platform_ref)]() mutable {
    auto android_ref =
        std::static_pointer_cast<NativePaintingCtxAndroidRef>(ref);
    if (android_ref) {
      android_ref->ScheduleEnsureEventTargetTree(kRootId);
    }
    enqueued->store(false);
  });
}

fml::RefPtr<PaintImage> NativePaintingCtxAndroid::CreateImage(
    int id, base::String src, const ImagePaintInfo &paint_info, float width,
    float height, int32_t event_mask, bool disable_default_resize) {
  if (view_manager_) {
    auto platform_ref =
        std::static_pointer_cast<NativePaintingCtxPlatformRef>(platform_ref_);
    return view_manager_->CreateImage(id, src, paint_info, width, height,
                                      event_mask, disable_default_resize,
                                      platform_ref);
  }
  return nullptr;
}

bool NativePaintingCtxAndroid::UpdateImage(int32_t image_key, int id,
                                           base::String src,
                                           const ImagePaintInfo &paint_info,
                                           uint32_t changes, float width,
                                           float height, int32_t event_mask) {
  return view_manager_ &&
         view_manager_->UpdateImage(image_key, id, src, paint_info, changes,
                                    width, height, event_mask);
}

void NativePaintingCtxAndroid::UpdateTextBundle(int id, intptr_t bundle) {
  if (view_manager_) {
    view_manager_->UpdateTextBundle(id, bundle);
  }
}

void NativePaintingCtxAndroid::DestroyTextBundle(int id) {
  if (view_manager_) {
    view_manager_->DestroyTextBundle(id);
  }
}

void NativePaintingCtxAndroid::UpdateTextEventTargetRanges(
    int id, std::vector<PlatformTextEventTargetRange> ranges) {
  auto ref =
      std::static_pointer_cast<NativePaintingCtxPlatformRef>(platform_ref_);
  Enqueue([ref = std::move(ref), id, ranges = std::move(ranges)]() mutable {
    if (ref) {
      ref->UpdateTextEventTargetRanges(id, std::move(ranges));
    }
  });
}

}  // namespace tasm
}  // namespace lynx
