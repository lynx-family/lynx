// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/android/platform_renderer_context.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/include/platform/android/jni_convert_helper.h"
#include "core/base/android/jni_helper.h"
#include "core/renderer/dom/lynx_get_ui_result.h"
#include "core/renderer/tasm/react/android/mapbuffer/map_buffer_builder.h"
#include "core/renderer/tasm/react/android/mapbuffer/readable_map_buffer.h"
#include "core/renderer/ui_wrapper/common/android/prop_bundle_android.h"
#include "core/renderer/ui_wrapper/common/native_prop_bundle.h"
#include "core/renderer/ui_wrapper/painting/android/paint_image_android.h"
#include "core/renderer/ui_wrapper/painting/android/platform_renderer_android.h"
#include "core/renderer/utils/android/value_converter_android.h"
#include "core/value_wrapper/value_impl_lepus.h"
#include "gfx/public/path.h"
#include "gfx/public/path_parser.h"
#include "platform/android/lynx_android/src/main/jni/gen/PlatformRendererContext_jni.h"
#include "platform/android/lynx_android/src/main/jni/gen/PlatformRendererContext_register_jni.h"

jlong CreateEmbeddedViewContext(JNIEnv* env, jobject jcaller, jobject jThis) {
  return reinterpret_cast<jlong>(
      new lynx::tasm::PlatformRendererContext(env, jThis));
}

void InvokeUIMethodCallback(JNIEnv* env, jobject /*jcaller*/, jlong nativePtr,
                            jint callback, jint code, jobject params) {
  if (nativePtr == 0) {
    return;
  }
  lynx::lepus::Value data;
  if (params != nullptr) {
    auto params_array =
        lynx::tasm::android::ValueConverterAndroid::ConvertJavaOnlyArrayToLepus(
            env, params);
    if (params_array.IsArrayOrJSArray() && params_array.Array()->size() > 0) {
      data = params_array.Array()->get(0);
    }
  }
  reinterpret_cast<lynx::tasm::PlatformRendererContext*>(nativePtr)
      ->InvokeUIMethodCallback(callback, code, data);
}

namespace {
lynx::tasm::PlatformRenderer* GetRendererForStateUpdate(jlong native_ptr,
                                                        jint sign) {
  auto* context =
      reinterpret_cast<lynx::tasm::PlatformRendererContext*>(native_ptr);
  return context && !context->IsDestroyed() ? context->GetPlatformRenderer(sign)
                                            : nullptr;
}
}  // namespace

void UpdateLayoutPosition(JNIEnv* env, jobject caller, jlong native_ptr,
                          jint sign, jfloat x, jfloat y) {
  if (auto* renderer = GetRendererForStateUpdate(native_ptr, sign)) {
    renderer->UpdateLayoutPosition(x, y);
  }
}

void UpdateScrollOffset(JNIEnv* env, jobject caller, jlong native_ptr,
                        jint sign, jfloat x, jfloat y) {
  if (auto* renderer = GetRendererForStateUpdate(native_ptr, sign)) {
    renderer->UpdateScrollOffset(x, y);
  }
}

void UpdateViewTransform(JNIEnv* env, jobject caller, jlong native_ptr,
                         jint sign, jfloatArray matrix) {
  if (auto* renderer = GetRendererForStateUpdate(native_ptr, sign)) {
    if (!matrix) {
      renderer->UpdateViewTransform(nullptr);
      renderer->ClearViewSize();
    } else if (env->GetArrayLength(matrix) == 11) {
      float values[11];
      env->GetFloatArrayRegion(matrix, 0, 11, values);
      renderer->UpdateViewTransform(values);
      renderer->UpdateViewSize(values[9], values[10]);
    }
  }
}

void UpdateStickyOffset(JNIEnv* env, jobject caller, jlong native_ptr,
                        jint sign, jfloat x, jfloat y, jboolean sticky) {
  if (auto* renderer = GetRendererForStateUpdate(native_ptr, sign)) {
    renderer->UpdateStickyOffset(x, y, sticky);
  }
}

void UpdateSiblingOrder(JNIEnv* env, jobject caller, jlong native_ptr,
                        jint sign, jint order) {
  if (auto* renderer = GetRendererForStateUpdate(native_ptr, sign)) {
    renderer->UpdateSiblingOrder(order);
  }
}

void UpdateIsOnTree(JNIEnv* env, jobject caller, jlong native_ptr, jint sign,
                    jboolean is_on_tree) {
  if (auto* renderer = GetRendererForStateUpdate(native_ptr, sign)) {
    renderer->UpdateIsOnTree(is_on_tree);
  }
}

