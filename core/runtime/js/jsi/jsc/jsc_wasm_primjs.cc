// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/js/jsi/jsc/jsc_context_wrapper.h"
#include "third_party/quickjs/src/src/wasm/jsc/jsc_wasm.h"

namespace lynx {
namespace runtime {
namespace js {

RegisterWasmFuncType JSCContextWrapper::register_wasm_func_ =
    [](void* ctx, void* invalid) {
      primjs::jsc::JSCWasmExt::RegisterWebAssembly(
          static_cast<JSGlobalContextRef>(ctx),
          static_cast<std::atomic_bool*>(invalid),
          primjs::WasmRuntimeType::WASM3);
    };

}  // namespace js
}  // namespace runtime
}  // namespace lynx
