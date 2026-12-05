// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/custom_ui_factory.h"

#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/include/log/logging.h"
#include "base/include/platform/harmony/napi_util.h"
#include "core/base/harmony/napi_convert_helper.h"
#include "core/public/lynx_resource_loader.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/custom_event.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_context.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/js_shadow_node.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/shadow_node_owner.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/js_ui_base.h"

namespace lynx::tasm::harmony {
BehaviorContextBinding::BehaviorContextBinding(napi_env env,
                                               LynxContext* context)
    : context_(context->weak_from_this()), env_(env) {}

std::unique_ptr<BehaviorContextBinding> BehaviorContextBinding::Bind(
    napi_env env, napi_value receiver, LynxContext* context) {
  auto binding = std::unique_ptr<BehaviorContextBinding>(
      new BehaviorContextBinding(env, context));
  if (napi_create_reference(env, receiver, 0, &binding->receiver_) != napi_ok) {
    return nullptr;
  }
  if (napi_wrap(
          env, receiver, binding.get(), [](napi_env, void*, void*) {}, nullptr,
          nullptr) != napi_ok) {
    napi_delete_reference(env, std::exchange(binding->receiver_, nullptr));
    return nullptr;
  }
  return binding;
}

std::shared_ptr<LynxContext> BehaviorContextBinding::GetContext(
    napi_env env, napi_value receiver) {
  void* data = nullptr;
  napi_unwrap(env, receiver, &data);
  auto* binding = static_cast<BehaviorContextBinding*>(data);
  return binding && !binding->destroyed_ ? binding->context_.lock() : nullptr;
}

BehaviorContextBinding::~BehaviorContextBinding() {
  if (receiver_) {
    base::NapiHandleScope scope(env_);
    if (auto receiver =
            base::NapiUtil::GetReferenceNapiValue(env_, receiver_)) {
      void* removed = nullptr;
      napi_remove_wrap(env_, receiver, &removed);
    }
    napi_delete_reference(env_, receiver_);
  }
}

namespace {
using base::NapiUtil;

void ClearException(napi_env env) {
  napi_value exception;
  napi_get_and_clear_last_exception(env, &exception);
}

void DeliverResource(napi_env env, napi_value callback,
                     const std::vector<uint8_t>& bytes, int32_t code,
                     std::string_view message) {
  napi_value result = nullptr;
  if (code == 0) {
    void* data = nullptr;
    if (napi_create_arraybuffer(env, bytes.size(), &data, &result) != napi_ok) {
      ClearException(env);
      code = -1;
      message = "Could not allocate a resource buffer.";
    } else if (!bytes.empty()) {
      std::memcpy(data, bytes.data(), bytes.size());
    }
  }
  if (code != 0) {
    napi_create_string_utf8(env, message.data(), message.size(), &result);
  }
  napi_value args[] = {NapiUtil::CreateInt32(env, code), result};
  napi_value undefined = nullptr;
  napi_get_undefined(env, &undefined);
  if (napi_call_function(env, undefined, callback, 2, args, nullptr) !=
      napi_ok) {
    ClearException(env);
    LOGE("Custom behavior resource callback failed");
  }
}

napi_value FetchResource(napi_env env, napi_callback_info info) {
  size_t argc = 3;
  napi_value args[3] = {};
  napi_value receiver = nullptr;
  napi_get_cb_info(env, info, &argc, args, &receiver, nullptr);
  auto context = BehaviorContextBinding::GetContext(env, receiver);
  napi_value accepted = nullptr;
  napi_get_boolean(env, false, &accepted);
  if (!context) return accepted;
  auto loader = context->GetResourceLoader();
  auto runner = context->GetUITaskRunner();
  if (!loader || !runner) return accepted;

  auto type = static_cast<pub::LynxResourceType>(
      NapiUtil::ConvertToInt32(env, args[1]));
  napi_ref context_ref = nullptr;
  napi_ref callback = nullptr;
  napi_create_reference(env, receiver, 0, &context_ref);
  napi_create_reference(env, args[2], 1, &callback);
  loader->LoadResource(
      {NapiUtil::ConvertToString(env, args[0]), type},
      [context_ref, runner, env,
       callback](pub::LynxResourceResponse& response) {
        // Always post to avoid reentrant UI updates.
        runner->PostTask(
            [context_ref, env, callback, bytes = std::move(response.data),
             code = response.err_code, message = std::move(response.err_msg)] {
              base::NapiHandleScope scope(env);
              auto receiver = NapiUtil::GetReferenceNapiValue(env, context_ref);
              auto function = NapiUtil::GetReferenceNapiValue(env, callback);
              napi_delete_reference(env, context_ref);
              napi_delete_reference(env, callback);
              if (function && receiver &&
                  BehaviorContextBinding::GetContext(env, receiver)) {
                DeliverResource(env, function, bytes, code, message);
              }
            });
      });
  napi_get_boolean(env, true, &accepted);
  return accepted;
}

napi_value SendCustomEvent(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value argv[4] = {};
  napi_value receiver = nullptr;
  napi_get_cb_info(env, info, &argc, argv, &receiver, nullptr);
  auto context = BehaviorContextBinding::GetContext(env, receiver);
  if (!context) return nullptr;
  CustomEvent event(NapiUtil::ConvertToInt32(env, argv[0]),
                    NapiUtil::ConvertToString(env, argv[1]),
                    NapiUtil::ConvertToString(env, argv[3]),
                    base::NapiConvertHelper::ConvertToLepusValue(env, argv[2]));
  bool pending = false;
  napi_is_exception_pending(env, &pending);
  if (!pending) context->HandleCustomEvent(event);
  return nullptr;
}

napi_value CreateElement(napi_env env, napi_ref factory,
                         const char* create_context, const char* create,
                         LynxContext* context, int sign, const std::string& tag,
                         std::unique_ptr<BehaviorContextBinding>& binding) {
  napi_value args[3];
  napi_create_string_utf8(env, tag.data(), tag.size(), &args[0]);
  args[1] = NapiUtil::CreateInt32(env, sign);
  napi_create_double(env, context->DevicePixelRatio(), &args[2]);
  napi_value receiver = nullptr;
  if (NapiUtil::InvokeJsMethod(env, factory, create_context, 3, args,
                               &receiver) != napi_ok) {
    ClearException(env);
    LOGE("Custom behavior context creation failed for tag " << tag);
    return nullptr;
  }
  if (!receiver || NapiUtil::NapiIsType(env, receiver, napi_undefined)) {
    return nullptr;
  }

  binding = BehaviorContextBinding::Bind(env, receiver, context);
  if (!binding) {
    return nullptr;
  }

  napi_value argv[] = {args[0], receiver};
  napi_value result = nullptr;
  if (NapiUtil::InvokeJsMethod(env, factory, create, 2, argv, &result) !=
      napi_ok) {
    ClearException(env);
    LOGE("Custom behavior " << create << " failed for tag " << tag);
    return nullptr;
  }
  return result;
}

}  // namespace

void CustomUIFactory::Init(napi_env env, napi_value exports) {
  // Mark layout callbacks that use a Behavior context.
  static char behavior_receiver;
  const napi_property_descriptor methods[] = {
      {"sendNativeEvent", nullptr, SendCustomEvent, nullptr, nullptr, nullptr,
       napi_default, nullptr},
      {"findNativeShadowNode", nullptr, ShadowNodeOwner::FindJSShadowNodeBySign,
       nullptr, nullptr, nullptr, napi_default, &behavior_receiver},
      {"measureNativeLayout", nullptr, ShadowNodeOwner::MeasureLayoutNode,
       nullptr, nullptr, nullptr, napi_default, &behavior_receiver},
      {"alignNativeLayout", nullptr, ShadowNodeOwner::AlignLayoutNode, nullptr,
       nullptr, nullptr, napi_default, &behavior_receiver},
      {"fetchNativeResource", nullptr, FetchResource, nullptr, nullptr, nullptr,
       napi_default, nullptr},
  };
  napi_value ctor = nullptr;
  napi_define_class(
      env, "NativeBehaviorContext", NAPI_AUTO_LENGTH,
      [](napi_env env, napi_callback_info info) -> napi_value {
        napi_value receiver = nullptr;
        napi_get_cb_info(env, info, nullptr, nullptr, &receiver, nullptr);
        return receiver;
      },
      nullptr, std::size(methods), methods, &ctor);
  napi_set_named_property(env, exports, "NativeBehaviorContext", ctor);
}

std::shared_ptr<CustomUIFactory> CustomUIFactory::Create(napi_env env,
                                                         napi_ref args) {
  base::NapiHandleScope scope(env);
  auto object = NapiUtil::GetReferenceNapiValue(env, args);
  napi_value ui_context = nullptr;
  napi_value factory = nullptr;
  napi_get_named_property(env, object, "uiContext", &ui_context);
  if (NapiUtil::InvokeJsMethod(env, object, "createFactory", 0, nullptr,
                               &factory) != napi_ok) {
    ClearException(env);
    return nullptr;
  }
  auto ui_factory = std::shared_ptr<CustomUIFactory>(new CustomUIFactory(env));
  if (napi_create_reference(env, ui_context, 1, &ui_factory->ui_context_) !=
          napi_ok ||
      napi_create_reference(env, factory, 1, &ui_factory->factory_) !=
          napi_ok) {
    return nullptr;
  }
  return ui_factory;
}

CustomUIFactory::~CustomUIFactory() {
  if (factory_) napi_delete_reference(env_, factory_);
  if (ui_context_) napi_delete_reference(env_, ui_context_);
}

void CustomUIFactory::SetEnableSyncXElementRegistry() {
  base::NapiHandleScope scope(env_);
  NapiUtil::InvokeJsMethod(env_, factory_, "setEnableSyncXElementRegistry", 0,
                           nullptr);
}

int CustomUIFactory::GetNodeType(const std::string& tag) const {
  base::NapiHandleScope scope(env_);
  napi_value name, result = nullptr;
  napi_create_string_utf8(env_, tag.data(), tag.size(), &name);
  if (NapiUtil::InvokeJsMethod(env_, factory_, "getNodeType", 1, &name,
                               &result) != napi_ok) {
    ClearException(env_);
    return LayoutNodeType::UNKNOWN;
  }
  return NapiUtil::ConvertToInt32(env_, result);
}

UIBase* CustomUIFactory::CreateUI(LynxContext* context, int sign,
                                  const std::string& tag) {
  auto env = env_;
  base::NapiHandleScope scope(env);
  std::unique_ptr<BehaviorContextBinding> binding;
  auto object = CreateElement(env, factory_, "createUIContext", "create",
                              context, sign, tag, binding);
  if (!object || NapiUtil::NapiIsType(env, object, napi_undefined)) {
    return nullptr;
  }

  napi_value attach_args[] = {
      NapiUtil::GetReferenceNapiValue(env, ui_context_),
      NapiUtil::CreatePtrArray(env, reinterpret_cast<uintptr_t>(context))};
  auto status = NapiUtil::InvokeJsMethod(env, object, "attachToNative", 2,
                                         attach_args, nullptr);
  // attachToNative can throw after setting nativeUI.
  if (status != napi_ok) ClearException(env);
  napi_value native_ui = nullptr;
  napi_get_named_property(env, object, "nativeUI", &native_ui);
  auto* ui = JSUIBase::Unwrap(env, native_ui);
  std::unique_ptr<UIBase> owned(ui);
  if (status == napi_ok && ui &&
      NapiUtil::InvokeJsMethod(env, object, "onCreate", 0, nullptr) ==
          napi_ok) {
    ui->SetBehaviorContext(std::move(binding));
    return owned.release();
  }

  ClearException(env);
  binding.reset();
  if (!owned) {
    NapiUtil::InvokeJsMethod(env, object, "dispose", 0, nullptr, nullptr);
  }
  owned.reset();
  ClearException(env);
  LOGE("Custom behavior initialization failed for tag " << tag);
  return nullptr;
}

ShadowNode* CustomUIFactory::CreateShadowNode(LynxContext* context, int sign,
                                              const std::string& tag) {
  base::NapiHandleScope scope(env_);
  std::unique_ptr<BehaviorContextBinding> binding;
  auto object = CreateElement(env_, factory_, "createShadowContext",
                              "createShadowNode", context, sign, tag, binding);
  if (!object || NapiUtil::NapiIsType(env_, object, napi_undefined)) {
    return nullptr;
  }
  auto status =
      NapiUtil::InvokeJsMethod(env_, object, "createNativeNode", 0, nullptr);
  if (status != napi_ok) {
    ClearException(env_);
    LOGE("Custom shadow node initialization failed for tag " << tag);
  }
  napi_value native_node = nullptr;
  napi_get_named_property(env_, object, "nativeShadowNode", &native_node);
  auto* node = JSShadowNode::Unwrap(env_, native_node);
  if (status == napi_ok && node) {
    node->SetVirtual(GetNodeType(tag) & LayoutNodeType::VIRTUAL);
    node->SetBehaviorContext(std::move(binding));
    return node;
  }
  binding.reset();
  if (node) {
    auto owned = fml::AdoptRef(node);
    owned->MarkDestroyed();
    owned->Destroy();
  }
  return nullptr;
}

void CustomUIFactory::CreateNodeContent(UIBase* ui) {
  base::NapiHandleScope scope(env_);
  napi_value object = nullptr;
  if (NapiUtil::InvokeJsMethod(env_, factory_, "createNativeContent", 0,
                               nullptr, &object) != napi_ok) {
    ClearException(env_);
    LOGE("Custom behavior factory failed to create node content");
    return;
  }
  NativeNodeContent* content = nullptr;
  napi_unwrap(env_, object, reinterpret_cast<void**>(&content));
  if (content) ui->AttachToNodeContent(content);
}

}  // namespace lynx::tasm::harmony
