// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <napi/native_api.h>

#include "core/base/lynx_export.h"
#include "platform/harmony/lynx_host_script/src/main/cpp/lynx_host_script_harmony.h"

namespace {

EXTERN_C_START
LYNX_EXPORT napi_value Init(napi_env env, napi_value exports) {
  return lynx::harmony::InitLynxHostScriptHarmony(env, exports);
}
EXTERN_C_END

napi_module lynx_hsr_module = {
    .nm_version = 1,
    .nm_flags = 0,
    .nm_filename = nullptr,
    .nm_register_func = Init,
    .nm_modname = "lynx_hsr",
    .nm_priv = nullptr,
    .reserved = {0},
};

extern "C" __attribute__((constructor)) void RegisterLynxHsrModule(void) {
  napi_module_register(&lynx_hsr_module);
}

}  // namespace
