// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/capi_module/lynx_capi_module.h"

#include <atomic>
#include <memory>
#include <string_view>
#include <utility>

#include "base/include/value/array.h"
#include "base/include/value/base_value.h"
#include "core/value_wrapper/value_impl_lepus.h"
#include "core/value_wrapper/value_wrapper_utils.h"
#include "platform/embedder/lynx_view_builder_priv.h"

namespace lynx {
namespace embedder {
class LynxCapiModule;
}  // namespace embedder
}  // namespace lynx

struct lynx_native_module_callback_t {
  std::atomic<uint32_t> reference_count{1};
  std::atomic<bool> invoked{false};
  std::shared_ptr<lynx::runtime::LynxModuleCallback> callback;
  std::weak_ptr<lynx::embedder::LynxCapiModule> module;
};

namespace lynx {
namespace embedder {
namespace {

struct ScopedCallbackDescriptors {
  std::unique_ptr<lynx_capi_module_callback_t[]> entries;
  size_t size = 0;

  ~ScopedCallbackDescriptors() {
    for (size_t i = 0; i < size; ++i) {
      lynx_native_module_callback_release(entries[i].callback);
    }
  }
};

}  // namespace

class LynxCapiModule final
    : public runtime::LynxNativeModule,
      public std::enable_shared_from_this<LynxCapiModule> {
 public:
  LynxCapiModule(std::string name,
                 std::shared_ptr<LynxCapiModuleRegistry> registry,
                 std::shared_ptr<const runtime::NativeModuleMethods> methods,
                 bool is_mts)
      : name_(std::move(name)),
        registry_(std::move(registry)),
        method_list_(std::move(methods)),
        is_mts_(is_mts) {}

  const runtime::NativeModuleMethods& GetMethodList() const override {
    return *method_list_;
  }

  void Destroy() override { active_.store(false, std::memory_order_release); }

  bool IsActive() const {
    return active_.load(std::memory_order_acquire) && registry_->IsActive();
  }

  bool InvokeCallback(
      const std::shared_ptr<runtime::LynxModuleCallback>& callback,
      lepus::Value args) {
    auto delegate = delegate_.lock();
    if (!delegate || !IsActive()) {
      return false;
    }
    delegate->InvokeCallback(callback, [module = weak_from_this(), callback,
                                        args = std::move(args)]() mutable {
      auto owner = module.lock();
      if (!owner || !owner->IsActive()) {
        return false;
      }
      callback->SetArgs(std::make_unique<pub::ValueImplLepus>(std::move(args)));
      return true;
    });
    return true;
  }

  base::expected<std::unique_ptr<pub::Value>, std::string> InvokeMethod(
      const std::string& method_name, std::unique_ptr<pub::Value> args,
      size_t count, const runtime::CallbackMap& callbacks) override {
    auto error = [this, &method_name](std::string_view reason) {
      std::string message(name_);
      message.append(".").append(method_name).append(": ").append(reason);
      return base::unexpected(std::move(message));
    };
    auto registration = registry_->GetModule(name_);
    if (!active_.load(std::memory_order_acquire) || !registration) {
      return error("module has been detached.");
    }
    if (method_list_->find(method_name) == method_list_->end()) {
      return error("method is not registered.");
    }
    if (!args || !args->IsArray() ||
        static_cast<size_t>(args->Length()) != count) {
      return error("invalid argument array.");
    }
    // Both runtime adapters build this array with PubValueFactoryDefault.
    auto source = pub::ValueUtils::ConvertValueToLepusValue(*args);
    source.ToLepusValue();
    // The host borrows these representations from source during invoke().
    auto arguments = count ? std::make_unique<lynx_value[]>(count) : nullptr;
    const auto array = source.Array();
    for (size_t index = 0; index < count; ++index) {
      arguments[index] = array->get(index).value();
    }

    ScopedCallbackDescriptors descriptors;
    if (!callbacks.empty()) {
      descriptors.entries =
          std::make_unique<lynx_capi_module_callback_t[]>(callbacks.size());
    }
    for (const auto& [index, callback] : callbacks) {
      descriptors.entries[descriptors.size++] = {
          .argument_index = static_cast<size_t>(index),
          .callback = new lynx_native_module_callback_t{
              .callback = callback, .module = weak_from_this()}};
    }

    lynx_value raw_result{};
    raw_result.type = lynx_value_undefined;
    // Holding registration keeps opaque alive through concurrent Detach().
    const int32_t status = registration->invoke(
        registration->opaque, is_mts_, method_name.c_str(), arguments.get(),
        count, descriptors.entries.get(), descriptors.size, &raw_result);
    // Adopt the returned reference on both success and failure.
    lepus::Value result(nullptr, std::move(raw_result));
    if (status != LYNX_CAPI_MODULE_SUCCESS) {
      return error(std::string("native invocation failed (")
                       .append(std::to_string(status))
                       .append(")."));
    }
    return std::make_unique<pub::ValueImplLepus>(std::move(result));
  }

 private:
  const std::string name_;
  const std::shared_ptr<LynxCapiModuleRegistry> registry_;
  const std::shared_ptr<const runtime::NativeModuleMethods> method_list_;
  const bool is_mts_;
  std::atomic<bool> active_{true};
};

LynxCapiModuleRegistration::~LynxCapiModuleRegistration() {
  if (finalizer) {
    finalizer(opaque);
  }
}

LynxCapiModuleRegistry::LynxCapiModuleRegistry(LynxCapiModuleMap modules)
    : modules_(std::move(modules)) {}

LynxCapiModuleRegistry::~LynxCapiModuleRegistry() { Detach(); }

std::shared_ptr<LynxCapiModuleRegistration> LynxCapiModuleRegistry::GetModule(
    const std::string& name) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto module = modules_.find(name);
  return module == modules_.end() ? nullptr : module->second;
}

bool LynxCapiModuleRegistry::IsActive() {
  std::lock_guard<std::mutex> lock(mutex_);
  return !modules_.empty();
}

void LynxCapiModuleRegistry::Detach() {
  LynxCapiModuleMap modules;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    modules.swap(modules_);
  }
  // Registrations and their user finalizers are released outside the lock.
}

