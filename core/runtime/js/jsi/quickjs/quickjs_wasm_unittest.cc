// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/js/jsi/jsi_unittest.h"

namespace lynx {
namespace runtime {
namespace js {

namespace test {

class QuickjsWasmTest : public JSITestBase {};

TEST_P(QuickjsWasmTest, InstantiatesWebAssemblyModule) {
  // (module (func (export "answer") (result i32) i32.const 42))
  auto result = eval(R"(
    const bytes = new Uint8Array([
      0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
      0x01, 0x05, 0x01, 0x60, 0x00, 0x01, 0x7f,
      0x03, 0x02, 0x01, 0x00,
      0x07, 0x0a, 0x01, 0x06, 0x61, 0x6e, 0x73, 0x77, 0x65, 0x72, 0x00, 0x00,
      0x0a, 0x06, 0x01, 0x04, 0x00, 0x41, 0x2a, 0x0b,
    ]);
    const module = new WebAssembly.Module(bytes);
    const instance = new WebAssembly.Instance(module);
    instance.exports.answer();
  )");
  ASSERT_TRUE(result.has_value());
  ASSERT_TRUE(result->isNumber());
  EXPECT_EQ(result->getNumber(), 42);
}

INSTANTIATE_TEST_SUITE_P(Runtimes, QuickjsWasmTest,
                         ::testing::Values(MakeRuntimeFactory<QuickjsRuntime>));

}  // namespace test

}  // namespace js
}  // namespace runtime
}  // namespace lynx
