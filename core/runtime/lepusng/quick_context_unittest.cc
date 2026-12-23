// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/lepusng/quick_context.h"

#include <cstdint>
#include <string>

#include "core/runtime/lepus/bytecode_generator.h"
#include "core/runtime/lepusng/jsvalue_helper.h"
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
  bundle.AddSource("");
  bundle.AddSource("function sourceResult() { return 42; }");

  ASSERT_EQ(bundle.scripts().size(), 1u);
  EXPECT_EQ(bundle.scripts().front().file_name, "file:///main-thread.js");
  QuickContext context;
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr, nullptr));
  EXPECT_FALSE(LEPUS_IsUndefined(context.GetTopLevelFunction()));
  ASSERT_TRUE(context.ExecuteBinaryWithBundle(&bundle, nullptr));
  ExpectIntResult(&context, "sourceResult", 42);
}

TEST(QuickContextSourceBundleTest, ExecutesValidBlocksInOrder) {
  QuickContextBundle bundle;
  bundle.AddSource("let count = 40; // trailing comment");
  bundle.AddSource("function invalid(");
  bundle.AddSource("count + 2;");

  QuickContext context;
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr));
  Value result;
  ASSERT_TRUE(context.ExecuteBinaryWithBundle(&bundle, &result));
  EXPECT_EQ(result.Number(), 42);
}

TEST(QuickContextSourceBundleTest, SkipsUndefinedEntry) {
  QuickContext context(nullptr, true);
  size_t size = 0;
  auto* bytes = LEPUS_WriteObject(context.context(), &size, LEPUS_UNDEFINED,
                                  LEPUS_WRITE_OBJ_BYTECODE);
  ASSERT_NE(bytes, nullptr);
  QuickContextBundle invalid;
  invalid.AddBytecode({bytes, bytes + size});
  lepus_free(context.context(), bytes);
  ASSERT_TRUE(context.DeSerialize(invalid, false, nullptr));
  EXPECT_FALSE(context.Execute());

  QuickContextBundle mixed;
  mixed.AddSource("42;");
  mixed.AddBytecode(invalid.scripts().front().bytecode);
  ASSERT_TRUE(context.DeSerialize(mixed, false, nullptr));
  Value result;
  ASSERT_TRUE(context.ExecuteBinaryWithBundle(&mixed, &result));
  EXPECT_EQ(result.Number(), 42);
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
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr));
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
  reused_bundle.AddSource("function reusedResult() { return 2; }");
  Value eval_result;
  ASSERT_TRUE(context.DeSerialize(reused_bundle, true, &eval_result,
                                  "dynamic-component.js"));

  ExpectIntResult(&context, "initialResult", 1);
  ExpectIntResult(&context, "reusedResult", 2);
}

TEST(QuickContextSourceBundleTest, DrainsMicrotasksAfterThrowingScripts) {
  QuickContextBundle bundle;
  bundle.AddSource(
      "Promise.resolve().then(() => { globalThis.count = 42; });"
      "throw new Error();");
  bundle.AddSource("count;");
  bundle.AddSource("Promise.resolve().then(() => count++); throw new Error();");

  QuickContext context;
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr));
  Value result;
  ASSERT_TRUE(context.ExecuteBinaryWithBundle(&bundle, &result));
  EXPECT_TRUE(LEPUS_IsException(WRAP_AS_JS_VALUE(result.value())));
  EXPECT_EQ(context.GetGlobalData("count").Number(), 43);
}

TEST(QuickContextSourceBundleTest, RejectsInvalidSourceDuringDeserialization) {
  QuickContext context;
  constexpr char kThrow[] = "throw new SyntaxError('at runtime');";
  Value result;
  EXPECT_FALSE(
      context.EvalBuf(kThrow, sizeof(kThrow) - 1, result, "script.js"));

  QuickContextBundle throwing;
  throwing.AddSource(kThrow);
  ASSERT_TRUE(context.DeSerialize(throwing, false, nullptr));
  EXPECT_TRUE(context.Execute());

  QuickContextBundle invalid;
  invalid.AddSource("function invalid(");
  EXPECT_FALSE(context.DeSerialize(invalid, false, nullptr));
  EXPECT_FALSE(context.Execute());  // The previous entry must be cleared.
}

