// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/js/jsi/quickjs/quickjs_context_wrapper.h"

namespace lynx {
namespace runtime {
namespace js {

RegisterWasmFuncType QuickjsContextWrapper::register_wasm_func_ = [](void*,
                                                                     void*) {};

}  // namespace js
}  // namespace runtime
}  // namespace lynx
