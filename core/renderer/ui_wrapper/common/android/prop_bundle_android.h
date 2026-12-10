// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_COMMON_ANDROID_PROP_BUNDLE_ANDROID_H_
#define CORE_RENDERER_UI_WRAPPER_COMMON_ANDROID_PROP_BUNDLE_ANDROID_H_

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "base/include/fml/memory/ref_ptr.h"
#include "core/base/android/java_only_array.h"
#include "core/base/android/java_only_map.h"
#include "core/public/prop_bundle.h"
#include "core/renderer/tasm/react/android/mapbuffer/compact_array_buffer_builder.h"
#include "core/renderer/tasm/react/android/mapbuffer/map_buffer_builder.h"
#include "core/renderer/ui_wrapper/common/native_prop_bundle.h"

namespace lynx {
namespace tasm {
class PropBundleCreatorAndroid : public PropBundleCreator {
 public:
  fml::RefPtr<PropBundle> CreatePropBundle() override;

  fml::RefPtr<PropBundle> CreatePropBundle(bool use_map_buffer) override;

  fml::RefPtr<PropBundle> CreatePropBundle(bool use_map_buffer,
                                           bool is_native_bundle) override;
};

class PropBundleAndroid : public PropBundle {
 public:
  explicit PropBundleAndroid(
      const std::shared_ptr<base::android::ScopedGlobalJavaRef<jobject>>&
          jni_object);

  explicit PropBundleAndroid(const NativePropBundle& prop_bundle);
  ~PropBundleAndroid() override;
  PropBundleAndroid& operator=(const NativePropBundle& prop_bundle);

  PropBundleAndroid(const PropBundleAndroid&) = delete;
  PropBundleAndroid& operator=(const PropBundleAndroid&) = delete;
  jobject jni_object() { return jni_object_->Get(); }

  lynx::base::android::ScopedLocalJavaRef<jobject> GetProps();
  lynx::base::android::ScopedLocalJavaRef<jobject> GetEventHandlers();
  lynx::base::android::ScopedLocalJavaRef<jobject> GetGestures();

  void SetNullProps(const char* key) override;
  void SetProps(const char* key, uint value) override;
  void SetProps(const char* key, int value) override;
  void SetProps(const char* key, const char* value) override;
  void SetProps(const char* key, bool value) override;
  void SetProps(const char* key, double value) override;
  void SetProps(const char* key, const pub::Value& value) override;
  void SetProps(const pub::Value& value) override;

  void SetProps(const char* key, int64_t value);
  void SetProps(const char* key, uint64_t value);
  void SetProps(const char* key, base::android::JavaOnlyArray* value);
  void SetProps(const char* key, base::android::JavaOnlyMap* value);

  bool Contains(const char* key) const override;

  // styles.
  void SetNullPropsByID(CSSPropertyID id) override;
  void SetPropsByID(CSSPropertyID id, unsigned int value) override;
  void SetPropsByID(CSSPropertyID id, int value) override;
  void SetPropsByID(CSSPropertyID id, const char* value) override;
  void SetPropsByID(CSSPropertyID id, bool value) override;
  void SetPropsByID(CSSPropertyID id, double value) override;
  void SetPropsByID(CSSPropertyID id, const pub::Value& value) override;
  void SetPropsByID(CSSPropertyID id, const uint8_t* data,
                    size_t size) override;
  void SetPropsByID(CSSPropertyID id, const uint32_t* data,
                    size_t size) override;

  fml::RefPtr<PropBundle> ShallowCopy() override;

  void SetEventHandler(const pub::Value& event) override;
  void ResetEventHandler() override;

  void SetGestureDetector(const GestureDetector& detector) override;

  // Enables lock-free concurrent style serialization for finalized bundles
  // shared across async view creation workers and UI fallback. Must be called
  // on the producer thread before dispatching concurrent readers.
  void EnableConcurrentStyleRead() { concurrent_style_read_ = true; }

  // Acquire Styled `ReadableMapBuffer` if `enable_map_buffer_` enabled.
  base::android::ScopedLocalJavaRef<jobject> GetStyleMapBuffer();

  static void AssembleArray(
      base::android::JavaOnlyArray* array, const pub::Value& value,
      std::vector<std::unique_ptr<pub::Value>>* prev_value_vector = nullptr,
      int depth = 0, bool need_handle_null_value = true);

  static void AssembleMap(
      base::android::JavaOnlyMap* map, const char* key, const pub::Value& value,
      std::vector<std::unique_ptr<pub::Value>>* prev_value_vector = nullptr,
      int depth = 0, bool need_handle_null_value = true);

  static void AssembleMapBuffer(lynx::base::android::MapBufferBuilder& builder,
                                uint16_t id, const pub::Value& value);

 private:
  explicit PropBundleAndroid(bool use_map_buffer = false);
  friend class PropBundleCreatorAndroid;

  void CopyIfConst(JNIEnv* env);
  void MarkConst() { is_const_ = true; }

 private:
  std::shared_ptr<base::android::ScopedGlobalJavaRef<jobject>> jni_object_;

  base::android::MapBufferBuilder style_buffer_builder_{};
  // Owned until the bundle is destroyed or assigned new contents.
  std::atomic<const base::android::MapBuffer*> style_map_buffer_{nullptr};

  bool is_const_{false};
  [[maybe_unused]] bool use_map_buffer_{false};
  bool concurrent_style_read_{false};
};

class PropArrayAndroid {
 public:
  PropArrayAndroid();
  PropArrayAndroid(const PropArrayAndroid&) = delete;
  PropArrayAndroid& operator=(const PropArrayAndroid&) = delete;

  void AddProp(int value);
  void AddProp(unsigned int value);
  void AddProp(const char* value);
  void AddProp(bool value);
  void AddProp(double value);

  std::optional<base::android::CompactArrayBuffer> GetArrayBuffer() {
    return ui_operation_batch_builder_->build();
  }

 private:
  std::optional<base::android::CompactArrayBufferBuilder>
      ui_operation_batch_builder_{std::nullopt};
};
}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_UI_WRAPPER_COMMON_ANDROID_PROP_BUNDLE_ANDROID_H_
