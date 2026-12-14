// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/android/devtool_platform_android.h"

#include <sys/system_properties.h>

#include "core/base/android/jni_helper.h"
#include "devtool/base_devtool/native/public/devtool_status.h"
#include "devtool/lynx_devtool/agent/android/android_input_event_target.h"
#include "devtool/lynx_devtool/agent/inspector_util.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator.h"
#include "devtool/lynx_devtool/base/screen_metadata.h"
#include "devtool/lynx_devtool/js_debug/js/inspector_java_script_debugger_impl.h"
#include "platform/android/lynx_devtool/src/main/jni/gen/DevToolPlatformAndroidDelegate_jni.h"
#include "platform/android/lynx_devtool/src/main/jni/gen/DevToolPlatformAndroidDelegate_register_jni.h"

namespace lynx {
namespace devtool {
namespace jni {

bool RegisterJNIForDevToolPlatformAndroidDelegate(JNIEnv* env) {
  return RegisterNativesImpl(env);
}

}  // namespace jni
}  // namespace devtool
}  // namespace lynx

jlong CreateDevToolPlatformFacade(JNIEnv* env, jobject jcaller) {
  auto* ptr = new lynx::devtool::DevToolPlatformAndroid(env, jcaller);
  auto* sp_ptr =
      new std::shared_ptr<lynx::devtool::DevToolPlatformAndroid>(ptr);
  return reinterpret_cast<jlong>(sp_ptr);
}

void DestroyDevToolPlatformFacade(JNIEnv* env, jobject jcaller,
                                  jlong facadePtr) {
  auto* sp_ptr =
      reinterpret_cast<std::shared_ptr<lynx::devtool::DevToolPlatformAndroid>*>(
          facadePtr);
  (*sp_ptr)->Destroy();
  delete sp_ptr;
}

void FlushConsoleMessages(JNIEnv* env, jobject jcaller, jlong facadePtr) {
  auto platform_facade = *reinterpret_cast<
      std::shared_ptr<lynx::devtool::DevToolPlatformAndroid>*>(facadePtr);
  auto debugger = platform_facade->GetJSDebugger().lock();
  CHECK_NULL_AND_LOG_RETURN(debugger, "js debug: debugger is null");
  debugger->FlushConsoleMessages();
}

void GetConsoleObject(JNIEnv* env, jobject jcaller, jlong facadePtr,
                      jstring objectId, jboolean needStringify,
                      jint callbackId) {
  auto platform_facade = *reinterpret_cast<
      std::shared_ptr<lynx::devtool::DevToolPlatformAndroid>*>(facadePtr);
  auto debugger = platform_facade->GetJSDebugger().lock();
  CHECK_NULL_AND_LOG_RETURN(debugger, "js debug: debugger is null");
  debugger->GetConsoleObject(
      lynx::base::android::JNIConvertHelper::ConvertToString(env, objectId),
      needStringify, callbackId);
}

void SendPageScreencastFrameEvent(JNIEnv* env, jobject jcaller, jlong facadePtr,
                                  jstring data, jfloat offsetTop,
                                  jfloat pageScaleFactor, jfloat deviceWidth,
                                  jfloat deviceHeight, jfloat scrollOffsetX,
                                  jfloat scrollOffsetY, jfloat timestamp) {
  auto platform_facade = *reinterpret_cast<
      std::shared_ptr<lynx::devtool::DevToolPlatformAndroid>*>(facadePtr);
  std::shared_ptr<lynx::devtool::ScreenMetadata> metadata =
      std::make_shared<lynx::devtool::ScreenMetadata>();
  metadata->offset_top_ = offsetTop;
  metadata->page_scale_factor_ = pageScaleFactor;
  metadata->device_width_ = deviceWidth;
  metadata->device_height_ = deviceHeight;
  metadata->scroll_off_set_x_ = scrollOffsetX;
  metadata->scroll_off_set_y_ = scrollOffsetY;
  metadata->timestamp_ = timestamp;
  platform_facade->SendPageScreencastFrameEvent(
      lynx::base::android::JNIConvertHelper::ConvertToString(env, data),
      metadata);
}

