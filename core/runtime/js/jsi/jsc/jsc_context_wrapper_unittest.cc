// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/js/jsi/jsc/jsc_context_wrapper.h"

#include <JavaScriptCore/JavaScript.h>

#include <cstdint>
#include <memory>

#include "core/runtime/js/jsi/jsc/jsc_context_group_wrapper.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace runtime {
namespace js {
namespace {

JSValueRef Evaluate(JSContextRef ctx, const char* source) {
  JSStringRef script = JSStringCreateWithUTF8CString(source);
  JSValueRef result =
      JSEvaluateScript(ctx, script, nullptr, nullptr, 1, nullptr);
  JSStringRelease(script);
  return result;
}

TEST(JSCContextWrapperTest, InitializesPrimJSWebAssemblyInEachContext) {
  auto vm = std::make_shared<JSCContextGroupWrapper>();
  vm->InitContextGroup();
  for (int i = 0; i < 2; ++i) {
    SCOPED_TRACE(i);
    JSCContextWrapper wrapper(vm);
    wrapper.init();
    auto ctx = wrapper.getContext();
    ASSERT_NE(ctx, nullptr);

    // System JSC also supports Wasm, but only PrimJS accepts Base64 modules.
    // (module (memory (export "memory") 1) (data (i32.const 0) "*")
    //   (func (export "read") (result i32) i32.const 0 i32.load8_u))
    auto initial = Evaluate(ctx, R"(
      const module = new WebAssembly.Module(
        'AGFzbQEAAAABBQFgAAF/AwIBAAUDAQABBxECBHJlYWQAAAZtZW1vcnkC' +
        // cspell:disable-next-line -- encoded Wasm bytes
        'AAoJAQcAQQAtAAALCwcBAEEACwEq', {encode: 'base64'});
      const instance = new WebAssembly.Instance(module);
      instance.exports.read();
    )");
    ASSERT_NE(initial, nullptr) << "Expected the PrimJS Base64 module to run";
    EXPECT_EQ(JSValueToNumber(ctx, initial, nullptr), 42);

    // Global bindings keep the memory owner and the view alive while native
    // code accesses the exported linear memory.
    auto value = Evaluate(ctx, R"(
      const view = new Uint8Array(instance.exports.memory.buffer);
      view[0] = 17;
      view.buffer;
    )");
    ASSERT_NE(value, nullptr);
    ASSERT_TRUE(JSValueIsObject(ctx, value));
    auto buffer = JSValueToObject(ctx, value, nullptr);
    ASSERT_EQ(JSObjectGetArrayBufferByteLength(ctx, buffer, nullptr), 65536u);
    auto* bytes = static_cast<uint8_t*>(
        JSObjectGetArrayBufferBytesPtr(ctx, buffer, nullptr));
    ASSERT_NE(bytes, nullptr);
    EXPECT_EQ(bytes[0], 17);
    bytes[0] = 23;
    auto read_back =
        Evaluate(ctx, "view[0] === 23 && instance.exports.read() === 23");
    ASSERT_NE(read_back, nullptr);
    EXPECT_TRUE(JSValueToBoolean(ctx, read_back));
  }
}

}  // namespace
}  // namespace js
}  // namespace runtime
}  // namespace lynx