std::shared_ptr<runtime::LynxNativeModule> LynxCapiModuleFactory::CreateModule(
    const std::string& name) {
  auto registration = registry_->GetModule(name);
  if (!registration) {
    return nullptr;
  }
  return std::make_shared<LynxCapiModule>(name, registry_,
                                          registration->methods, is_mts_);
}

}  // namespace embedder
}  // namespace lynx

LYNX_EXTERN_C int32_t lynx_view_builder_register_capi_module(
    lynx_view_builder_t* builder, const char* name,
    const lynx_capi_module_method_t* methods, size_t method_count,
    lynx_capi_module_invoke invoke, void* opaque,
    lynx_capi_module_finalizer finalizer) {
  if (!builder || !name || !name[0] || !methods || !method_count || !invoke) {
    return LYNX_CAPI_MODULE_ERROR;
  }
  auto method_list = std::make_shared<lynx::runtime::NativeModuleMethods>();
  for (size_t index = 0; index < method_count; ++index) {
    const auto& method = methods[index];
    if (!method.name || !method.name[0] ||
        !method_list
             ->emplace(method.name, lynx::runtime::NativeModuleMethod(
                                        method.name, method.argument_count))
             .second) {
      return LYNX_CAPI_MODULE_ERROR;
    }
  }
  auto registration =
      std::make_shared<lynx::embedder::LynxCapiModuleRegistration>();
  registration->methods = std::move(method_list);
  registration->invoke = invoke;
  registration->opaque = opaque;
  registration->finalizer = finalizer;
  builder->capi_modules.insert_or_assign(name, std::move(registration));
  return LYNX_CAPI_MODULE_SUCCESS;
}

LYNX_EXTERN_C void lynx_native_module_callback_retain(
    lynx_native_module_callback_t* callback) {
  if (callback) {
    callback->reference_count.fetch_add(1, std::memory_order_relaxed);
  }
}

LYNX_EXTERN_C void lynx_native_module_callback_release(
    lynx_native_module_callback_t* callback) {
  if (callback &&
      callback->reference_count.fetch_sub(1, std::memory_order_acq_rel) == 1) {
    delete callback;
  }
}

LYNX_EXTERN_C int lynx_native_module_callback_invoke(
    lynx_native_module_callback_t* callback, const lynx_value* arguments,
    size_t argument_count) {
  if (!callback || (!arguments && argument_count)) {
    return 0;
  }
  auto module = callback->module.lock();
  if (!module || !module->IsActive()) {
    return 0;
  }
  if (callback->invoked.exchange(true, std::memory_order_acq_rel)) {
    return 0;
  }
  auto array = lynx::lepus::CArray::Create();
  array->reserve(argument_count);
  for (size_t index = 0; index < argument_count; ++index) {
    array->emplace_back(nullptr, arguments[index]);
  }
  return module->InvokeCallback(callback->callback,
                                lynx::lepus::Value(std::move(array)));
}
