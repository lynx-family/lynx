// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/lepus/bindings/resource/response_handler_in_lepus.h"

#include <memory>
#include <string>
#include <utility>

#include "core/runtime/common/bindings/event/runtime_constants.h"
#include "core/runtime/common/bindings/resource/response_promise.h"
#include "core/runtime/js/bindings/js_app.h"
#include "core/runtime/lepusng/jsvalue_helper.h"

namespace lynx {
namespace tasm {

ResponseHandlerInLepus::ResponseHandlerInLepus(
    runtime::ResponseHandlerProxy::Delegate& delegate, const std::string& url,
    const std::shared_ptr<runtime::ResponsePromise<tasm::BundleResourceInfo>>&
        promise)
    : runtime::ResponseHandlerProxy(delegate, url, promise) {}

lepus::Value ResponseHandlerInLepus::GetBindingObject(
    runtime::MTSRuntime* context,
    fml::RefPtr<tasm::ResponseHandlerInLepus>& handler) {
  return Utils::CreateResponseHandler(context, lepus::Value(handler));
}

ResponseHandlerInLepus*
ResponseHandlerInLepus::GetResponseHandlerFromLepusValue(
    const lepus::Value& binding_object) {
  if (!binding_object.IsObject()) {
    return nullptr;
  }

  auto context_proxy_property = binding_object.GetProperty(
      BASE_STATIC_STRING(runtime::kInnerRuntimeProxy));
  if (!context_proxy_property.IsRefCounted()) {
    return nullptr;
  }

  ResponseHandlerInLepus* handler_proxy =
      fml::static_ref_ptr_cast<ResponseHandlerInLepus>(
          context_proxy_property.RefCounted())
          .get();
  return handler_proxy;
}

void ResponseHandlerInLepus::AddResourceListener(
    base::MoveOnlyClosure<void, tasm::BundleResourceInfo> closure) {
  // Resolve the delegate on MTS. Resource completion may outlive it.
  if (auto dispatch = delegate_.GetResponseDispatcher()) {
    promise_->AddCallback(
        [dispatch = std::move(dispatch),
         closure = std::move(closure)](tasm::BundleResourceInfo info) mutable {
          dispatch(
              [info = std::move(info), closure = std::move(closure)]() mutable {
                closure(std::move(info));
              });
        });
  }
}

}  // namespace tasm
}  // namespace lynx