namespace lynx {
namespace jni {
bool RegisterJNIForPlatformRendererContext(JNIEnv* env) {
  return RegisterNativesImpl(env);
}
}  // namespace jni
namespace tasm {
namespace {

constexpr uint16_t kImagePaintInfoMode = 1;
constexpr uint16_t kImagePaintInfoBlurRadius = 2;
constexpr uint16_t kImagePaintInfoAutoSize = 3;
constexpr uint16_t kImagePaintInfoPlaceholder = 4;
constexpr uint16_t kImagePaintInfoTintColor = 5;
constexpr uint16_t kImagePaintInfoCapInsets = 6;
constexpr uint16_t kImagePaintInfoCapInsetsScale = 7;
constexpr uint16_t kImagePaintInfoSkipRedirection = 8;
constexpr uint16_t kImagePaintInfoAutoplay = 9;
constexpr uint16_t kImagePaintInfoLoopCount = 10;

std::optional<base::android::JavaOnlyMap> CreateImageCustomInfo(
    const lepus::Value& info) {
  if (info.IsUndefined()) {
    return std::nullopt;
  }
  if (info.IsTable()) {
    return android::ValueConverterAndroid::ConvertLepusToJavaOnlyMap(info);
  }
  // An empty map clears previously supplied custom params.
  return base::android::JavaOnlyMap();
}

base::android::ScopedLocalJavaRef<jobject> CreateImagePaintInfoMapBuffer(
    const ImagePaintInfo& paint_info) {
  base::android::MapBufferBuilder builder;
  builder.putInt(kImagePaintInfoMode, static_cast<int32_t>(paint_info.mode));
  if (!paint_info.blur_radius.empty()) {
    builder.putString(kImagePaintInfoBlurRadius,
                      paint_info.blur_radius.c_str());
  }
  builder.putBool(kImagePaintInfoAutoSize, paint_info.auto_size);
  if (!paint_info.placeholder.empty()) {
    builder.putString(kImagePaintInfoPlaceholder,
                      paint_info.placeholder.c_str());
  }
  if (!paint_info.tint_color.empty()) {
    builder.putString(kImagePaintInfoTintColor, paint_info.tint_color.c_str());
  }
  if (!paint_info.cap_insets.empty()) {
    builder.putString(kImagePaintInfoCapInsets, paint_info.cap_insets.c_str());
  }
  builder.putDouble(kImagePaintInfoCapInsetsScale, paint_info.cap_insets_scale);
  builder.putBool(kImagePaintInfoSkipRedirection, paint_info.skip_redirection);
  builder.putBool(kImagePaintInfoAutoplay, paint_info.autoplay);
  builder.putInt(kImagePaintInfoLoopCount, paint_info.loop_count);
  auto buffer = builder.build();
  return base::android::JReadableMapBuffer::CreateReadableMapBuffer(buffer);
}

}  // namespace

void PlatformRendererContext::CreatePlatformRenderer(
    int32_t id, PlatformRendererType type) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_createPlatformRenderer(
      env, local_ref.Get(), id, static_cast<int32_t>(type));
}

void PlatformRendererContext::CreatePlatformExtendedRenderer(
    int32_t id, const base::String& tag_name, jobject init_data,
    jobject preparation) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  auto j_tag_name = base::android::JNIConvertHelper::ConvertToJNIStringUTF(
      env, tag_name.c_str());
  Java_PlatformRendererContext_createPlatformExtendedRendererWithPreparation(
      env, local_ref.Get(), id, j_tag_name.Get(), init_data, preparation);
}

PlatformRendererContext::PreparationScheduler::TaskRef
PlatformRendererContext::PreparePlatformRenderer(
    int32_t id, const base::String& tag_name,
    const fml::RefPtr<PropBundle>& init_data) {
  base::android::ScopedLocalJavaRef<jobject> local_ref;
  {
    std::lock_guard<std::mutex> lock(preparation_mutex_);
    local_ref = base::android::ScopedLocalJavaRef<jobject>(java_ref_);
  }
  if (local_ref.IsNull() || tag_name.empty()) {
    return {};
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  auto j_tag = base::android::JNIConvertHelper::ConvertToJNIStringUTF(
      env, tag_name.c_str());
  if (!Java_PlatformRendererContext_canPreparePlatformRenderer(
          env, local_ref.Get(), j_tag.Get())) {
    return {};
  }
  std::unique_ptr<PropBundleAndroid> bundle;
  if (init_data) {
    bundle = std::make_unique<PropBundleAndroid>(
        *static_cast<NativePropBundle*>(init_data.get()));
  }
  using Result = base::android::ScopedGlobalJavaRef<jobject>;
  return preparation_scheduler_->Schedule(
      [context = Result(env, local_ref.Get()), tag = Result(env, j_tag.Get()),
       data = Result(env, bundle ? bundle->jni_object() : nullptr), id]() {
        JNIEnv* env = base::android::AttachCurrentThread();
        auto runnable = Java_PlatformRendererContext_preparePlatformRenderer(
            env, context.Get(), id, static_cast<jstring>(tag.Get()),
            data.Get());
        return Result(env, runnable.Get());
      });
}

void PlatformRendererContext::InsertPlatformRenderer(
    int32_t parent, int32_t child, int32_t index, bool should_update_ui_owner) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  EnsureAndroidViewCreated(parent);
  if (destroyed_) {
    return;
  }
  EnsureAndroidViewCreated(child);
  if (destroyed_) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_insertPlatformRenderer(
      env, local_ref.Get(), parent, child, index, should_update_ui_owner);
}