void SendOptimizedScreencastFrameEvent(JNIEnv* env, jobject jcaller,
                                       jlong facadePtr, jstring data,
                                       jfloat deviceWidth, jfloat deviceHeight,
                                       jdouble timestamp, jintArray frame) {
  jint values[8];
  env->GetIntArrayRegion(frame, 0, 8, values);
  auto platform_facade = *reinterpret_cast<
      std::shared_ptr<lynx::devtool::DevToolPlatformAndroid>*>(facadePtr);
  auto metadata = std::make_shared<lynx::devtool::ScreenMetadata>();
  metadata->device_width_ = deviceWidth;
  metadata->device_height_ = deviceHeight;
  metadata->capture_timestamp_ = timestamp;
  metadata->frame_id_ = values[0];
  metadata->base_frame_id_ = values[1];
  metadata->full_width_ = values[2];
  metadata->full_height_ = values[3];
  metadata->frame_x_ = values[4];
  metadata->frame_y_ = values[5];
  metadata->frame_width_ = values[6];
  metadata->frame_height_ = values[7];
  platform_facade->SendPageScreencastFrameEvent(
      lynx::base::android::JNIConvertHelper::ConvertToString(env, data),
      metadata);
}

void DispatchScreencastVisibilityChanged(JNIEnv* env, jobject jcaller,
                                         jlong facadePtr, jboolean status) {
  auto platform_facade = *reinterpret_cast<
      std::shared_ptr<lynx::devtool::DevToolPlatformAndroid>*>(facadePtr);
  platform_facade->SendPageScreencastVisibilityChangedEvent(status);
}

void SendLynxScreenshotCapturedEvent(JNIEnv* env, jobject jcaller,
                                     jlong facadePtr, jstring data) {
  auto platform_facade = *reinterpret_cast<
      std::shared_ptr<lynx::devtool::DevToolPlatformAndroid>*>(facadePtr);
  platform_facade->SendLynxScreenshotCapturedEvent(
      lynx::base::android::JNIConvertHelper::ConvertToString(env, data));
}

void SendConsoleEvent(JNIEnv* env, jobject jcaller, jlong facadePtr,
                      jstring text, jint level, jlong timestamp) {
  auto platform_facade = *reinterpret_cast<
      std::shared_ptr<lynx::devtool::DevToolPlatformAndroid>*>(facadePtr);
  platform_facade->SendConsoleEvent(
      {lynx::base::android::JNIConvertHelper::ConvertToString(env, text), level,
       timestamp});
}

void SendLayerTreeDidChangeEvent(JNIEnv* env, jobject jcaller,
                                 jlong facadePtr) {
  auto platform_facade = *reinterpret_cast<
      std::shared_ptr<lynx::devtool::DevToolPlatformAndroid>*>(facadePtr);
  platform_facade->SendLayerTreeDidChangeEvent();
}

jstring GetLepusDebugInfoUrl(JNIEnv* env, jobject jcaller, jlong facadePtr,
                             jstring fileName) {
  auto platform_facade = *reinterpret_cast<
      std::shared_ptr<lynx::devtool::DevToolPlatformAndroid>*>(facadePtr);
  std::string url = platform_facade->GetLepusDebugInfoUrl(
      lynx::base::android::JNIConvertHelper::ConvertToString(env, fileName));
  return env->NewStringUTF(url.c_str());  // NOLINT
}

void SendCDPEvent(JNIEnv* env, jobject jcaller, jlong facadePtr,
                  jstring message) {
  auto platform_facade = *reinterpret_cast<
      std::shared_ptr<lynx::devtool::DevToolPlatformAndroid>*>(facadePtr);
  platform_facade->SendCDPEvent(
      lynx::base::android::JNIConvertHelper::ConvertToString(env, message));
}

namespace lynx {
namespace devtool {
namespace {

bool InjectPointerEventToJava(JNIEnv* env, jobject delegate, jint type,
                              jintArray pointer_ids, jfloatArray xs,
                              jfloatArray ys, jint action_pointer_id,
                              jfloat delta_x, jfloat delta_y, jint modifiers,
                              jlong timestamp_us) {
  return Java_DevToolPlatformAndroidDelegate_injectPointerEvent(
             env, delegate, type, pointer_ids, xs, ys, action_pointer_id,
             delta_x, delta_y, modifiers, timestamp_us) == JNI_TRUE;
}

}  // namespace

DevToolPlatformAndroid::DevToolPlatformAndroid(JNIEnv* env, jobject owner)
    : weak_android_delegate_(env, owner) {
  input_event_target_ = std::make_shared<input::AndroidInputEventTarget>(
      env, owner, &InjectPointerEventToJava);
}

int DevToolPlatformAndroid::FindNodeIdForLocation(
    float x, float y, std::string screen_shot_mode) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return 0;
  }
  auto jni_mode = lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(
      env, screen_shot_mode);
  return Java_DevToolPlatformAndroidDelegate_findNodeIdForLocationFromUI(
      env, ref.Get(), x, y, jni_mode.Get());
}

