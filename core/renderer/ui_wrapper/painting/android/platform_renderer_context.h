// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_PAINTING_ANDROID_PLATFORM_RENDERER_CONTEXT_H_
#define CORE_RENDERER_UI_WRAPPER_PAINTING_ANDROID_PLATFORM_RENDERER_CONTEXT_H_

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/closure.h"
#include "base/include/platform/android/scoped_java_ref.h"
#include "base/include/vector.h"
#include "core/public/platform_renderer_type.h"
#include "core/public/pub_value.h"
#include "core/renderer/ui_wrapper/painting/android/native_painting_context_android.h"
#include "core/renderer/ui_wrapper/painting/create_view_scheduler.h"

namespace lynx {
namespace lepus {
class Value;
}
namespace event {
class Event;
}
namespace tasm {

class PlatformRendererAndroid;
class PaintImage;
class NativePaintingCtxPlatformRef;

struct ScrollProjection;

class PlatformRendererContext {
 public:
  using PreparationScheduler =
      CreateViewScheduler<base::android::ScopedGlobalJavaRef<jobject>>;

  PlatformRendererContext(JNIEnv* env, jobject j_this,
                          std::shared_ptr<PreparationScheduler> scheduler =
                              std::make_shared<PreparationScheduler>())
      : preparation_scheduler_(std::move(scheduler)), java_ref_(env, j_this) {}

  std::shared_ptr<PreparationScheduler> GetPreparationScheduler() const {
    return preparation_scheduler_;
  }

  void Destroy();
  // Like renderer_registry_, this state is only accessed on the UI thread.
  bool IsDestroyed() const { return destroyed_; }
  bool HasPendingPreparations() const {
    return pending_preparation_count_ != 0;
  }

  void CreatePlatformRenderer(int32_t id, PlatformRendererType type);
  void CreatePlatformExtendedRenderer(int32_t id, const base::String& tag_name,
                                      jobject init_data,
                                      jobject preparation = nullptr);
  PreparationScheduler::TaskRef PreparePlatformRenderer(
      int32_t id, const base::String& tag_name,
      const fml::RefPtr<PropBundle>& init_data);

  void InsertPlatformRenderer(int32_t parent, int32_t child, int32_t index,
                              bool should_update_ui_owner);

  void RemovePlatformRenderer(int32_t parent, int32_t target,
                              bool should_update_ui_owner);

  void DestroyPlatformRenderer(int32_t target);

  void ApplyScrollProjection(int32_t target,
                             const ScrollProjection& projection);
  void UpdateScrollContentSize(int32_t target, float width, float height,
                               bool split_clip);

  void UpdatePlatformRendererFrame(int32_t target, bool need_clip,
                                   const float frame[4],
                                   const float render_offset[2],
                                   const float paddings[4],
                                   const float margins[4],
                                   const float borders[4]);

  void InsertListItemPaintingNode(int32_t list_id, int32_t child_id);

  void RemoveListItemPaintingNode(int32_t list_id, int32_t child_id);

  void UpdateContentOffsetForListContainer(int32_t container_id,
                                           float content_size, float delta_x,
                                           float delta_y,
                                           bool is_init_scroll_offset,
                                           bool from_layout);

  void UpdatePlatformRendererLayoutMetrics(int32_t target,
                                           const float frame[4]);

  // Update platform renderer subtree properties (transform, clip, etc.)
  void UpdatePlatformRendererSubtreeProperties(
      int32_t id, const SubtreeProperty* properties, size_t count);

  // Update platform renderer attributes
  void UpdatePlatformRendererAttributes(int32_t id, jobject prop_bundle);

  void UpdatePlatformRendererExtraData(int32_t id, jobject extra_bundle);

  // Get PlatformRendererAndroid by ID
  PlatformRendererAndroid* GetPlatformRenderer(int32_t id);

  // Register/unregister PlatformRendererAndroid instances
  void RegisterPlatformRenderer(int32_t id, PlatformRendererAndroid* renderer);
  void UnregisterPlatformRenderer(int32_t id);
  fml::RefPtr<PaintImage> CreateImage(
      int32_t id, base::String src, const ImagePaintInfo& paint_info,
      float width, float height, int32_t event_mask,
      bool disable_default_resize,
      std::weak_ptr<NativePaintingCtxPlatformRef> platform_ref);
  bool UpdateImage(int32_t image_key, int32_t id, base::String src,
                   const ImagePaintInfo& paint_info, uint32_t changes,
                   float width, float height, int32_t event_mask);

  void DestroyImage(int32_t id);

  void UpdateTextBundle(int32_t id, intptr_t text_bundle);

  void DestroyTextBundle(int32_t id);

  void FinishTasmOperation(int64_t operation_id);

  void FinishLayoutOperation(int32_t component_id, int64_t operation_id,
                             bool is_first_screen);

  void SetNeedMarkPaintEndTiming(const tasm::PipelineID& pipeline_id);

  void OnNodeReady(const std::vector<int32_t>& ids);

  int32_t GetTagInfo(const std::string& tag_name);

  std::vector<float> GetRootViewLocationOnScreen();
  bool RequestRootFocus(int32_t root_sign, bool focused);
  void ApplyListScrollState(int32_t sign, float scroll_x, float scroll_y,
                            float content_width, float content_height,
                            bool cmp_managed);
  // Returns false while the root view is not attached to a window.
  bool GetRootViewLocationInWindow(float location[2]);
  std::vector<float> GetScreenSize();
  std::vector<float> GetRendererHostScrollOffset(int32_t sign);
  bool IsRendererHostScrollable(int32_t sign);
  PlatformTextEventTargetRegions GetTextEventTargetRegions(
      int32_t text_id,
      const std::vector<PlatformTextEventTargetRange>& target_ranges);
  void InvokeUIMethod(
      int32_t id, const std::string& method, const lepus::Value& params,
      base::MoveOnlyClosure<void, int32_t, const pub::Value&> callback);
  void InvokeUIMethodCallback(int32_t callback_id, int32_t code,
                              const lepus::Value& data);

 private:
  friend class PlatformRendererAndroid;
  void OnPreparationCleared() {
    // Destroy() already clears the count for renderers released afterwards.
    if (!destroyed_) {
      --pending_preparation_count_;
    }
  }

  // Guard all host-dependent JNI routes, including calls bypassing a renderer.
  void EnsureAndroidViewCreated(int32_t id);

  std::shared_ptr<PreparationScheduler> preparation_scheduler_;
  bool destroyed_{false};
  // UI-thread only. Counts registered renderers that still retain a
  // preparation.
  size_t pending_preparation_count_{0};
  std::mutex preparation_mutex_;
  base::android::ScopedWeakGlobalJavaRef<jobject> java_ref_;
#if LYNX_ENABLE_WEB_POSITIONING
  // Reused on the UI thread. Java copies clip origins and retains the paths
  // before the next renderer consumes this buffer.
  base::android::ScopedGlobalJavaRef<jfloatArray> scroll_clips_;
#endif  // LYNX_ENABLE_WEB_POSITIONING
  base::InlineOrderedFlatMap<int32_t, PlatformRendererAndroid*, 64>
      renderer_registry_;
  std::unordered_map<int32_t,
                     base::MoveOnlyClosure<void, int32_t, const pub::Value&>>
      invoke_ui_method_callbacks_;
  int32_t invoke_ui_method_callback_id_{0};
  int32_t GenerateUniqueImageKey() { return ++image_key_; }
  int32_t image_key_{0};
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_UI_WRAPPER_PAINTING_ANDROID_PLATFORM_RENDERER_CONTEXT_H_