void PlatformRendererContext::RemovePlatformRenderer(
    int32_t parent, int32_t target, bool should_update_ui_owner) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  EnsureAndroidViewCreated(parent);
  if (destroyed_) {
    return;
  }
  EnsureAndroidViewCreated(target);
  if (destroyed_) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_removePlatformRendererFromParent(
      env, local_ref.Get(), parent, target, should_update_ui_owner);
}

void PlatformRendererContext::DestroyPlatformRenderer(int32_t target) {
  UnregisterPlatformRenderer(target);
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_destroyPlatformRenderer(env, local_ref.Get(),
                                                       target);
}

base::android::ScopedLocalJavaRef<jbyteArray>
PlatformRendererContext::ExportPath(JNIEnv* env, const gfx::Path* path) {
  if (!path || path->GetImpl().GetBackendKind() !=
                   gfx::PathImpl::BackendKind::kAndroid) {
    return {};
  }
  const auto source = path->GetSourceView();
  std::optional<gfx::PathSource> parsed;
  float scale = 1.f;
  if (const auto* svg = std::get_if<gfx::SvgPathView>(&source)) {
    scale = svg->source_to_layout_scale;
    if (!std::isfinite(scale) || scale <= 0.f) return {};
    gfx::PathBuilder builder;
    auto consumer = builder.GetConsumer();
    LBSParsePathWithConsumer(svg->data.c_str(), &consumer);
    if (consumer.error) return {};
    parsed = builder.BuildSource();
    if (!parsed) return {};
  }
  const auto geometry_source = parsed ? parsed->GetSourceView() : source;
  const auto& view = std::get<gfx::PathView>(geometry_source);
  const auto& header = view.header;

  auto valid_rect = [&header]() {
    return std::isfinite(header.x) && std::isfinite(header.y) &&
           std::isfinite(header.width) && std::isfinite(header.height) &&
           header.width >= 0.f && header.height >= 0.f &&
           std::isfinite(header.x + header.width) &&
           std::isfinite(header.y + header.height);
  };

  auto alloc_bytes =
      [env](size_t byte_size) -> base::android::ScopedLocalJavaRef<jbyteArray> {
    if (byte_size > static_cast<size_t>(std::numeric_limits<jsize>::max())) {
      return {};
    }
    // NOLINTNEXTLINE(lynx_custom/new_java_ref)
    jbyteArray raw = env->NewByteArray(static_cast<jsize>(byte_size));
    base::android::ScopedLocalJavaRef<jbyteArray> out(env, raw);
    if (out.IsNull() || env->ExceptionCheck()) return {};
    return out;
  };

  if (header.kind == gfx::PathKind::kRect) {
    if (!valid_rect()) return {};
    struct {
      int32_t kind;
      float values[4];
    } payload = {static_cast<int32_t>(header.kind),
                 {header.x, header.y, header.width, header.height}};
    static_assert(sizeof(payload) == 20);
    auto out = alloc_bytes(sizeof(payload));
    if (out.IsNull()) return {};
    env->SetByteArrayRegion(out.Get(), 0, sizeof(payload),
                            reinterpret_cast<const jbyte*>(&payload));
    return env->ExceptionCheck()
               ? base::android::ScopedLocalJavaRef<jbyteArray>()
               : out;
  }
  if (header.kind == gfx::PathKind::kRoundedRect) {
    if (!valid_rect()) return {};
    for (float radius : header.radii) {
      if (!std::isfinite(radius) || radius < 0.f) return {};
    }
    struct {
      int32_t kind;
      float values[12];
    } payload = {static_cast<int32_t>(header.kind),
                 {header.x, header.y, header.width, header.height}};
    std::memcpy(payload.values + 4, header.radii, sizeof(header.radii));
    static_assert(sizeof(payload) == 52);
    auto out = alloc_bytes(sizeof(payload));
    if (out.IsNull()) return {};
    env->SetByteArrayRegion(out.Get(), 0, sizeof(payload),
                            reinterpret_cast<const jbyte*>(&payload));
    return env->ExceptionCheck()
               ? base::android::ScopedLocalJavaRef<jbyteArray>()
               : out;
  }
  if (header.kind != gfx::PathKind::kCommands ||
      header.point_count > gfx::Path::kMaxPoints ||
      header.command_count > 2 * gfx::Path::kMaxPoints ||
      (header.point_count > 0 && !view.points) ||
      (header.command_count > 0 && !view.commands)) {
    return {};
  }
  static_assert(sizeof(gfx::PathPoint) == 8);
  static_assert(sizeof(gfx::PathVerb) == 4);
  const size_t points_bytes = static_cast<size_t>(header.point_count) * 8;
  const size_t commands_bytes = static_cast<size_t>(header.command_count) * 4;
  const size_t total_bytes = 12 + points_bytes + commands_bytes;
  if (scale != 1.f) {
    for (uint32_t i = 0; i < header.point_count; ++i) {
      if (!std::isfinite(view.points[i].x * scale) ||
          !std::isfinite(view.points[i].y * scale)) {
        return {};
      }
    }
  }
  auto out = alloc_bytes(total_bytes);
  if (out.IsNull()) return {};
  const int32_t meta[3] = {static_cast<int32_t>(header.kind),
                           static_cast<int32_t>(header.point_count),
                           static_cast<int32_t>(header.command_count)};
  env->SetByteArrayRegion(out.Get(), 0, sizeof(meta),
                          reinterpret_cast<const jbyte*>(meta));
  if (env->ExceptionCheck()) return {};
  jsize offset = static_cast<jsize>(sizeof(meta));
  if (header.point_count > 0) {
    if (scale == 1.f) {
      env->SetByteArrayRegion(out.Get(), offset,
                              static_cast<jsize>(points_bytes),
                              reinterpret_cast<const jbyte*>(view.points));
      if (env->ExceptionCheck()) return {};
    } else {
      constexpr uint32_t kChunkPoints = 128;
      float chunk[kChunkPoints * 2];
      uint32_t done = 0;
      while (done < header.point_count) {
        const uint32_t batch =
            std::min(kChunkPoints, header.point_count - done);
        for (uint32_t i = 0; i < batch; ++i) {
          chunk[i * 2] = view.points[done + i].x * scale;
          chunk[i * 2 + 1] = view.points[done + i].y * scale;
        }
        const jsize chunk_bytes = static_cast<jsize>(batch * 8);
        env->SetByteArrayRegion(
            out.Get(), offset + static_cast<jsize>(done * 8), chunk_bytes,
            reinterpret_cast<const jbyte*>(chunk));
        if (env->ExceptionCheck()) return {};
        done += batch;
      }
    }
    offset += static_cast<jsize>(points_bytes);
  }
  if (header.command_count > 0) {
    env->SetByteArrayRegion(out.Get(), offset,
                            static_cast<jsize>(commands_bytes),
                            reinterpret_cast<const jbyte*>(view.commands));
    if (env->ExceptionCheck()) return {};
  }
  return out;
}