std::string DevToolPlatformAndroid::GetDebugInfoByUrl(const std::string& url) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  auto jni_url =
      lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, url);
  auto jni_debug_info = Java_DevToolPlatformAndroidDelegate_getDebugInfoByUrl(
      env, weak_android_delegate_.Get(), jni_url.Get());
  return lynx::base::android::JNIConvertHelper::ConvertToString(
      env, jni_debug_info.Get());
}

void DevToolPlatformAndroid::ScrollIntoView(int node_id) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return;
  }
  return Java_DevToolPlatformAndroidDelegate_scrollIntoViewFromUI(
      env, ref.Get(), node_id);
}

std::vector<float> DevToolPlatformAndroid::GetRectToWindow() const {
  std::vector<float> res;
  base::android::ScopedLocalJavaRef<jobject> local_ref(weak_android_delegate_);
  if (local_ref.IsNull()) {
    return res;
  }

  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jfloatArray> result =
      Java_DevToolPlatformAndroidDelegate_getRectToWindow(
          env, weak_android_delegate_.Get());
  jsize size = env->GetArrayLength(result.Get());
  jfloat* arr = env->GetFloatArrayElements(result.Get(), nullptr);
  for (auto i = 0; i < size; i++) {
    res.push_back(arr[i]);
  }
  env->ReleaseFloatArrayElements(result.Get(), arr, 0);
  return res;
}

std::string DevToolPlatformAndroid::GetLynxVersion() const {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  auto lynx_version = Java_DevToolPlatformAndroidDelegate_getLynxVersion(env);
  return lynx::base::android::JNIConvertHelper::ConvertToString(
      env, lynx_version.Get());
}

void DevToolPlatformAndroid::SetDevToolSwitch(const std::string& key,
                                              bool value) {
  // Deprecated since 3.8
}

bool DevToolPlatformAndroid::EmulateTouch(
    std::shared_ptr<lynx::devtool::MouseEvent> input) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    LOGW("Touch emulation ignored because the Android delegate is unavailable");
    return false;
  }
  int x = input->x_;
  int y = input->y_;
  lynx::base::android::ScopedLocalJavaRef<jstring> type =
      lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(
          env, input->type_);
  float deltaX = input->delta_x_;
  float deltaY = input->delta_y_;
  lynx::base::android::ScopedLocalJavaRef<jstring> button =
      lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(
          env, input->button_);

  return Java_DevToolPlatformAndroidDelegate_emulateTouch(
      env, ref.Get(), type.Get(), x, y, deltaX, deltaY, button.Get());
}

bool DevToolPlatformAndroid::ConvertLegacyTouchPoint(double& x, double& y) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return false;
  }
  auto point = Java_DevToolPlatformAndroidDelegate_convertLegacyTouchPoint(
      env, ref.Get(), x, y);
  if (point.IsNull() || env->GetArrayLength(point.Get()) != 2) {
    return false;
  }
  jdouble coordinates[2];
  env->GetDoubleArrayRegion(point.Get(), 0, 2, coordinates);
  x = coordinates[0];
  y = coordinates[1];
  return true;
}

void DevToolPlatformAndroid::Focus(int node_id) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return;
  }
  Java_DevToolPlatformAndroidDelegate_focus(env, ref.Get(), node_id);
}

void DevToolPlatformAndroid::InsertText(const std::string& text) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return;
  }
  lynx::base::android::ScopedLocalJavaRef<jstring> jni_text =
      lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, text);
  Java_DevToolPlatformAndroidDelegate_insertText(env, ref.Get(),
                                                 jni_text.Get());
}

void DevToolPlatformAndroid::OnConsoleMessage(const std::string& message) {
  std::lock_guard<std::mutex> lock(mutex_);
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (!env->IsSameObject(ref.Get(), nullptr)) {
    auto jni_msg = lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(
        env, message);
    Java_DevToolPlatformAndroidDelegate_onConsoleMessage(env, ref.Get(),
                                                         jni_msg.Get());
  }
}

