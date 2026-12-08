// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef CORE_RUNTIME_JS_JSI_JSVM_JSVM_HELPER_H_
#define CORE_RUNTIME_JS_JSI_JSVM_JSVM_HELPER_H_

#include <ark_runtime/jsvm_types.h>

#include <string>

#include "core/runtime/js/jsi/jsi.h"

namespace lynx {
namespace runtime {
namespace js {
class JSVMRuntime;
namespace detail {
class JSVMSymbolValue final : public Runtime::PointerValue {
 public:
  BASE_DISALLOW_COPY_AND_ASSIGN(JSVMSymbolValue);
  JSVMSymbolValue(JSVMRuntime* rt, JSVM_Value sym_val);
  void invalidate() override;
  std::string Name() override { return "JSVMSymbolValue"; }

  JSVMRuntime* rt_;
  JSVM_Ref sym_ref_ = nullptr;
};

class JSVMStringValue final : public Runtime::PointerValue {
 public:
  BASE_DISALLOW_COPY_AND_ASSIGN(JSVMStringValue);
  JSVMStringValue(JSVMRuntime* rt, JSVM_Value str_val);
  void invalidate() override;
  std::string Name() override { return "JSVMStringValue"; }

  JSVMRuntime* rt_;
  JSVM_Ref str_ref_ = nullptr;
};

class JSVMObjectValue final : public Runtime::PointerValue {
 public:
  JSVMObjectValue(JSVMRuntime* rt, JSVM_Value obj_val);
  void invalidate() override;
  std::string Name() override { return "JSVMObjectValue"; }

  JSVMRuntime* rt_;
  JSVM_Ref obj_ref_ = nullptr;
};

class JSVMHelper {
 public:
  static Value createValue(JSVM_Value value, JSVMRuntime* rt);

  static void symbolRef(const Symbol& sym, JSVM_Value* value);

  static void stringRef(const String& str, JSVM_Value* value);
  static void stringRef(const PropNameID& sym, JSVM_Value* value);

  static void objectRef(const Object& obj, JSVM_Value* value);

  static std::string JSStringToSTLString(JSVM_Value s, JSVMRuntime* rt);
  // Factory methods for creating String/Object
  static Symbol createSymbol(JSVM_Value sym, JSVMRuntime* rt);
  static String createString(JSVM_Value str, JSVMRuntime* rt);
  static PropNameID createPropNameID(JSVM_Value value, JSVMRuntime* rt);
  static Object createObject(JSVMRuntime* rt);
  static Object createObject(JSVM_Value obj, JSVMRuntime* rt);

  // Used by factory methods and clone methods
  static Runtime::PointerValue* makeSymbolValue(JSVM_Value sym_val,
                                                JSVMRuntime* rt);
  static Runtime::PointerValue* makeStringValue(JSVM_Value str_val,
                                                JSVMRuntime* rt);
  static Runtime::PointerValue* makeObjectValue(JSVM_Value obj_val,
                                                JSVMRuntime* rt);

  static std::optional<Value> call(JSVMRuntime* rt, const Function& f,
                                   const Object& jsThis, JSVM_Value* args,
                                   size_t nArgs);

  static std::optional<Value> callAsConstructor(JSVMRuntime* rt, JSVM_Value obj,
                                                JSVM_Value* args, int nArgs);

  static void ConvertToJSVMString(JSVMRuntime* rt, const std::string& s,
                                  JSVM_Value* value);

  static void ThrowJsException(JSVMRuntime* rt,
                               const std::string& error_message,
                               const std::string& error_stack);

  static void EnableInspector(JSVMRuntime* rt, bool break_next_line);

  static void CloseInspector(JSVMRuntime* rt);
};

}  // namespace detail
}  // namespace js
}  // namespace runtime
}  // namespace lynx

#endif  // CORE_RUNTIME_JS_JSI_JSVM_JSVM_HELPER_H_