TEST(QuickContextSourceBundleTest, CompilesWithoutExecutingOrReplacingEntry) {
  for (bool disable_gc : {false, true}) {
    QuickContextBundle bundle;
    {
      QuickContext compiler(nullptr, disable_gc);
      std::vector<uint8_t> code;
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
      bundle.AddBytecode(std::move(code));
    }

    QuickContext renderer;
    ASSERT_TRUE(renderer.DeSerialize(bundle, false, nullptr, "entry.js"));
    ASSERT_TRUE(renderer.Execute());
    auto result = renderer.SearchGlobalData("compiledResult");
    ASSERT_EQ(LEPUS_TAG_INT, LEPUS_VALUE_GET_TAG(result));
    EXPECT_EQ(42, LEPUS_VALUE_GET_INT(result));
  }
}

TEST(QuickContextSourceBundleTest, PrecompiledFileNameMatchesStackTrace) {
  QuickContextBundle bundle;
  bundle.AddSource("globalThis.stack = new Error().stack;", "custom.js");
  ASSERT_TRUE(bundle.PrecompileSource());
  ASSERT_EQ(bundle.scripts().size(), 1u);
  EXPECT_EQ(bundle.scripts().front().file_name, "custom.js");

  QuickContext context;
  ASSERT_TRUE(context.DeSerialize(bundle, false, nullptr));
  ASSERT_TRUE(context.ExecuteBinaryWithBundle(&bundle, nullptr));
  const auto stack = context.GetGlobalData("stack").StdString();
  EXPECT_NE(stack.find("custom.js:"), std::string::npos) << stack;
}

TEST(QuickContextSourceBundleTest, PrecompilesOnlyNewSources) {
  QuickContextBundle bundle;
  bundle.AddSource("let count = 4;", "entry.js");
  ASSERT_TRUE(bundle.PrecompileSource());
  ASSERT_EQ(bundle.scripts().size(), 1u);
  const auto code = bundle.scripts().front().bytecode;
  ASSERT_FALSE(code.empty());

  bundle.AddSource("count *= 10; throw new Error('failed block');");
  bundle.AddSource("count + 2;");
  ASSERT_TRUE(bundle.PrecompileSource());
  const auto& scripts = bundle.scripts();
  ASSERT_EQ(scripts.size(), 3u);
  EXPECT_EQ(scripts[1].file_name, "file:///main-thread-2.js");
  EXPECT_EQ(scripts.front().bytecode, code);
  EXPECT_EQ(scripts.front().file_name, "entry.js");
  for (const auto& script : scripts) {
    EXPECT_TRUE(script.IsBytecode());
    EXPECT_TRUE(script.source.empty());
  }
}

TEST(QuickContextSourceBundleTest, PreparesMixedEntriesWithoutRunningThem) {
  for (bool disable_gc : {false, true}) {
    QuickContext context(nullptr, disable_gc);
    {
      QuickContextBundle entry;
      entry.AddSource("globalThis.order += 'B';");
      ASSERT_TRUE(entry.PrecompileSource());
      entry.AddSource("order += 'C';");
      ASSERT_TRUE(context.DeSerialize(entry, false, nullptr));
    }
    EXPECT_TRUE(context.GetGlobalData("order").IsUndefined());

    QuickContextBundle reused;
    reused.AddSource("globalThis.order = 'A';");
    ASSERT_TRUE(context.DeSerialize(reused, true, nullptr));
    context.TriggerVmGC();
    ASSERT_TRUE(context.Execute());
    EXPECT_EQ(context.GetGlobalData("order").StdString(), "ABC");
  }
}

TEST(QuickContextSourceBundleTest, PrecompileFailsWhenAllScriptsAreInvalid) {
  QuickContextBundle bundle;
  bundle.AddSource("function invalid(");
  bundle.AddSource("let = ;");
  EXPECT_FALSE(bundle.PrecompileSource());
  EXPECT_TRUE(bundle.scripts().empty());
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
  bundle.AddBytecode({bytecode, bytecode + bytecode_size});
  ASSERT_EQ(bundle.scripts().size(), 1u);
  ASSERT_TRUE(bundle.scripts().front().IsBytecode());
  EXPECT_EQ(bundle.scripts().front().bytecode.size(), bytecode_size);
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

  QuickContext reused;
  Value result;
  ASSERT_TRUE(reused.DeSerialize(bundle, true, &result, "bytecode.lepus"));
  ExpectIntResult(&reused, "bytecodeResult", 7);
}

}  // namespace
}  // namespace lepus
}  // namespace lynx