fml::RefPtr<PaintImage> PlatformRendererContext::CreateImage(
    int32_t id, base::String src, const ImagePaintInfo& paint_info, float width,
    float height, int32_t event_mask, bool disable_default_resize,
    std::weak_ptr<NativePaintingCtxPlatformRef> platform_ref) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return nullptr;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  auto j_src =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, src.c_str());
  int32_t image_key = GenerateUniqueImageKey();
  auto j_paint_info = CreateImagePaintInfoMapBuffer(paint_info);
  auto custom_info = CreateImageCustomInfo(paint_info.additional_custom_info);

  Java_PlatformRendererContext_createImage(
      env, local_ref.Get(), id, j_src.Get(), j_paint_info.Get(),
      custom_info ? custom_info->jni_object() : nullptr,
      static_cast<int>(width), static_cast<int>(height),
      static_cast<int>(event_mask), image_key, disable_default_resize);
  return fml::MakeRefCounted<PaintImageAndroid>(image_key,
                                                std::move(platform_ref));
}

bool PlatformRendererContext::UpdateImage(int32_t image_key, int32_t id,
                                          base::String src,
                                          const ImagePaintInfo& paint_info,
                                          uint32_t changes, float width,
                                          float height, int32_t event_mask) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return false;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  auto j_src =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, src.c_str());
  auto j_paint_info = CreateImagePaintInfoMapBuffer(paint_info);
  return Java_PlatformRendererContext_updateImage(
      env, local_ref.Get(), image_key, id, j_src.Get(), j_paint_info.Get(),
      static_cast<int32_t>(changes), static_cast<int>(width),
      static_cast<int>(height), event_mask);
}

void PlatformRendererContext::DestroyImage(int32_t id) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_destroyImage(env, local_ref.Get(), id);
}

void PlatformRendererContext::UpdateTextBundle(int32_t id,
                                               intptr_t text_bundle) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_updateTextBundle(
      env, local_ref.Get(), id, static_cast<jlong>(text_bundle));
}