void DevToolPlatformAndroid::OnConsoleObject(const std::string& detail,
                                             int callback_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (!env->IsSameObject(ref.Get(), nullptr)) {
    auto jni_detail =
        lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(env,
                                                                     detail);
    Java_DevToolPlatformAndroidDelegate_onConsoleObject(
        env, ref.Get(), jni_detail.Get(), callback_id);
  }
}

std::string DevToolPlatformAndroid::GetLepusDebugInfo(const std::string& url) {
  std::lock_guard<std::mutex> lock(mutex_);
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (!env->IsSameObject(ref.Get(), nullptr)) {
    auto jni_url =
        lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, url);
    auto jni_debug_info = Java_DevToolPlatformAndroidDelegate_getLepusDebugInfo(
        env, ref.Get(), jni_url.Get());
    return lynx::base::android::JNIConvertHelper::ConvertToString(
        env, jni_debug_info.Get());
  }
  return "";
}

// OnConsoleObject and OnConsoleMessage are called from the JS thread, and
// Destroy is called from the UI thread, so we need to lock in these functions
// and reset weak_android_delegate_ when destroying.
void DevToolPlatformAndroid::Destroy() {
  std::lock_guard<std::mutex> lock(mutex_);
  input_event_target_ = nullptr;
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  weak_android_delegate_.Reset(env, nullptr);
}

void DevToolPlatformAndroid::StartScreenCast(ScreenshotRequest request) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return;
  }
  std::string mode = lynx::devtool::DevToolStatus::GetInstance().GetStatus(
      lynx::devtool::DevToolStatus::kDevToolStatusKeyScreenShotMode,
      lynx::devtool::DevToolStatus::SCREENSHOT_MODE_FULLSCREEN);
  auto jni_mode =
      lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, mode);
  auto jni_format =
      lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(
          env, request.format_);
  Java_DevToolPlatformAndroidDelegate_startCasting(
      env, ref.Get(), request.quality_, request.max_width_, request.max_height_,
      jni_mode.Get(), jni_format.Get(), request.enable_better_screencast_,
      request.enable_jpeg_delta_);
}

void DevToolPlatformAndroid::StopScreenCast() {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return;
  }
  Java_DevToolPlatformAndroidDelegate_stopCasting(env, ref.Get());
}

void DevToolPlatformAndroid::GetLynxScreenShot() {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return;
  }
  Java_DevToolPlatformAndroidDelegate_sendCardPreview(env, ref.Get());
}

void DevToolPlatformAndroid::OnAckReceived() {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return;
  }
  Java_DevToolPlatformAndroidDelegate_onAckReceived(env, ref.Get());
}

void DevToolPlatformAndroid::OnScreencastFrameAck(int frame_id,
                                                  bool frame_applied) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (!ref.IsNull()) {
    Java_DevToolPlatformAndroidDelegate_onScreencastFrameAck(
        env, ref.Get(), frame_id, frame_applied);
  }
}

void DevToolPlatformAndroid::OnReceiveTemplateFragment(const std::string& data,
                                                       bool eof) {
  std::lock_guard<std::mutex> lock(mutex_);
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (!env->IsSameObject(ref.Get(), nullptr)) {
    auto jni_data =
        lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, data);
    Java_DevToolPlatformAndroidDelegate_onReceiveTemplateFragment(
        env, ref.Get(), jni_data.Get(), eof);
  }
}

std::vector<int32_t> DevToolPlatformAndroid::GetViewLocationOnScreen() const {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  std::vector<int32_t> res;
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return res;
  }
  lynx::base::android::ScopedLocalJavaRef<jintArray> result =
      Java_DevToolPlatformAndroidDelegate_getViewLocationOnScreen(env,
                                                                  ref.Get());
  jsize size = env->GetArrayLength(result.Get());
  jint* arr = env->GetIntArrayElements(result.Get(), JNI_FALSE);
  for (auto i = 0; i < size; i++) {
    res.push_back(arr[i]);
  }
  env->ReleaseIntArrayElements(result.Get(), arr, 0);
  return res;
}

void DevToolPlatformAndroid::SendEventToVM(const std::string& vm_type,
                                           const std::string& event_name,
                                           const std::string& data) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return;
  }
  auto j_vm_type = lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(
      env, vm_type);
  auto j_event_name =
      lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(env,
                                                                   event_name);
  auto j_data =
      lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, data);
  Java_DevToolPlatformAndroidDelegate_sendEventToVM(
      env, ref.Get(), j_vm_type.Get(), j_event_name.Get(), j_data.Get());
}

