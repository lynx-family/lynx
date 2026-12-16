// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/lepusng/quick_context.h"

#include <cstdint>
#include <string>

#include "core/runtime/lepus/bytecode_generator.h"
#include "quickjs/include/quickjs.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace lepus {
namespace {

void ExpectIntResult(QuickContext* context, const std::string& function_name,
                     int32_t expected) {
  LEPUSValue result = context->GetAndCall(function_name, nullptr, 0);
  ASSERT_EQ(LEPUS_TAG_INT, LEPUS_VALUE_GET_TAG(result));
  EXPECT_EQ(expected, LEPUS_VALUE_GET_INT(result));
  if (!context->GetGCFlag()) {
    LEPUS_FreeValue(context->context(), result);
  }
}

TEST(QuickContextSourceBundleTest, DeserializesAndExecutesSource) {
  QuickContextBundle bundle;
  bundle.AddSource("function sourceResult() { return 42; }");

  EXPECT_EQ(bundle.source_file_name(), "file:///main-thread.js");
  QuickContext context;
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr, nullptr));
  EXPECT_TRUE(LEPUS_IsUndefined(context.GetTopLevelFunction()));
  ASSERT_TRUE(context.ExecuteBinaryWithBundle(&bundle, nullptr));
  ExpectIntResult(&context, "sourceResult", 42);
}

TEST(QuickContextSourceBundleTest, ExecutesSeparateBlocksInOrder) {
  QuickContextBundle bundle;
  bundle.AddSource("let count = 4; // trailing comment");
  bundle.AddSource("count *= 10;");
  bundle.AddSource("function result() { return count + 2; } result();");
  QuickContext context;
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr, nullptr));
  Value result;
  ASSERT_TRUE(context.ExecuteBinaryWithBundle(&bundle, &result));
  EXPECT_EQ(result.Number(), 42);
  ExpectIntResult(&context, "result", 42);
}

TEST(QuickContextSourceBundleTest, ReleasesUnusedEntryResultInRCMode) {
  QuickContext context(nullptr, true);
  ASSERT_FALSE(context.GetGCFlag());
  auto* js = context.context();
  auto global = LEPUS_GetGlobalObject(js);
  auto* header = static_cast<LEPUSRefCountHeader*>(LEPUS_VALUE_GET_PTR(global));
  const int before = header->ref_count;
  QuickContextBundle bundle;
  bundle.AddSource("globalThis");
  bundle.AddSource("globalThis");
  EXPECT_TRUE(context.ExecuteBinaryWithBundle(&bundle, nullptr));
  EXPECT_EQ(header->ref_count, before);
  LEPUS_FreeValue(js, global);
}

TEST(QuickContextSourceBundleTest, DeserializesSourceIntoReusedContext) {
  QuickContextBundle initial_bundle;
  initial_bundle.AddSource("function initialResult() { return 1; }");

  QuickContext context;
  ASSERT_TRUE(
      context.DeSerialize(initial_bundle, false, nullptr, "main-thread.js"));
  ASSERT_TRUE(context.ExecuteBinaryWithBundle(&initial_bundle, nullptr));

  QuickContextBundle reused_bundle;
  reused_bundle.AddSource("let next = initialResult() + 1;");
  reused_bundle.AddSource("function reusedResult() { return next; }");
  Value eval_result;
  ASSERT_TRUE(context.DeSerialize(reused_bundle, true, &eval_result,
                                  "dynamic-component.js"));

  ExpectIntResult(&context, "initialResult", 1);
  ExpectIntResult(&context, "reusedResult", 2);
}

TEST(QuickContextSourceBundleTest, RejectsInvalidSourceAtExecution) {
  QuickContextBundle bundle;
  bundle.AddSource("let count = 1; function result() { return count; }",
                   "invalid.js");
  bundle.AddSource("\n\nfunction invalid(");
  bundle.AddSource("count = 2;");

  EXPECT_EQ(bundle.source_file_name(), "invalid.js");
  QuickContext context;
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr, nullptr));
  EXPECT_FALSE(context.ExecuteBinaryWithBundle(&bundle, nullptr));
  ExpectIntResult(&context, "result", 1);
}

TEST(QuickContextSourceBundleTest, KeepsBytecodeDeserializationWorking) {
  constexpr char kSource[] = "function bytecodeResult() { return 7; }";
  QuickContext compiler_context;
  ASSERT_TRUE(
      BytecodeGenerator::GenerateBytecode(&compiler_context, kSource, "2.0")
          .empty());

  size_t bytecode_size = 0;
  uint8_t* bytecode = LEPUS_WriteObject(
      compiler_context.context(), &bytecode_size,
      compiler_context.GetTopLevelFunction(), LEPUS_WRITE_OBJ_BYTECODE);
  ASSERT_NE(nullptr, bytecode);

  QuickContextBundle bundle;
  bundle.lepus_code().assign(bytecode, bytecode + bytecode_size);
  bundle.lepusng_code_len() = bytecode_size;
  if (!compiler_context.GetGCFlag()) {
    lepus_free(compiler_context.context(), bytecode);
  }

  QuickContext context;
  QuickContextBundle source_bundle;
  source_bundle.AddSource("function sourceResult() { return 42; }");
  ASSERT_TRUE(context.DeSerialize(source_bundle, false, nullptr, "entry.js"));
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr, "bytecode.lepus"));
  ASSERT_TRUE(context.Execute());
  ExpectIntResult(&context, "bytecodeResult", 7);
}

}  // namespace
}  // namespace lepus
}  // namespace lynx