void PlatformRendererContext::DestroyTextBundle(int32_t id) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_destroyTextBundle(env, local_ref.Get(), id);
}

void PlatformRendererContext::FinishTasmOperation(int64_t operation_id) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_finishTasmOperation(
      env, local_ref.Get(), static_cast<jlong>(operation_id));
}

void PlatformRendererContext::FinishLayoutOperation(int32_t component_id,
                                                    int64_t operation_id,
                                                    bool is_first_screen) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  EnsureAndroidViewCreated(component_id);
  if (destroyed_) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_finishLayoutOperation(
      env, local_ref.Get(), component_id, static_cast<jlong>(operation_id),
      is_first_screen);
}

void PlatformRendererContext::SetNeedMarkPaintEndTiming(
    const tasm::PipelineID& pipeline_id) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jstring> pipeline_id_ref =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, pipeline_id);
  Java_PlatformRendererContext_setNeedMarkPaintEndTiming(env, local_ref.Get(),
                                                         pipeline_id_ref.Get());
}

void PlatformRendererContext::OnNodeReady(const std::vector<int32_t>& ids) {
  if (ids.empty()) {
    return;
  }
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  for (int32_t id : ids) {
    EnsureAndroidViewCreated(id);
    if (destroyed_) {
      return;
    }
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  const auto size = static_cast<jsize>(ids.size());
  base::android::ScopedLocalJavaRef<jintArray> node_ready_ids(
      env, env->NewIntArray(size));
  if (node_ready_ids.IsNull()) {
    return;
  }
  std::vector<jint> java_ids(ids.begin(), ids.end());
  env->SetIntArrayRegion(node_ready_ids.Get(), 0, size, java_ids.data());
  Java_PlatformRendererContext_onNodeReadyBatch(env, local_ref.Get(),
                                                node_ready_ids.Get());
}

PlatformRendererAndroid* PlatformRendererContext::GetPlatformRenderer(
    int32_t id) {
  auto it = renderer_registry_.find(id);
  return (it != renderer_registry_.end()) ? it->second : nullptr;
}

void PlatformRendererContext::EnsureAndroidViewCreated(int32_t id) {
  // Skip registry lookup and reference counting when nothing is deferred.
  if (!HasPendingPreparations() || destroyed_) {
    return;
  }
  if (auto* renderer = GetPlatformRenderer(id)) {
    // The registry is non-owning; Java finalization can destroy the view and
    // release the painting context's last reference to this renderer.
    const auto retained_renderer =
        fml::RefPtr<PlatformRendererAndroid>(renderer);
    retained_renderer->EnsureAndroidViewCreated();
  }
}

void PlatformRendererContext::RegisterPlatformRenderer(
    int32_t id, PlatformRendererAndroid* renderer) {
  if (!destroyed_) {
    renderer_registry_[id] = renderer;
    if (renderer->HasPendingPreparation()) {
      ++pending_preparation_count_;
    }
  }
}

void PlatformRendererContext::UnregisterPlatformRenderer(int32_t id) {
  renderer_registry_.erase(id);
}

void PlatformRendererContext::UpdatePlatformRendererFrame(
    int32_t target, bool need_clip, const float* frame,
    const float* render_offset, const float* paddings, const float* margins,
    const float* borders) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  EnsureAndroidViewCreated(target);
  if (destroyed_) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_updatePlatformRendererFrame(
      env, local_ref.Get(), target, need_clip, static_cast<jint>(frame[0]),
      static_cast<jint>(frame[1]), static_cast<jint>(frame[2]),
      static_cast<jint>(frame[3]), static_cast<jint>(render_offset[0]),
      static_cast<jint>(render_offset[1]), static_cast<jint>(paddings[0]),
      static_cast<jint>(paddings[1]), static_cast<jint>(paddings[2]),
      static_cast<jint>(paddings[3]), static_cast<jint>(margins[0]),
      static_cast<jint>(margins[1]), static_cast<jint>(margins[2]),
      static_cast<jint>(margins[3]), static_cast<jint>(borders[0]),
      static_cast<jint>(borders[1]), static_cast<jint>(borders[2]),
      static_cast<jint>(borders[3]));
}

void PlatformRendererContext::InsertListItemPaintingNode(int32_t list_id,
                                                         int32_t child_id) {
  if (destroyed_) {
    return;
  }
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  EnsureAndroidViewCreated(list_id);
  if (destroyed_) {
    return;
  }
  EnsureAndroidViewCreated(child_id);
  if (destroyed_) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_insertListItemNode(env, local_ref.Get(), list_id,
                                                  child_id);
}

void PlatformRendererContext::RemoveListItemPaintingNode(int32_t list_id,
                                                         int32_t child_id) {
  if (destroyed_) {
    return;
  }
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  EnsureAndroidViewCreated(list_id);
  if (destroyed_) {
    return;
  }
  EnsureAndroidViewCreated(child_id);
  if (destroyed_) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_removeListItemNode(env, local_ref.Get(), list_id,
                                                  child_id);
}

