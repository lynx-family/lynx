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
  bundle.SetSource("function sourceResult() { return 42; }");

  EXPECT_EQ(bundle.source_file_name(), "file:///main-thread.js");
  QuickContext context;
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr, nullptr));
  EXPECT_TRUE(LEPUS_IsUndefined(context.GetTopLevelFunction()));
  ASSERT_TRUE(context.ExecuteBinaryWithBundle(&bundle, nullptr));
  ExpectIntResult(&context, "sourceResult", 42);
}

TEST(QuickContextSourceBundleTest, ReleasesUnusedEntryResultInRCMode) {
  QuickContext context(nullptr, true);
  ASSERT_FALSE(context.GetGCFlag());
  auto* js = context.context();
  auto global = LEPUS_GetGlobalObject(js);
  auto* header = static_cast<LEPUSRefCountHeader*>(LEPUS_VALUE_GET_PTR(global));
  const int before = header->ref_count;
  QuickContextBundle bundle;
  bundle.SetSource("globalThis");
  EXPECT_TRUE(context.ExecuteBinaryWithBundle(&bundle, nullptr));
  EXPECT_EQ(header->ref_count, before);
  LEPUS_FreeValue(js, global);
}

TEST(QuickContextSourceBundleTest, DeserializesSourceIntoReusedContext) {
  QuickContextBundle initial_bundle;
  initial_bundle.SetSource("function initialResult() { return 1; }");

  QuickContext context;
  ASSERT_TRUE(
      context.DeSerialize(initial_bundle, false, nullptr, "main-thread.js"));
  ASSERT_TRUE(context.ExecuteBinaryWithBundle(&initial_bundle, nullptr));

  QuickContextBundle reused_bundle;
  reused_bundle.SetSource("function reusedResult() { return 2; }");
  Value eval_result;
  ASSERT_TRUE(context.DeSerialize(reused_bundle, true, &eval_result,
                                  "dynamic-component.js"));

  ExpectIntResult(&context, "initialResult", 1);
  ExpectIntResult(&context, "reusedResult", 2);
}

TEST(QuickContextSourceBundleTest, RejectsInvalidSourceAtExecution) {
  QuickContextBundle bundle;
  bundle.SetSource("\n\nfunction invalid(", "invalid.js");

  EXPECT_EQ(bundle.source_file_name(), "invalid.js");
  QuickContext context;
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr, nullptr));
  EXPECT_FALSE(context.ExecuteBinaryWithBundle(&bundle, nullptr));

  constexpr char kThrow[] = "throw new SyntaxError('at runtime');";
  Value result;
  EXPECT_FALSE(
      context.EvalBuf(kThrow, sizeof(kThrow) - 1, result, "script.js"));

  bundle.SetSource(kThrow);
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr, nullptr));
  EXPECT_TRUE(context.ExecuteBinaryWithBundle(&bundle, nullptr));
}

TEST(QuickContextSourceBundleTest, CompilesWithoutExecutingOrReplacingEntry) {
  for (bool disable_gc : {false, true}) {
    QuickContextBundle bundle;
    {
      QuickContext compiler(nullptr, disable_gc);
      auto& code = bundle.lepus_code();
      auto error = compiler.CompileScript("globalThis.compiledResult = 42;",
                                          "entry.js", code);
      ASSERT_TRUE(error.empty()) << error;
      ASSERT_FALSE(code.empty());
      EXPECT_TRUE(LEPUS_IsUndefined(compiler.GetTopLevelFunction()));
      EXPECT_TRUE(
          LEPUS_IsUndefined(compiler.SearchGlobalData("compiledResult")));

      const auto saved = code;
      error = compiler.CompileScript("function (", "bad.js", code);
      EXPECT_NE(error.find("SyntaxError"), std::string::npos);
      EXPECT_EQ(saved, code);
    }

    bundle.lepusng_code_len() = bundle.lepus_code().size();
    QuickContext renderer;
    ASSERT_TRUE(renderer.DeSerialize(bundle, false, nullptr, "entry.js"));
    ASSERT_TRUE(renderer.Execute());
    auto result = renderer.SearchGlobalData("compiledResult");
    ASSERT_EQ(LEPUS_TAG_INT, LEPUS_VALUE_GET_TAG(result));
    EXPECT_EQ(42, LEPUS_VALUE_GET_INT(result));
  }
}

TEST(QuickContextSourceBundleTest, PrecompilesOnlyOnSuccessAndOnlyOnce) {
  QuickContextBundle bundle;
  bundle.SetSource("function invalid(", "entry.js");
  EXPECT_FALSE(bundle.PrecompileSource("entry.js").empty());
  EXPECT_EQ("function invalid(", bundle.source());
  EXPECT_EQ("entry.js", bundle.source_file_name());
  EXPECT_TRUE(bundle.lepus_code().empty());
  EXPECT_EQ(0u, bundle.lepusng_code_len());

  bundle.SetSource("42;");
  ASSERT_TRUE(bundle.PrecompileSource("entry.js").empty());
  EXPECT_TRUE(bundle.source().empty());
  const auto code = bundle.lepus_code();
  ASSERT_FALSE(code.empty());
  ASSERT_TRUE(bundle.PrecompileSource("another.js").empty());
  EXPECT_EQ(code, bundle.lepus_code());
  EXPECT_EQ(code.size(), bundle.lepusng_code_len());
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
  source_bundle.SetSource("function sourceResult() { return 42; }");
  ASSERT_TRUE(context.DeSerialize(source_bundle, false, nullptr, "entry.js"));
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr, "bytecode.lepus"));
  ASSERT_TRUE(context.Execute());
  ExpectIntResult(&context, "bytecodeResult", 7);
}

}  // namespace
}  // namespace lepus
}  // namespace lynx
