// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/lynx_view_builder_priv.h"

// Include Harmony N-API after the builder's portable N-API headers.
#include <napi/native_api.h>

#include <cstdint>
#include <memory>

#include "core/runtime/js/bindings/modules/harmony/module_factory_harmony.h"
#include "platform/embedder/public/capi/lynx_view_harmony_capi.h"

struct lynx_harmony_module_registry_t {
  napi_env env;
  napi_ref module_manager_ref;
  napi_ref get_module_ref;
  lynx_view_builder_t::PlatformModuleFactories factories;

  ~lynx_harmony_module_registry_t() {
    napi_delete_reference(env, module_manager_ref);
    napi_delete_reference(env, get_module_ref);
  }
};

namespace {

constexpr uint32_t kHarmonyModuleArgsSize = 5;

bool ReadHarmonyModuleArgs(napi_env env, void* args,
                           napi_value (&result)[kHarmonyModuleArgsSize]) {
  auto value = static_cast<napi_value>(args);
  bool is_array;
  uint32_t length;
  if (napi_is_array(env, value, &is_array) != napi_ok || !is_array ||
      napi_get_array_length(env, value, &length) != napi_ok ||
      length != kHarmonyModuleArgsSize) {
    return false;
  }
  for (uint32_t index = 0; index < kHarmonyModuleArgsSize; ++index) {
    if (napi_get_element(env, value, index, &result[index]) != napi_ok) {
      return false;
    }
  }
  return true;
}

}  // namespace

LYNX_EXTERN_C lynx_harmony_module_registry_t*
lynx_harmony_module_registry_create(void* raw_env, void* module_args,
                                    void* sendable_module_args) {
  auto env = static_cast<napi_env>(raw_env);
  napi_value module_values[kHarmonyModuleArgsSize];
  napi_value sendable_module_values[kHarmonyModuleArgsSize];
  if (!ReadHarmonyModuleArgs(env, module_args, module_values) ||
      !ReadHarmonyModuleArgs(env, sendable_module_args,
                             sendable_module_values)) {
    return nullptr;
  }
  // PlatformModuleManager holds only weak references to these ETS values.
  napi_ref manager, get_module;
  if (napi_create_reference(env, module_values[0], 1, &manager) != napi_ok) {
    return nullptr;
  }
  if (napi_create_reference(env, module_values[1], 1, &get_module) != napi_ok) {
    napi_delete_reference(env, manager);
    return nullptr;
  }
  auto make_factory = [&] {
    return std::make_shared<lynx::harmony::ModuleFactoryHarmony>(
        env, module_values, sendable_module_values);
  };
  // Each script thread deserializes Sendable modules in its own N-API env.
  return new lynx_harmony_module_registry_t{
      env, manager, get_module, {make_factory(), make_factory()}};
}

LYNX_EXTERN_C void lynx_harmony_module_registry_release(
    lynx_harmony_module_registry_t* registry) {
  delete registry;
}

LYNX_EXTERN_C void lynx_view_builder_set_harmony_module_registry(
    lynx_view_builder_t* builder, lynx_harmony_module_registry_t* registry) {
  if (builder) {
    builder->platform_module_factories =
        registry ? &registry->factories : nullptr;
  }
}