void PlatformRendererContext::UpdateContentOffsetForListContainer(
    int32_t container_id, float content_size, float delta_x, float delta_y,
    bool is_init_scroll_offset, bool from_layout) {
  if (destroyed_) {
    return;
  }
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  EnsureAndroidViewCreated(container_id);
  if (destroyed_) {
    return;
  }
  // Android's existing ListContainer offset API does not use these flags.
  (void)is_init_scroll_offset;
  (void)from_layout;
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_updateContentSizeAndOffset(
      env, local_ref.Get(), container_id, content_size, delta_x, delta_y);
}

void PlatformRendererContext::UpdatePlatformRendererLayoutMetrics(
    int32_t target, const float* frame) {
  if (destroyed_) {
    return;
  }
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  EnsureAndroidViewCreated(target);
  if (destroyed_) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_updatePlatformRendererLayoutMetrics(
      env, local_ref.Get(), target, static_cast<jint>(frame[0]),
      static_cast<jint>(frame[1]), static_cast<jint>(frame[2]),
      static_cast<jint>(frame[3]));
}

void PlatformRendererContext::UpdatePlatformRendererAttributes(
    int32_t id, jobject prop_bundle) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull() || !prop_bundle) {
    return;
  }
  EnsureAndroidViewCreated(id);
  if (destroyed_) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  Java_PlatformRendererContext_updatePlatformRendererAttributes(
      env, local_ref.Get(), id, prop_bundle);
}

int32_t PlatformRendererContext::GetTagInfo(const std::string& tag_name) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return 0;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jstring> tag_ref =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, tag_name);
  return Java_PlatformRendererContext_getTagInfo(env, local_ref.Get(),
                                                 tag_ref.Get());
}

bool PlatformRendererContext::RequestRootFocus(int32_t root_sign,
                                               bool focused) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return false;
  }
  return Java_PlatformRendererContext_requestRootFocus(
      base::android::AttachCurrentThread(), local_ref.Get(), root_sign,
      focused);
}

void PlatformRendererContext::ApplyListScrollState(int32_t sign, float scroll_x,
                                                   float scroll_y,
                                                   float content_width,
                                                   float content_height,
                                                   bool cmp_managed) {
  if (destroyed_) {
    return;
  }
  base::android::ScopedLocalJavaRef<jobject> ref(java_ref_);
  if (ref.IsNull()) {
    return;
  }
  EnsureAndroidViewCreated(sign);
  if (destroyed_) {
    return;
  }
  Java_PlatformRendererContext_applyListScrollState(
      base::android::AttachCurrentThread(), ref.Get(), sign, scroll_x, scroll_y,
      content_width, content_height, cmp_managed);
}

std::vector<float> PlatformRendererContext::GetRootViewLocationOnScreen() {
  std::vector<float> res;
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return res;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  auto arr = Java_PlatformRendererContext_getRootViewLocationOnScreen(
      env, local_ref.Get());
  if (arr.IsNull()) {
    return res;
  }

  const jsize size = env->GetArrayLength(arr.Get());
  jfloat* data = env->GetFloatArrayElements(arr.Get(), nullptr);
  if (data != nullptr && size > 0) {
    res.assign(data, data + size);
  }
  if (data != nullptr) {
    env->ReleaseFloatArrayElements(arr.Get(), data, 0);
  }
  return res;
}

bool PlatformRendererContext::GetRootViewLocationInWindow(float location[2]) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return false;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  auto arr = Java_PlatformRendererContext_getRootViewLocationInWindow(
      env, local_ref.Get());
  if (arr.IsNull() || env->GetArrayLength(arr.Get()) < 2) {
    return false;
  }
  env->GetFloatArrayRegion(arr.Get(), 0, 2, location);
  return true;
}

std::vector<float> PlatformRendererContext::GetScreenSize() {
  std::vector<float> res;
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return res;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  auto arr = Java_PlatformRendererContext_getScreenSize(env, local_ref.Get());
  if (arr.IsNull()) {
    return res;
  }

  const jsize size = env->GetArrayLength(arr.Get());
  jfloat* data = env->GetFloatArrayElements(arr.Get(), nullptr);
  if (data != nullptr && size > 0) {
    res.assign(data, data + size);
  }
  if (data != nullptr) {
    env->ReleaseFloatArrayElements(arr.Get(), data, 0);
  }
  return res;
}