lynx::lepus::Value* DevToolPlatformAndroid::GetLepusValueFromTemplateData() {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return nullptr;
  }
  jlong template_data_ptr =
      Java_DevToolPlatformAndroidDelegate_getTemplateDataPtr(env, ref.Get());
  if (template_data_ptr != 0) {
    return reinterpret_cast<lynx::lepus::Value*>(template_data_ptr);
  }
  return nullptr;
}

std::string DevToolPlatformAndroid::GetTemplateJsInfo(int32_t offset,
                                                      int32_t size) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return std::string();
  }
  auto template_js = Java_DevToolPlatformAndroidDelegate_getTemplateJsInfo(
      env, ref.Get(), offset, size);
  return lynx::base::android::JNIConvertHelper::ConvertToString(
      env, template_js.Get());
}

std::string DevToolPlatformAndroid::GetUINodeInfo(int id) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return std::string();
  }
  auto ui_node_info =
      Java_DevToolPlatformAndroidDelegate_getUINodeInfo(env, ref.Get(), id);
  return lynx::base::android::JNIConvertHelper::ConvertToString(
      env, ui_node_info.Get());
}

std::string DevToolPlatformAndroid::GetLynxUITree() {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return std::string();
  }
  auto lynx_ui_tree =
      Java_DevToolPlatformAndroidDelegate_getLynxUITree(env, ref.Get());
  return lynx::base::android::JNIConvertHelper::ConvertToString(
      env, lynx_ui_tree.Get());
}

int DevToolPlatformAndroid::SetUIStyle(int id, std::string name,
                                       std::string content) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return -1;
  }
  auto jni_name =
      lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, name);
  auto jni_content =
      lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(env,
                                                                   content);
  return Java_DevToolPlatformAndroidDelegate_setUIStyle(
      env, ref.Get(), id, jni_name.Get(), jni_content.Get());
}

void DevToolPlatformAndroid::SetPaintingContextRef(
    const std::shared_ptr<tasm::PaintingCtxPlatformRef>& platform_ref) {
  SetNativePaintingContextRef(platform_ref);
}

bool DevToolPlatformAndroid::SupportsOverlayBoxModel() const { return true; }

std::vector<float> DevToolPlatformAndroid::GetTransformValue(
    int id, const std::vector<float>& pad_border_margin_layout) {
  std::vector<float> res;
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return res;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  base::android::ScopedLocalJavaRef<jfloatArray> j_pad_border_margin_layout(
      env, env->NewFloatArray(pad_border_margin_layout.size()));
  env->SetFloatArrayRegion(j_pad_border_margin_layout.Get(), 0,
                           pad_border_margin_layout.size(),
                           &pad_border_margin_layout[0]);
  base::android::ScopedLocalJavaRef<jfloatArray> result =
      Java_DevToolPlatformAndroidDelegate_getTransformValue(
          env, ref.Get(), id, j_pad_border_margin_layout.Get());
  jsize size = env->GetArrayLength(result.Get());
  jfloat* arr = env->GetFloatArrayElements(result.Get(), nullptr);
  for (auto i = 0; i < size; i++) {
    res.push_back(arr[i]);
  }
  env->ReleaseFloatArrayElements(result.Get(), arr, 0);
  return res;
}

void DevToolPlatformAndroid::PageReload(bool ignore_cache,
                                        const std::string& template_binary,
                                        const std::string& reload_url,
                                        bool from_template_fragments,
                                        int32_t template_size) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return;
  }
  auto jni_data = lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(
      env, template_binary);
  auto jni_reload_url =
      lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(env,
                                                                   reload_url);
  Java_DevToolPlatformAndroidDelegate_pageReload(
      env, ref.Get(), ignore_cache, jni_data.Get(), from_template_fragments,
      template_size, jni_reload_url.Get());
}

void DevToolPlatformAndroid::Navigate(const std::string& url) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jobject> ref(weak_android_delegate_);
  if (ref.IsNull()) {
    return;
  }
  auto jni_url =
      lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, url);
  Java_DevToolPlatformAndroidDelegate_navigate(env, ref.Get(), jni_url.Get());
}

}  // namespace devtool
}  // namespace lynx
