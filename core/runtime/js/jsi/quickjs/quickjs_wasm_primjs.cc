// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/js/jsi/quickjs/quickjs_context_wrapper.h"
#include "third_party/quickjs/src/src/wasm/qjs/qjs_wasm.h"

namespace lynx {
namespace runtime {
namespace js {

RegisterWasmFuncType QuickjsContextWrapper::register_wasm_func_ = [](void* ctx,
                                                                     void*) {
  primjs::qjs::QJSWebAssembly::RegisterWebAssembly(
      static_cast<LEPUSContext*>(ctx), nullptr, primjs::WasmRuntimeType::WASM3);
};

}  // namespace js
}  // namespace runtime
}  // namespace lynx