std::vector<float> PlatformRendererContext::GetRendererHostScrollOffset(
    int32_t sign) {
  std::vector<float> res;
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return res;
  }

  EnsureAndroidViewCreated(sign);
  if (destroyed_) {
    return res;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  auto arr = Java_PlatformRendererContext_getRendererHostScrollOffset(
      env, local_ref.Get(), sign);
  if (arr.IsNull()) {
    return res;
  }

  const jsize size = env->GetArrayLength(arr.Get());
  jfloat* data = env->GetFloatArrayElements(arr.Get(), nullptr);
  if (data != nullptr && size > 0) {
    res.assign(data, data + size);
  }
  if (data != nullptr) {
    env->ReleaseFloatArrayElements(arr.Get(), data, 0);
  }
  return res;
}

bool PlatformRendererContext::IsRendererHostScrollable(int32_t sign) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return false;
  }

  EnsureAndroidViewCreated(sign);
  if (destroyed_) {
    return false;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  return Java_PlatformRendererContext_isRendererHostScrollable(
      env, local_ref.Get(), sign);
}

PlatformTextEventTargetRegions
PlatformRendererContext::GetTextEventTargetRegions(
    int32_t text_id,
    const std::vector<PlatformTextEventTargetRange>& target_ranges) {
  PlatformTextEventTargetRegions regions;
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return regions;
  }
  EnsureAndroidViewCreated(text_id);
  if (destroyed_) {
    return regions;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  std::vector<int32_t> range_data;
  for (const auto& range : target_ranges) {
    range_data.push_back(range.sign);
    range_data.push_back(range.start);
    range_data.push_back(range.end);
  }
  auto ranges = base::android::JNIHelper::ConvertToJNIIntArray(env, range_data);
  auto result = Java_PlatformRendererContext_getTextEventTargetRegions(
      env, local_ref.Get(), text_id, ranges.Get());
  if (result.IsNull()) {
    return regions;
  }
  const jsize size = env->GetArrayLength(result.Get());
  if (size == 0 || size % 5 != 0) {
    return regions;
  }
  jfloat* data = env->GetFloatArrayElements(result.Get(), nullptr);
  if (data == nullptr) {
    return regions;
  }
  for (jsize i = 0; i < size; i += 5) {
    int32_t sign;
    static_assert(sizeof(sign) == sizeof(data[i]));
    std::memcpy(&sign, &data[i], sizeof(sign));
    regions.push_back(PlatformTextEventTargetRegion{
        sign, data[i + 1], data[i + 2], data[i + 3], data[i + 4]});
  }
  env->ReleaseFloatArrayElements(result.Get(), data, JNI_ABORT);
  return regions;
}

void PlatformRendererContext::InvokeUIMethod(
    int32_t id, const std::string& method, const lepus::Value& params,
    base::MoveOnlyClosure<void, int32_t, const pub::Value&> callback) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    if (callback) {
      callback(LynxGetUIResult::UNKNOWN,
               PubLepusValue(lepus::Value("PlatformRendererContext is null")));
    }
    return;
  }

  EnsureAndroidViewCreated(id);
  if (destroyed_) {
    if (callback) {
      callback(
          LynxGetUIResult::UNKNOWN,
          PubLepusValue(lepus::Value("PlatformRendererContext is destroyed")));
    }
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  const auto j_method =
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, method);
  auto j_params =
      tasm::android::ValueConverterAndroid::ConvertLepusToJavaOnlyMap(params);

  const int32_t callback_id = ++invoke_ui_method_callback_id_;
  invoke_ui_method_callbacks_.emplace(callback_id, std::move(callback));
  Java_PlatformRendererContext_invokeUIMethod(
      env, local_ref.Get(), id, j_method.Get(), j_params.jni_object(),
      reinterpret_cast<jlong>(this), callback_id);
}

void PlatformRendererContext::InvokeUIMethodCallback(int32_t callback_id,
                                                     int32_t code,
                                                     const lepus::Value& data) {
  auto iter = invoke_ui_method_callbacks_.find(callback_id);
  if (iter == invoke_ui_method_callbacks_.end()) {
    return;
  }
  auto callback = std::move(iter->second);
  invoke_ui_method_callbacks_.erase(iter);
  if (callback) {
    callback(code, PubLepusValue(data));
  }
}

void PlatformRendererContext::UpdatePlatformRendererSubtreeProperties(
    int32_t id, const SubtreeProperty* properties, size_t count) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull()) {
    return;
  }
  EnsureAndroidViewCreated(id);
  if (destroyed_) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  // Count total size
  const size_t total_bytes = count * sizeof(SubtreeProperty);

  // Create DirectByteBuffer (zero-copy)
  void* buffer_data = const_cast<void*>(static_cast<const void*>(properties));
  jobject direct_buffer = env->NewDirectByteBuffer(buffer_data, total_bytes);

  if (direct_buffer != nullptr) {
    // Call Java method
    Java_PlatformRendererContext_updatePlatformRendererSubtreeProperties(
        env, local_ref.Get(), id, direct_buffer, static_cast<jint>(count));

    // Release local reference (DirectByteBuffer is a local reference)
    env->DeleteLocalRef(direct_buffer);
  }
}

void PlatformRendererContext::UpdatePlatformRendererExtraData(
    int32_t id, jobject extra_bundle) {
  base::android::ScopedLocalJavaRef<jobject> local_ref(java_ref_);
  if (local_ref.IsNull() || !extra_bundle) {
    return;
  }
  EnsureAndroidViewCreated(id);
  if (destroyed_) {
    return;
  }
  JNIEnv* env = base::android::AttachCurrentThread();

  Java_PlatformRendererContext_updatePlatformExtraData(env, local_ref.Get(), id,
                                                       extra_bundle);
}

void PlatformRendererContext::Destroy() {
  destroyed_ = true;
  pending_preparation_count_ = 0;
  preparation_scheduler_->ResetBatch();
  {
    std::lock_guard<std::mutex> lock(preparation_mutex_);
    java_ref_.Reset(nullptr, nullptr);
  }
  renderer_registry_.clear();
  invoke_ui_method_callbacks_.clear();
}

}  // namespace tasm
}  // namespace lynx

void Destroy(JNIEnv* env, jobject jcaller, jlong nativePtr) {
  if (nativePtr == 0) {
    return;
  }
  reinterpret_cast<lynx::tasm::PlatformRendererContext*>(nativePtr)->Destroy();
}

namespace {
lynx::fml::RefPtr<lynx::tasm::PlatformRendererAndroid> RendererFromNative(
    jlong ptr, jint id) {
  if (!ptr) return nullptr;
  auto* context = reinterpret_cast<lynx::tasm::PlatformRendererContext*>(ptr);
  return context->IsDestroyed()
             ? nullptr
             : lynx::fml::Ref(context->GetPlatformRenderer(id));
}

const lynx::gfx::Path* PathFromRenderer(
    const lynx::tasm::PlatformRendererAndroid& renderer, jint index) {
  if (index == -1) return renderer.GetClipPath();
  const auto& list = renderer.GetDisplayList();
  return index >= 0 && static_cast<size_t>(index) < list.GetPathCount()
             ? list.GetPath(static_cast<size_t>(index))
             : nullptr;
}
}  // namespace

jobject GetDisplayListItemsBuffer(JNIEnv* env, jobject /*jcaller*/,
                                  jlong nativePtr, jint id,
                                  jint expectedItemSize) {
  if (expectedItemSize !=
      static_cast<jint>(sizeof(lynx::tasm::DisplayListItem))) {
    return nullptr;
  }
  auto renderer = RendererFromNative(nativePtr, id);
  if (!renderer) return nullptr;

  const lynx::tasm::DisplayList& display_list = renderer->GetDisplayList();
  const uint8_t* items_data = display_list.GetContentItemsData();
  const size_t items_bytes = display_list.GetContentItemsByteSize();
  if (items_data == nullptr || items_bytes == 0) {
    return nullptr;
  }
  return env->NewDirectByteBuffer(const_cast<uint8_t*>(items_data),
                                  static_cast<jlong>(items_bytes));
}

jobject GetDisplayListDataBuffer(JNIEnv* env, jobject /*jcaller*/,
                                 jlong nativePtr, jint id) {
  auto renderer = RendererFromNative(nativePtr, id);
  if (!renderer) return nullptr;

  const lynx::tasm::DisplayList& display_list = renderer->GetDisplayList();
  const uint8_t* data = display_list.GetContentData();
  const size_t data_bytes = display_list.GetContentDataSize();
  if (data == nullptr || data_bytes == 0) {
    return nullptr;
  }
  return env->NewDirectByteBuffer(const_cast<uint8_t*>(data),
                                  static_cast<jlong>(data_bytes));
}

jlong GetPathKey(JNIEnv*, jobject, jlong ptr, jint id, jint index) {
  auto renderer = RendererFromNative(ptr, id);
  const auto* path = renderer ? PathFromRenderer(*renderer, index) : nullptr;
  if (!path || path->GetImpl().GetBackendKind() !=
                   lynx::gfx::PathImpl::BackendKind::kAndroid) {
    return 0;
  }
  return static_cast<jlong>(path->GetImpl().GetKey());
}

jbyteArray GetPath(JNIEnv* env, jobject, jlong ptr, jint id, jint index) {
  auto renderer = RendererFromNative(ptr, id);
  if (!renderer) return nullptr;
  const auto path = lynx::fml::Ref(PathFromRenderer(*renderer, index));
  return lynx::tasm::PlatformRendererContext::ExportPath(env, path.get())
      .Release();
}

void Java_com_lynx_tasm_behavior_render_PlatformRendererContext_nativeDestroy(
    JNIEnv* env, jobject jcaller, jlong nativePtr) {
  Destroy(env, jcaller, nativePtr);
}
