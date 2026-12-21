// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// #include "core/runtime/lepus/vm_context.h"

#include "core/runtime/lepus/vm_context.h"

#include <math.h>

#include <chrono>
#include <utility>

#include "base/include/log/logging.h"
#include "base/include/string/string_number_convert.h"
#include "base/include/value/array.h"
#include "base/include/value/base_string.h"
#include "base/include/value/path_parser.h"
#include "base/trace/native/trace_event.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/runtime/lepus/array_api.h"
#include "core/runtime/lepus/base_api.h"
#include "core/runtime/lepus/builtin.h"
#include "core/runtime/lepus/exception.h"
#include "core/runtime/lepus/lepus_date_api.h"
#include "core/runtime/lepus/regexp_api.h"
#include "core/runtime/lepus/string_api.h"
// #include "ast_dump.h"
#include "base/include/string/string_utils.h"
#include "base/include/value/base_value.h"
#include "base/include/value/table.h"
#include "core/build/gen/lynx_sub_error_code.h"
#include "core/renderer/utils/value_utils.h"
#include "core/runtime/lepus/lepus_date.h"
#include "core/runtime/lepus/output_stream.h"

#ifdef LEPUS_TEST
#include "core/runtime/lepus/bytecode_print.h"
#endif

namespace lynx {
namespace lepus {

namespace {

std::string MakeInvalidBytecodeIndexMessage(const char* kind, size_t index,
                                            size_t limit) {
  return "Invalid Lepus bytecode " + std::string(kind) + " index " +
         std::to_string(index) + " (limit " + std::to_string(limit) + ").";
}

}  // namespace

// Instruction opcodes are encoded as a single byte.
// Use a full-byte dispatch table (0..255) so invalid bytecode can't trigger
// out-of-bounds reads on the computed-goto table.
#define LEPUS_OPCODE_TABLE_SIZE 256
#define LEPUS_MAX_OPCODE (LEPUS_OPCODE_TABLE_SIZE - 1)

#define GET_GLOBAL_VALUE(i) (global()->Get(Instruction::GetParamBx(i)))
#define GET_BUILTIN_VALUE(i) (builtin()->Get(Instruction::GetParamBx(i)))
#define GET_REGISTER_OPCODE(i) auto* d = (regs + Instruction::GetOpCode(i));
#define GET_REGISTER_A(i) auto* a = (regs + Instruction::GetParamA(i));
#define GET_REGISTER_B(i) auto* b = (regs + Instruction::GetParamB(i));
#define GET_REGISTER_C(i) auto* c = (regs + Instruction::GetParamC(i));
#define GET_REGISTER_X(i) auto* x = (regs + Instruction::GetParamA(i));
#define GET_REGISTER_Y(i) auto* y = (regs + Instruction::GetParamB(i));
#define GET_REGISTER_Z(i) auto* z = (regs + Instruction::GetParamC(i));

#define GET_REGISTER_A_FROM_CTX(ctx) (ctx.regs + Instruction::GetParamA(ctx.i))
#define GET_REGISTER_B_FROM_CTX(ctx) (ctx.regs + Instruction::GetParamB(ctx.i))
#define GET_REGISTER_C_FROM_CTX(ctx) (ctx.regs + Instruction::GetParamC(ctx.i))

#define GET_UPVALUE_B(i) (closure->GetUpvalue(Instruction::GetParamB(i)))
#define GET_REGISTER_ABC(i) \
  GET_REGISTER_A(i);        \
  GET_REGISTER_B(i);        \
  GET_REGISTER_C(i);

#define GET_REGISTER_OP_AND_XYZ(i) \
  GET_REGISTER_OPCODE(i);          \
  GET_REGISTER_X(i);               \
  GET_REGISTER_Y(i);               \
  GET_REGISTER_Z(i);
#define GET_REGISTER_OP_AND_XY(i) \
  GET_REGISTER_OPCODE(i);         \
  GET_REGISTER_X(i);              \
  GET_REGISTER_Y(i);

#define GET_REGISTER_ABC_FROM_CTX(ctx)    \
  auto* a = GET_REGISTER_A_FROM_CTX(ctx); \
  auto* b = GET_REGISTER_B_FROM_CTX(ctx); \
  auto* c = GET_REGISTER_C_FROM_CTX(ctx);

#define DECL_ABC_FROM_CTX(ctx) \
  auto& a = ctx.a;             \
  auto& b = ctx.b;             \
  auto& c = ctx.c;

#define COPY_ARG_RANDOM                                 \
  auto full_inst_count = argc / 4;                      \
  auto param_index = 1;                                 \
  auto* local_base = base;                              \
  int local_pc = pc;                                    \
                                                        \
  for (auto inst = 0; inst < full_inst_count; ++inst) { \
    i = *(local_base + local_pc++);                     \
    GET_REGISTER_OP_AND_XYZ(i);                         \
    *(a + param_index++) = (*d);                        \
    *(a + param_index++) = (*x);                        \
    *(a + param_index++) = (*y);                        \
    *(a + param_index++) = (*z);                        \
  }                                                     \
  pc = local_pc;

#define COPY_ARG_RANDOM1                                \
  auto full_inst_count = argc / 4;                      \
  auto param_index = 1;                                 \
  auto* local_base = base;                              \
  int local_pc = pc;                                    \
                                                        \
  for (auto inst = 0; inst < full_inst_count; ++inst) { \
    i = *(local_base + local_pc++);                     \
    GET_REGISTER_OP_AND_XYZ(i);                         \
    *(a + param_index++) = (*d);                        \
    *(a + param_index++) = (*x);                        \
    *(a + param_index++) = (*y);                        \
    *(a + param_index++) = (*z);                        \
  }                                                     \
  i = *(local_base + local_pc++);                       \
  GET_REGISTER_OPCODE(i);                               \
  *(a + param_index++) = (*d);                          \
  pc = local_pc;

#define COPY_ARG_RANDOM2                                \
  auto full_inst_count = argc / 4;                      \
  auto param_index = 1;                                 \
  auto* local_base = base;                              \
  int local_pc = pc;                                    \
                                                        \
  for (auto inst = 0; inst < full_inst_count; ++inst) { \
    i = *(local_base + local_pc++);                     \
    GET_REGISTER_OP_AND_XYZ(i);                         \
    *(a + param_index++) = (*d);                        \
    *(a + param_index++) = (*x);                        \
    *(a + param_index++) = (*y);                        \
    *(a + param_index++) = (*z);                        \
  }                                                     \
  i = *(local_base + local_pc++);                       \
  GET_REGISTER_OPCODE(i);                               \
  GET_REGISTER_X(i);                                    \
  *(a + param_index++) = (*d);                          \
  *(a + param_index++) = (*x);                          \
  pc = local_pc;

#define COPY_ARG_RANDOM3                                \
  auto full_inst_count = argc / 4;                      \
  auto param_index = 1;                                 \
  auto* local_base = base;                              \
  int local_pc = pc;                                    \
                                                        \
  for (auto inst = 0; inst < full_inst_count; ++inst) { \
    i = *(local_base + local_pc++);                     \
    GET_REGISTER_OP_AND_XYZ(i);                         \
    *(a + param_index++) = (*d);                        \
    *(a + param_index++) = (*x);                        \
    *(a + param_index++) = (*y);                        \
    *(a + param_index++) = (*z);                        \
  }                                                     \
  i = *(local_base + local_pc++);                       \
  GET_REGISTER_OP_AND_XY(i);                            \
  *(a + param_index++) = (*d);                          \
  *(a + param_index++) = (*x);                          \
  *(a + param_index++) = (*y);                          \
  pc = local_pc;

#define CALL                                                                 \
  current_frame_->current_pc_ = pc;                                          \
  if (unlikely(is_debug_enabled_)) {                                         \
    if (auto closure_ref = Closure::From(*a);                                \
        closure_ref && closure_ref->function()) {                            \
      auto lepus_function = closure_ref->function();                         \
      int32_t params_size = lepus_function->GetParamsSize();                 \
      if (params_size > static_cast<int32_t>(argc)) {                        \
        ReportLogBox("Do not support default function params on function " + \
                         lepus_function->GetFunctionName() + ".",            \
                     pc);                                                    \
      }                                                                      \
    }                                                                        \
  }                                                                          \
  int32_t result = CallFunction(a, argc, c);                                 \
  if (unlikely(result <= 0)) {                                               \
    bool caught = false;                                                     \
    if (result < 0) {                                                        \
      /* exception */                                                        \
      caught = ReportException(                                              \
          *std::exchange(current_exception_, std::nullopt), pc, length,      \
          closure, function, base, regs, true,                               \
          std::exchange(err_code_, error::E_MTS_RUNTIME_ERROR));             \
    } else {                                                                 \
      /* failed: not a function */                                           \
      caught =                                                               \
          ReportException(std::string(TYPEERROR) + ", not a function.", pc,  \
                          length, closure, function, base, regs, true);      \
    }                                                                        \
    if (caught) {                                                            \
      continue;                                                              \
    }                                                                        \
    return;                                                                  \
  } else if (pc < current_frame_->current_pc_) {                             \
    return;                                                                  \
  }

#define TYPE_GUARD_TRAP(msg)                                                   \
  if (ReportException(msg, pc, length, closure, function, base, regs, true)) { \
    continue;                                                                  \
  }                                                                            \
  return;

#define TYPE_OF(dst, src)                                     \
  static constexpr const char kUndefined[] = "undefined";     \
  static constexpr const char kObject[] = "object";           \
  static constexpr const char kBoolean[] = "boolean";         \
  static constexpr const char kNumber[] = "number";           \
  static constexpr const char kString[] = "string";           \
  static constexpr const char kFunction[] = "function";       \
  static constexpr const char kLepusObject[] = "lepusobject"; \
  switch (src->value().type) {                                \
    case lynx_value_undefined:                                \
      dst->SetString(BASE_STATIC_STRING(kUndefined));         \
      break;                                                  \
    case lynx_value_bool:                                     \
      dst->SetString(BASE_STATIC_STRING(kBoolean));           \
      break;                                                  \
    case lynx_value_double:                                   \
    case lynx_value_int32:                                    \
    case lynx_value_uint32:                                   \
    case lynx_value_int64:                                    \
    case lynx_value_uint64:                                   \
    case lynx_value_nan:                                      \
      dst->SetString(BASE_STATIC_STRING(kNumber));            \
      break;                                                  \
    case lynx_value_string:                                   \
      dst->SetString(BASE_STATIC_STRING(kString));            \
      break;                                                  \
    case lynx_value_object:                                   \
      switch (src->RefType()) {                               \
        case RefType::kJSIObject:                             \
          dst->SetString(BASE_STATIC_STRING(kLepusObject));   \
          break;                                              \
        case RefType::kClosure:                               \
          dst->SetString(BASE_STATIC_STRING(kFunction));      \
          break;                                              \
        default:                                              \
          dst->SetString(BASE_STATIC_STRING(kObject));        \
          break;                                              \
      }                                                       \
      break;                                                  \
    case lynx_value_function:                                 \
      dst->SetString(BASE_STATIC_STRING(kFunction));          \
      break;                                                  \
    default:                                                  \
      dst->SetString(BASE_STATIC_STRING(kObject));            \
      break;                                                  \
  }

using UnsafeOp = RestrictedValue::Unsafe;

void VMContext::Initialize() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, VM_CONTEXT_INIT);
  RegisterBuiltin(this);
  RegisterLepusVerion();
}

bool VMContext::Execute() { return ExecuteBinaryWithBundle(nullptr, nullptr); }

bool VMContext::ExecuteBinaryWithBundle(const runtime::ContextBundle* bundle,
                                        Value* ret_val) {
  (void)bundle;
  if (root_function_.get() == nullptr) {
    LOGE(
        "lepus-Execute: root_function_ is nullptr, template.lepus may be "
        "damaged!!");
    return false;
  }

  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, VM_CONTEXT_EXECUTE);

  if (unlikely(heap().top_ >= heap().end() ||
               top_level_variables_.size() + 1 >=
                   static_cast<size_t>(heap().end() - heap().base()))) {
    ReportError("RangeError: Maximum call stack size exceeded.",
                error::E_MTS_RUNTIME_ERROR);
    return false;
  }

  auto* top = heap().top_++;
  top->SetRefCounted(
      Closure::Create(fml::RefPtr<Function>(root_function_.get())));

  RestrictedValue ret;
  if (current_frame_) {
    // not top frame
    CallFunction(heap().top_ - 1, 0, &ret);
  } else {
    // create top frame
    Frame top_frame;
    top_frame.register_ = heap_.base() + top_level_variables_.size() + 1;
    top_frame.prev_frame_ = &top_frame;
    current_frame_ = &top_frame;
    if (CallFunction(heap().top_ - 1, 0, &ret) < 0 &&
        current_exception_.has_value()) {
      exception_info_ = *std::exchange(current_exception_, std::nullopt);
      ReportError(exception_info_,
                  std::exchange(err_code_, error::E_MTS_RUNTIME_ERROR));
    }
    current_frame_ = nullptr;
  }
  executed_ = true;

  // TODO(wangboyong): check ret type
  // if (ret_val) {
  //   *ret_val = ret;
  // }
  return true;
}

RestrictedValue* VMContext::GetToplevelSlot(long reg) {
  if (unlikely(reg < 0 ||
               static_cast<size_t>(reg) + 1 >=
                   static_cast<size_t>(heap_.end() - heap_.base()))) {
    return nullptr;
  }
  return heap_.base() + reg + 1;
}

const RestrictedValue* VMContext::GetToplevelSlot(long reg) const {
  return const_cast<VMContext*>(this)->GetToplevelSlot(reg);
}

RestrictedValue* VMContext::CallPrologue(const base::String& name) {
  auto reg_info = top_level_variables_.find(name);
  if (reg_info == top_level_variables_.end()) {
    LOGE("lepus-call: not find " << name.str());
    return nullptr;
  }
  long reg = reg_info->second;
  auto* slot = GetToplevelSlot(reg);
  if (unlikely(slot == nullptr || heap_.top_ >= heap_.end())) {
    return nullptr;
  }
  auto* function = heap_.top_;
  *(heap_.top_++) = *slot;
  return function;
}

RestrictedValue VMContext::CallEpilogue(RestrictedValue* function,
                                        size_t arg_count) {
  RestrictedValue ret;
  if (current_frame_) {
    // not top frame
    CallFunction(function, arg_count, &ret);
  } else {
    if (unlikely(top_level_variables_.size() + 1 >=
                 static_cast<size_t>(heap_.end() - heap_.base()))) {
      heap_.top_ = function;
      ReportError("RangeError: Maximum call stack size exceeded.",
                  error::E_MTS_RUNTIME_ERROR);
      return ret;
    }
    // create top frame
    Frame top_frame;
    top_frame.register_ = heap_.base() + top_level_variables_.size() + 1;
    top_frame.prev_frame_ = &top_frame;
    current_frame_ = &top_frame;
    if (CallFunction(function, arg_count, &ret) < 0 &&
        current_exception_.has_value()) {
      exception_info_ = *std::exchange(current_exception_, std::nullopt);
      ReportError(exception_info_,
                  std::exchange(err_code_, error::E_MTS_RUNTIME_ERROR));
    }
    current_frame_ = nullptr;
  }
  return ret;
}

Value VMContext::CallArgs(const base::String& name, const Value* args[],
                          size_t args_count,
                          [[maybe_unused]] bool pause_suppression_mode) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, VM_CONTEXT_CALL,
              [&](lynx::perfetto::EventContext ctx) {
                ctx.event()->add_debug_annotations("name", name.str());
              });

  if (auto function = CallPrologue(name); function != nullptr) {
    if (unlikely(args_count > static_cast<size_t>(heap_.end() - heap_.top_))) {
      heap_.top_ = function;
      ReportError("RangeError: Maximum call stack size exceeded.",
                  error::E_MTS_RUNTIME_ERROR);
      return Value();
    }
    for (size_t i = 0; i < args_count; ++i) {
      *(heap_.top_++) = *args[i];
    }
    return Value(CallEpilogue(function, args_count));
  }
  return Value();
}

Value VMContext::CallClosureArgs(const Value& closure, const Value* args[],
                                 size_t args_count) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY_VITALS, VM_CONTEXT_CALL_CLOSURE);

  if (unlikely(heap_.top_ >= heap_.end() ||
               args_count >
                   static_cast<size_t>(heap_.end() - heap_.top_ - 1))) {
    ReportError("RangeError: Maximum call stack size exceeded.",
                error::E_MTS_RUNTIME_ERROR);
    return Value();
  }
  auto* function = heap_.top_;
  *(heap_.top_++) = closure;
  for (size_t i = 0; i < args_count; ++i) {
    *(heap_.top_++) = *args[i];
  }
  return Value(CallEpilogue(function, args_count));
}

RestrictedValue VMContext::PrepareClosureContext(
    const fml::RefPtr<lepus::Closure>& clo) {
  auto result = closure_context_;
  if (clo.get()) {
    closure_context_ = clo->GetContext();
  }
  return result;
}

#ifdef LEPUS_TEST
void VMContext::Dump() {
  Dumper dumper(root_function_.get());
  dumper.Dump();
}
#endif

void VMContext::RegisterGlobalFunction(
    const runtime::RenderBindingFunction* funcs, size_t size) {
  for (size_t i = 0; i < size; ++i) {
    if (!funcs[i].for_lepus) {
      continue;
    }
    SetGlobalData(funcs[i].name, lepus::Value(funcs[i].function));
  }
}

void VMContext::RegisterObjectFunction(
    lepus::Value& obj, const runtime::RenderBindingFunction* funcs,
    size_t size) {
  if (!obj.IsTable()) {
    return;
  }
  auto table = obj.Table();
  for (size_t i = 0; i < size; ++i) {
    if (!funcs[i].for_lepus) {
      continue;
    }
    table->SetValue(funcs[i].name, funcs[i].function);
  }
}

void VMContext::RegisterGlobalFunction(const VMContextRawBindingFunction* funcs,
                                       size_t size) {
  for (size_t i = 0; i < size; ++i) {
    const int index = global_.Search(funcs[i].name);
    DCHECK(index >= 0);
    if (index < 0) {
      continue;
    }
    if (!global_.Update(static_cast<size_t>(index),
                        lepus::Value(funcs[i].function))) {
      DCHECK(false);
    }
  }
}

// check target's first level variable.
// 1. if update key is not path, simply add new k-v pair for the first level
// 2. if update key is value path, clone the first level k-v pair and update
//     the exact value.
bool VMContext::UpdateTopLevelVariableByPath(base::Vector<std::string>& path,
                                             const Value& value) {
  if (path.empty()) {
    return false;
  }
  auto front_value_iter = path.begin();
  const auto& front_value = *front_value_iter;
  auto reg_info = top_level_variables_.find(front_value);

  long reg = 0;
  if (reg_info == top_level_variables_.end()) {
    if (enable_top_var_strict_mode_) {
      return false;
    } else {
      reg = top_level_variables_.size();
      top_level_variables_.insert(std::make_pair(front_value, reg));
    }
  } else {
    reg = reg_info->second;
  }
  path.erase(front_value_iter);
  auto* ptr = GetToplevelSlot(reg);
  if (unlikely(ptr == nullptr)) {
    return false;
  }
  if (!path.empty() && ((ptr->IsTable() && ptr->Table()->IsConst()) ||
                        (ptr->IsArray() && ptr->Array()->IsConst()))) {
    *ptr = Value::Clone(Value(*ptr));
  }
  Value tmp(std::move(*ptr));
  Value::UpdateValueByPath(tmp, value, path);
  *ptr = std::move(tmp);
  return true;
}

bool VMContext::CheckTableShadowUpdatedWithTopLevelVariable(
    const lepus::Value& update) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, VM_CONTEXT_CHECK_TABLE_SHADOW_UPDATED);
  bool enable_deep_check = false;
#if ENABLE_INSPECTOR && (ENABLE_TRACE_PERFETTO || ENABLE_TRACE_SYSTRACE)
  if (lynx::tasm::LynxEnv::GetInstance().IsTableDeepCheckEnabled()) {
    enable_deep_check = true;
  }
#endif
  auto update_type = update.Type();
  if (update_type != ValueType::Value_Table) {
    return true;
  }
  // page new data from setData
  auto update_table_value = update.Table();
  // shadow compare new_data_table && top level
  // if any top level data are different, need update;
  for (auto& update_data_iterator : *update_table_value) {
    const auto& key = update_data_iterator.first.str();
    auto result = ParseValuePath(key);
    if (result.empty()) {
      return true;
    }
    auto front_value_iter = result.begin();
    auto reg_info = top_level_variables_.find(std::move(*front_value_iter));
    long reg = 0;
    if (reg_info == top_level_variables_.end()) {
      // target did not have this new key
      return true;
    } else {
      reg = reg_info->second;
    }
    result.erase(front_value_iter);
    const auto* ptr = GetToplevelSlot(reg);
    if (unlikely(ptr == nullptr)) {
      return true;
    }

    for (auto& it : result) {
      if (ptr->IsTable()) {
        base::String key(it);
        if (!ptr->Table()->Contains(key)) {
          // target table did not have this new key
          return true;
        }
        ptr = reinterpret_cast<const RestrictedValue*>(
            ptr->Table()->GetValue(key).get());
      } else if (ptr->IsArray()) {
        int index;
        if (lynx::base::StringToInt(it, &index, 10)) {
          if (static_cast<size_t>(index) >= ptr->Array()->size()) {
            // the array's size is smaller.
            return true;
          }
          ptr = reinterpret_cast<const RestrictedValue*>(
              &ptr->Array()->get(index));
        }
      }
    }

    const lepus::Value& update_item_value = update_data_iterator.second;
    if (!enable_deep_check &&
        tasm::CheckTableValueNotEqual(Value(*ptr), update_item_value)) {
      return true;
    }
#if ENABLE_INSPECTOR && (ENABLE_TRACE_PERFETTO || ENABLE_TRACE_SYSTRACE)
    if (enable_deep_check &&
        tasm::CheckTableDeepUpdated(Value(*ptr), update_item_value, false)) {
      return true;
    }
#endif
  }
  return false;
}

void VMContext::ResetTopLevelVariable() {
  // `__globalProps` & `SystemInfo` are builtin variable, should not be cleared.
  // Reset should not clear callable value.
  for (const auto& iter : top_level_variables_) {
    if (base::BeginsWith(iter.first.str(), "$") ||
        iter.first.str() == "__globalProps" ||
        iter.first.str() == "SystemInfo") {
      continue;
    }

    long reg = iter.second;
    auto* value = GetToplevelSlot(reg);
    if (value != nullptr && !value->IsCallable()) {
      value->SetNil();
    }
  }
}

void VMContext::ResetTopLevelVariableByVal(const Value& val) {
  if (val.IsTable()) {
    for (const auto& pair : *val.Table()) {
      // `__globalProps` & `SystemInfo` are builtin variable, should not be
      // cleared.
      if (pair.first.str() == "__globalProps" ||
          pair.first.str() == "SystemInfo") {
        continue;
      }
      auto reg_info = top_level_variables_.find(pair.first);
      if (reg_info == top_level_variables_.end()) {
        return;
      }
      long reg = reg_info->second;
      if (auto* slot = GetToplevelSlot(reg); slot != nullptr) {
        slot->SetNil();
      }
    }
  }
}

lepus::Value VMContext::GetTopLevelVariable(bool ignore_callable) {
  auto dictionary = lepus::Dictionary::Create();
  for (auto it : top_level_variables_) {
    if (!base::BeginsWith(it.first.str(), "$")) {
      const auto* slot = GetToplevelSlot(it.second);
      if (unlikely(slot == nullptr)) {
        continue;
      }
      auto value = *slot;
      if (ignore_callable && value.IsCallable()) {
        continue;
      }
      dictionary->SetValue(it.first, std::move(value));
    }
  }
  return Value(std::move(dictionary));
}

bool VMContext::GetTopLevelVariableByName(const base::String& name,
                                          Value* ret) {
  auto variable = top_level_variables_.find(name);
  if (variable != top_level_variables_.end()) {
    const auto* slot = GetToplevelSlot(variable->second);
    if (unlikely(slot == nullptr)) {
      return false;
    }
    RestrictedValue::Assign(*ret, *slot);
    return true;
  }
  return false;
}

int32_t VMContext::CallFunction(RestrictedValue* function, size_t argc,
                                RestrictedValue* ret) {
  if (unlikely(function == nullptr)) {
    return 0;
  }
  if (unlikely(function->IsClosure())) {
    fml::RefPtr<Closure> closure = Closure::From(*function);
    if (unlikely(!closure || !closure->function())) {
      return 0;
    }
    if (unlikely(function < heap_.base() ||
                 function + 1 + Heap::kMaxFrameRegisterCount > heap_.end())) {
      current_exception_ = "RangeError: Maximum call stack size exceeded.";
      err_code_ = error::E_MTS_RUNTIME_ERROR;
      return -1;
    }
    heap_.top_ = function + 1;
    auto lepus_function = closure->function();
    const Instruction* ins = lepus_function->GetOpCodes();
    Frame frame(heap_.top_, std::move(closure), ret, ins,
                ins + lepus_function->OpCodeSize(), current_frame_, 0);
    if (unlikely(is_debug_enabled_)) {
      auto debug_delegate = debug_delegate_.lock();
      if (debug_delegate != nullptr) {
        frame.SetDebuggerFrameId(debug_delegate->GenerateDebuggerFrameId());
      }
    }
    current_frame_ = &frame;
    RunFrame();
    // pop frame, reset register address
    heap_.top_ = frame.prev_frame_->register_;
    current_frame_ = frame.prev_frame_;
    return 1;
  } else if (function->IsCFunction()) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, VM_CONTEXT_CALL_C_FUNCTION);
    if (unlikely(function < heap_.base() || function >= heap_.end() ||
                 argc > static_cast<size_t>(heap_.end() - function - 1))) {
      current_exception_ = "RangeError: Maximum call stack size exceeded.";
      err_code_ = error::E_MTS_RUNTIME_ERROR;
      return -1;
    }
    heap_.top_ = function + argc + 1;
    Frame frame(function + 1, nullptr, ret, nullptr, nullptr, current_frame_,
                0);
    if (unlikely(is_debug_enabled_)) {
      auto debug_delegate = debug_delegate_.lock();
      if (debug_delegate != nullptr) {
        frame.SetDebuggerFrameId(debug_delegate->GenerateDebuggerFrameId());
      }
    }
    current_frame_ = &frame;
    if (function->GetCFunctionType() == CFunctionType_Default) {
      int argc = static_cast<int>(GetParamsSize());
      char args_buf[sizeof(Value) * argc];
      Value* largv = reinterpret_cast<Value*>(args_buf);
      for (int i = 0; i < argc; ++i) {
        auto& arg = *GetParam(i);
        arg.DupValue();
        std::move(largv[i]).value() = arg.value();
      }
      CFunction cfunction = function->Function();
      RestrictedValue::Assign(*ret, cfunction(this, largv, argc));
      for (int i = 0; i < argc; ++i) {
        auto& arg = largv[i];
        if (arg.IsReference()) {
          reinterpret_cast<fml::RefCountedThreadSafeStorage*>(
              arg.value().val_ptr)
              ->Release();
        }
      }
    } else {
      CFunctionBuiltin cfunction_builtin = function->FunctionBuiltin();
      RestrictedValue::Assign(*ret, cfunction_builtin(this));
    }
    heap_.top_ = frame.prev_frame_->register_;
    current_frame_ = frame.prev_frame_;
    if (current_exception_.has_value()) {
      return -1;
    }
    return 1;
  } else {
    return 0;
  }
}

// report log box, but the program continues running
void VMContext::ReportLogBox(const std::string& exception_info, int& pc) {
  base::InlineVector<int, 32> frame_pc_;
  Frame* exception_frame = current_frame_;
  this->exception_info_ = exception_info;
  exception_info_.erase(exception_info_.find_last_not_of('\n') + 1,
                        exception_info_.size());
  exception_info_ = exception_info_ + "\n\n";
  frame_pc_.push_back(pc - 1);
  Frame* current_frame = current_frame_;
  while (current_frame) {
    current_frame = current_frame->prev_frame_;
    if (current_frame == current_frame->prev_frame_) break;
    frame_pc_.push_back(current_frame->current_pc_ - 1);
  }
  exception_info_.erase(exception_info_.find_last_not_of('\n') + 1,
                        exception_info_.size());
  this->exception_info_ += (" function name backtrace:\n" +
                            BuildBackTrace(frame_pc_, exception_frame));
  exception_info_ = "lepus exception:\n\n" + exception_info_;
  LOGE("lepus-ReportException: exception happened without catch "
       << this->exception_info_);
  ReportError(exception_info_);
}

bool VMContext::ReportException(const std::string& exception_info, int& pc,
                                int& instruction_length,
                                fml::RefPtr<Closure>& current_frame_closure,
                                Function*& current_frame_function,
                                const Instruction*& current_frame_base,
                                RestrictedValue*& current_frame_regs,
                                bool report_logbox, int32_t err_code) {
  base::InlineVector<int, 32> frame_pc_;
  Frame* exception_frame_ = current_frame_;
  bool find_caught_label = false;
  this->exception_info_ = exception_info;
  exception_info_.erase(exception_info_.find_last_not_of('\n') + 1,
                        exception_info_.size());
  exception_info_ = exception_info_ + "\n\n";
  frame_pc_.push_back(pc - 1);
  while (current_frame_) {
    Frame* current_frame = current_frame_;
    const Instruction* base = current_frame->instruction_;
    const Instruction* end = current_frame->end_;
    int length = static_cast<int>(end - base);
    int current_pc = current_frame->current_pc_;
    while (current_pc < length) {
      Instruction i = *(base + current_pc);
      current_pc++;
      current_frame->current_pc_ = current_pc;
      if (Instruction::GetOpCode(i) == TypeLabel_Catch) {
        if (unlikely(!current_frame_->closure_ ||
                     !current_frame_->closure_->function())) {
          break;
        }
        pc = current_pc;
        find_caught_label = true;
        this->exception_info_ += (" function name backtrace:\n" +
                                  BuildBackTrace(frame_pc_, exception_frame_));
        instruction_length = static_cast<int>(current_frame_->end_ -
                                              current_frame_->instruction_);
        current_frame_closure = current_frame_->closure_;
        current_frame_function = current_frame_closure->function().get();
        current_frame_base = current_frame_->instruction_;
        current_frame_regs = current_frame_->register_;
        break;
      }
    }

    if (current_frame_ == current_frame_->prev_frame_ || find_caught_label) {
      break;
    }
    heap_.top_ = current_frame_->prev_frame_->register_;
    current_frame_ = current_frame_->prev_frame_;
    if (current_frame_ == current_frame_->prev_frame_) break;
    frame_pc_.push_back(current_frame_->current_pc_ - 1);
  }

  if (!find_caught_label) {
    instruction_length =
        static_cast<int>(current_frame_->end_ - current_frame_->instruction_);
    current_frame_base = current_frame_->instruction_;
    current_frame_regs = current_frame_->register_;
    current_frame_closure = current_frame_->closure_;
    current_frame_function = current_frame_closure
                                 ? current_frame_closure->function().get()
                                 : nullptr;
    exception_info_.erase(exception_info_.find_last_not_of('\n') + 1,
                          exception_info_.size());
    this->exception_info_ += (" function name backtrace:\n" +
                              BuildBackTrace(frame_pc_, exception_frame_));
    exception_info_ = "lepus exception:\n\n" + exception_info_;
    LOGE("lepus-ReportException: exception happened without catch "
         << this->exception_info_);
    if (report_logbox) {
      ReportError(exception_info_, err_code);
    }
    return false;
  } else {
    LOGE("lepus-CatchException: " << this->exception_info_);
  }

  return true;
}

std::string VMContext::BuildBackTrace(const base::Vector<int>& pc,
                                      Frame* exception_frame_) {
  Frame* current_frame = exception_frame_;
  std::string backtrace_info;
  size_t index = 0;
  while (current_frame) {
    int current_pc = index >= pc.size() ? -1 : pc[index++];
    fml::RefPtr<Closure> current_closure = current_frame->closure_;
    if (!current_closure.get()) break;
    fml::RefPtr<Function> current_function = current_closure->function();
    if (!current_function.get()) break;

    // if there is no template_debug.json, send line + col
    // else send function id + pc index + template_debug.json url
    if (debug_info_url_.empty()) {
      // line + col
      int32_t line = -1;
      int32_t col = -1;
      current_function->GetLineCol(current_pc, line, col);
      backtrace_info += ("\tat " + current_function->GetFunctionName() + " :" +
                         std::to_string(line) + ":" + std::to_string(col));

    } else {
      // function id + pc_index
      backtrace_info += ("\tat " + current_function->GetFunctionName() + ":" +
                         std::to_string(current_function->GetFunctionId()) +
                         ":" + std::to_string(current_pc));
    }
    current_frame = current_frame->prev_frame_;
    if (current_frame == current_frame->prev_frame_) {
      break;
    } else {
      backtrace_info += "\n";
    }
  }

  if (!debug_info_url_.empty()) {
    // add template_debug.json url to backtrace info
    backtrace_info += "\ntemplate_debug_url:" + debug_info_url_;
  }

  return backtrace_info;
}

void VMContext::SetDebugInfoURL(const std::string& url,
                                const std::string& file_name) {
  debug_info_url_ = url;
  // Context::SetDebugInfoURL(url, file_name);
}

LEPUS_NOT_INLINE void VMContext::RunFrame_Op_Neg_UnlikelyPath(
    RestrictedValue* a) {
  char* endptr;
  double t = strtod(a->CString(), &endptr);
  if (*endptr) {
    a->SetNan(true);
  } else {
    if (t != static_cast<int64_t>(t)) {
      a->SetNumber(-t);
    } else {
      a->SetNumber(-static_cast<int64_t>(t));
    }
  }
}

LEPUS_NOT_INLINE void VMContext::RunFrame_Op_Pos(RestrictedValue* a) {
  if (a->IsString()) {
    char* endptr;
    double t = strtod(a->CString(), &endptr);
    if (*endptr) {
      a->SetNan(true);
    } else {
      if (t != static_cast<int64_t>(t)) {
        a->SetNumber(t);
      } else {
        a->SetNumber(static_cast<int64_t>(t));
      }
    }
  }
}

LEPUS_NOT_INLINE void VMContext::RunFrame_Op_Add_UnlikelyPath_B_Number(
    RestrictedValue* a, RestrictedValue* b, RestrictedValue* c) {
  char buffer[128];
  const char* num_str;
  if ((num_str = base::StringConvertHelper::NumberToString(b->Number(), buffer,
                                                           sizeof(buffer)))) {
    // processed as int
    a->SetString(num_str + c->StdString());
  } else {
    std::ostringstream stm;
    if (b->IsInt64()) {
      stm << UnsafeOp::TypeSure::GetInt64(*b);
    } else {
      stm << base::StringConvertHelper::DoubleToString(b->Number());
    }
    stm << c->StdString();
    a->SetString(stm.str());
  }
}

LEPUS_NOT_INLINE void VMContext::RunFrame_Op_Add_UnlikelyPath_C_Number(
    RestrictedValue* a, RestrictedValue* b, RestrictedValue* c) {
  char buffer[128];
  const char* num_str;
  if ((num_str = base::StringConvertHelper::NumberToString(c->Number(), buffer,
                                                           sizeof(buffer)))) {
    // processed as int
    a->SetString(b->StdString() + num_str);
  } else {
    std::ostringstream stm;
    stm << b->StdString();
    if (c->IsInt64()) {
      stm << UnsafeOp::TypeSure::GetInt64(*c);
    } else {
      stm << base::StringConvertHelper::DoubleToString(c->Number());
    }
    a->SetString(stm.str());
  }
}

LEPUS_NOT_INLINE void VMContext::RunFrame_Op_Mod(RunFrameContext& ctx) {
  GET_REGISTER_ABC_FROM_CTX(ctx);

  if (c->Number() == 0) {
    a->SetNil();
    LOGE("lepus-mode: mod 0");
    return;
  }
  RestrictedValue b_tmp = *b;
  RestrictedValue c_tmp = *c;
  if (b->IsInt64() && c->IsInt64()) {
    a->SetNumber(UnsafeOp::TypeSure::GetInt64(*b) /
                 UnsafeOp::TypeSure::GetInt64(*c));
    a->SetNumber(UnsafeOp::TypeSure::GetInt64(b_tmp) -
                 UnsafeOp::TypeSure::GetInt64(*a) *
                     UnsafeOp::TypeSure::GetInt64(c_tmp));
  } else {
    a->SetNumber(int(b->Number() / c->Number()));
    a->SetNumber(b_tmp.Number() - a->Number() * c_tmp.Number());
  }
}

LEPUS_NOT_INLINE void VMContext::RunFrame_Op_Pow(RunFrameContext& ctx) {
  GET_REGISTER_ABC_FROM_CTX(ctx);

  if (b->IsInt64() && c->IsInt64()) {
    a->SetNumber(static_cast<int64_t>(pow(UnsafeOp::TypeSure::GetInt64(*b),
                                          UnsafeOp::TypeSure::GetInt64(*c))));
  } else if (b->IsNumber() && c->IsNumber()) {
    a->SetNumber(pow(b->Number(), c->Number()));
  }
}

LEPUS_NOT_INLINE void VMContext::RunFrame_Op_BitOr(RunFrameContext& ctx) {
  GET_REGISTER_ABC_FROM_CTX(ctx);

  if (b->IsInt64() && c->IsInt64()) {
    a->SetNumber(UnsafeOp::TypeSure::GetInt64(*b) |
                 UnsafeOp::TypeSure::GetInt64(*c));
  } else if (b->IsNumber() && c->IsNumber()) {
    int64_t x = static_cast<int64_t>(b->Number()) & 0xffffffff;
    int64_t y = static_cast<int64_t>(c->Number()) & 0xffffffff;
    a->SetNumber(x | y);
  }
}

LEPUS_NOT_INLINE void VMContext::RunFrame_Op_BitAnd(RunFrameContext& ctx) {
  GET_REGISTER_ABC_FROM_CTX(ctx);

  if (b->IsInt64() && c->IsInt64()) {
    a->SetNumber(UnsafeOp::TypeSure::GetInt64(*b) &
                 UnsafeOp::TypeSure::GetInt64(*c));
  } else if (b->IsNumber() && c->IsNumber()) {
    int64_t x = static_cast<int64_t>(b->Number()) & 0xffffffff;
    int64_t y = static_cast<int64_t>(c->Number()) & 0xffffffff;
    a->SetNumber(x & y);
  }
}

LEPUS_NOT_INLINE void VMContext::RunFrame_Op_BitXor(RunFrameContext& ctx) {
  GET_REGISTER_ABC_FROM_CTX(ctx);

  if (b->IsInt64() && c->IsInt64()) {
    a->SetNumber(UnsafeOp::TypeSure::GetInt64(*b) ^
                 UnsafeOp::TypeSure::GetInt64(*c));
  } else if (b->IsNumber() && c->IsNumber()) {
    int64_t x = static_cast<int64_t>(b->Number()) & 0xffffffff;
    int64_t y = static_cast<int64_t>(c->Number()) & 0xffffffff;
    a->SetNumber(x ^ y);
  }
}

LEPUS_NOT_INLINE void VMContext::RunFrame_Op_GetTable_UnlikelyPath_String(
    RestrictedValue* a, RestrictedValue* b, RestrictedValue* c) {
  if (c->IsNumber()) {
    auto b_str = b->String();
    int index = c->Number();
    DCHECK(index >= 0);
    if (static_cast<size_t>(index) >= b_str.length_utf16()) {
      a->SetString(base::String());
    } else {
      auto c_offset =
          base::Utf8IndexToCIndexForUtf16(b_str.c_str(), b_str.length(), index);
      auto result_begin = b_str.c_str() + c_offset;
      auto result_len = *result_begin != 0
                            ? (base::InlineUTF8SequenceLength(*result_begin))
                            : 0;
      a->SetString(base::String(result_begin, result_len));
    }
  } else {
    a->SetNil();
  }
}

LEPUS_NOT_INLINE bool VMContext::RunFrame_Op_CreateBlockContext(
    RunFrameContext& ctx, const fml::RefPtr<Closure>& current_closure) {
  if (unlikely(!current_closure)) {
    return false;
  }
  auto* a = GET_REGISTER_A_FROM_CTX(ctx);
  long array_size = Instruction::GetParamB(ctx.i) + 1;

  a->SetArray(CArray::Create());
  a->Array()->resize(array_size);
  auto pre_context = current_closure->GetContext();

  a->SetProperty(0, pre_context);
  for (auto i = 1; i < array_size; i++) {
    a->SetProperty(i, pre_context.GetProperty(i));
  }
  closure_context_ = *a;
  return true;
}

LEPUS_NOT_INLINE void VMContext::RunFrame_Label_EnterBlock(
    fml::RefPtr<Closure>& closure) {
  closure->SetContext(closure_context_);
  if (!closure_context_.IsNil()) {
    closures_.AddClosure(closure, executed_);
  }
  block_context_.push(PrepareClosureContext(closure));
}

LEPUS_NOT_INLINE bool VMContext::RunFrame_Label_LeaveBlock() {
  if (unlikely(block_context_.empty() || !closure_context_.IsArray())) {
    return false;
  }
  RestrictedValue current_context = std::move(closure_context_);
  long array_size = current_context.Array()->size();
  closure_context_ = std::move(block_context_.top());
  for (auto i = 1; i < array_size; i++) {
    closure_context_.SetProperty(i, current_context.GetProperty(i));
  }
  block_context_.pop();
  return true;
}

void VMContext::RunFrame() {
  // NOTE: Instruction opcodes are encoded as a single byte (0..255).
  // TypeOpCount is smaller than LEPUS_OPCODE_TABLE_SIZE, so we must guard
  // dispatch against invalid opcodes coming from untrusted bytecode. Use a
  // LEPUS_OPCODE_TABLE_SIZE-entry table and map all out-of-range opcodes to the
  // default handler to avoid OOB reads and indirect-branch hijacking.
  static const void* const dispatch_table[LEPUS_OPCODE_TABLE_SIZE] = {
      &&case_default,
#define DEF_OPCODE(x) &&case_##x,
#define DEF_NEW_OPCODE(x) &&case_##x,
#include "core/runtime/lepus/lepus_bytecode_def.h"
#undef DEF_OPCODE
#undef DEF_NEW_OPCODE
      [TypeOpCount... LEPUS_MAX_OPCODE] = &&case_invalid_opcode,
  };
  static const void* const debugger_dispatch_table[LEPUS_OPCODE_TABLE_SIZE] = {
      &&case_default,
      [1 ...(TypeOpCount - 1)] = &&case_debug,
      [TypeOpCount... LEPUS_MAX_OPCODE] = &&case_invalid_opcode,
  };
  if (current_frame_ == nullptr) return;
  const void** current_dispatch_table;
  if (unlikely(is_debug_enabled_)) {
    current_dispatch_table = const_cast<const void**>(debugger_dispatch_table);
  } else {
    current_dispatch_table = const_cast<const void**>(dispatch_table);
  }
  // Retain the frame's validated immutable closure reference; never re-read a
  // mutable caller register slot while the frame is live.
  fml::RefPtr<Closure> closure = current_frame_->closure_;
  if (unlikely(!closure || !closure->function())) {
    if (current_frame_->return_ != nullptr) {
      current_frame_->return_->SetNil();
    }
    return;
  }
  Function* function = closure->function().get();
  const Instruction* base = current_frame_->instruction_;
  if (base == nullptr) {
    if (current_frame_->return_ != nullptr) {
      current_frame_->return_->SetNil();
    }
    return;
  }
  auto* regs = current_frame_->register_;
  __builtin_prefetch(base);
  __builtin_prefetch(regs);
  int length =
      static_cast<int>(current_frame_->end_ - current_frame_->instruction_);
  int pc = 0;
  VMContext::ContextScope vcs(this, closure);
  RunFrameContext run_frame_ctx{.regs = regs};
  Instruction i;

  while (true) {
#define SWITCH(opcode) \
  i = *(base + pc);    \
  pc++;                \
  goto* current_dispatch_table[opcode];
#define CASE(op) case_##op
#define BREAK SWITCH(Instruction::GetOpCode(i))
    SWITCH(Instruction::GetOpCode(i)) {
      CASE(TypeOp_LoadNil) : {
        // LoadNil is not extracted as RunFrame_Op_LoadNil() because it is
        // definitely executed frequently.
        // LoadNil use reg_b to decide actions:
        // 0: load nil
        // 1: load undefined when enable_null_prop_ad_undef_ is true
        // 2: load top level variables in globalThis
        // 3: load "lynx" in global_ as lynx
        GET_REGISTER_A(i);
        long reg_b = Instruction::GetParamB(i);
        if (likely(reg_b == 0)) {
        } else if (reg_b == 1) {
          if (unlikely(enable_null_prop_as_undef_)) {
            a->SetUndefined();
            goto done_LoadNil;
          }
        } else if (reg_b == 2) {
          *a = GetTopLevelVariable();
          goto done_LoadNil;
        } else if (reg_b == 3) {
          // Now, only generate reg_b==3 when targetSdkVersion >= 2.8.
          // Detail can be seen in code_generator.c. So the possible
          // scenarios are as follows
          // clang-format off
          // sdkVersion    targetSdkVersion    expectations
          //  < 2.8         < 2.8             will not generate reg_b==3, no bugs
          //  < 2.8         >= 2.8            will report error since targetSdkVersion > sdkVersion, no bugs
          //  >= 2.8        < 2.8             will not generate reg_b==3, no bugs
          //  >= 2.8        >= 2.8            will generate reg_b==3, and sdk >= 2.8 can handle this, no bugs.
          // clang-format on
          BASE_STATIC_STRING_DECL(kGlobalLynx, "lynx");
          auto* ptr = SearchGlobalData(kGlobalLynx);
          if (ptr != nullptr) {
            *a = *ptr;
            goto done_LoadNil;
          }
        }
        a->SetNil();  // Default LoadNil
      }
    done_LoadNil:
      BREAK;
      CASE(TypeOp_SetCatchId) : {
        GET_REGISTER_A(i);
        a->SetString(std::move(exception_info_));
      }
      BREAK;
      CASE(TypeOp_LoadConst) : {
        GET_REGISTER_A(i);
        const size_t index = static_cast<size_t>(Instruction::GetParamBx(i));
        auto* b = function->GetConstValue(index);
        if (unlikely(b == nullptr)) {
          TYPE_GUARD_TRAP(MakeInvalidBytecodeIndexMessage(
              "constant", index, function->GetConstValue().size()));
        }
        RestrictedValue::Assign(*a, *b);
      }
      BREAK;
      CASE(TypeOp_LoadSmallInt) : {
        GET_REGISTER_A(i);
        const int16_t imm16 =
            static_cast<int16_t>(lynx::lepus::Instruction::GetParamBx(i));
        a->SetNumber(static_cast<int64_t>(imm16));
      }
      BREAK;
      CASE(TypeOp_Move) : {
        GET_REGISTER_A(i);
        GET_REGISTER_B(i);
        RestrictedValue::Assign(*a, *b);
      }
      BREAK;
      CASE(TypeOp_GetContextSlot) : CASE(TypeOp_SetContextSlot) : {
        GET_REGISTER_A(i);
        long index = Instruction::GetParamB(i);
        long offset = Instruction::GetParamC(i);
        auto op_code = Instruction::GetOpCode(i);
        auto* array = closure->GetContext().Array().get();
        while (offset > 0) {
          array = array->get(0).Array().get();
          offset--;
        }
        if (op_code == TypeOp_GetContextSlot) {
          *a = array->get(index);
        } else {
          array->set(static_cast<int>(index), *a);
        }
      }
      BREAK;
      CASE(TypeOp_GetToplevelClosureVar) : {
        GET_REGISTER_A(i);
        const long index = Instruction::GetParamB(i);
        auto* b = GetToplevelSlot(index);
        if (unlikely(b == nullptr)) {
          TYPE_GUARD_TRAP(MakeInvalidBytecodeIndexMessage(
              "toplevel variable", static_cast<size_t>(index),
              static_cast<size_t>(Heap::kBaseHeapSize - 1)));
        }
        RestrictedValue::Assign(*a, *b);
      }
      BREAK;
      CASE(TypeOp_SetToplevelClosureVar) : {
        GET_REGISTER_A(i);
        const long index = Instruction::GetParamB(i);
        auto* b = GetToplevelSlot(index);
        if (unlikely(b == nullptr)) {
          TYPE_GUARD_TRAP(MakeInvalidBytecodeIndexMessage(
              "toplevel variable", static_cast<size_t>(index),
              static_cast<size_t>(Heap::kBaseHeapSize - 1)));
        }
        *b = *a;
      }
      BREAK;
      CASE(TypeOp_GetUpvalue) : {
        GET_REGISTER_A(i);
        const size_t index = static_cast<size_t>(Instruction::GetParamB(i));
        auto* b = GET_UPVALUE_B(i);
        if (unlikely(b == nullptr)) {
          TYPE_GUARD_TRAP(MakeInvalidBytecodeIndexMessage(
              "upvalue", index, closure->GetUpvalues().size()));
        }
        RestrictedValue::Assign(*a, *b);
      }
      BREAK;
      CASE(TypeOp_SetUpvalue) : {
        GET_REGISTER_A(i);
        const size_t index = static_cast<size_t>(Instruction::GetParamB(i));
        auto* b = GET_UPVALUE_B(i);
        if (unlikely(b == nullptr)) {
          TYPE_GUARD_TRAP(MakeInvalidBytecodeIndexMessage(
              "upvalue", index, closure->GetUpvalues().size()));
        }
        *b = *a;
      }
      BREAK;
      CASE(TypeOp_GetGlobal) : {
        GET_REGISTER_A(i);
        const size_t index = static_cast<size_t>(Instruction::GetParamBx(i));
        auto* b = GET_GLOBAL_VALUE(i);
        if (unlikely(b == nullptr)) {
          TYPE_GUARD_TRAP(MakeInvalidBytecodeIndexMessage("global", index,
                                                          global()->size()));
        }
        RestrictedValue::Assign(*a, *b);
      }
      BREAK;
      CASE(TypeOp_SetGlobal) : BREAK;
      CASE(TypeOp_GetBuiltin) : {
        GET_REGISTER_A(i);
        const size_t index = static_cast<size_t>(Instruction::GetParamBx(i));
        auto* b = GET_BUILTIN_VALUE(i);
        if (unlikely(b == nullptr)) {
          TYPE_GUARD_TRAP(MakeInvalidBytecodeIndexMessage("builtin", index,
                                                          builtin()->size()));
        }
        RestrictedValue::Assign(*a, *b);
      }
      BREAK;
      CASE(TypeOp_CallRandom) : {
        GET_REGISTER_A(i);
        GET_REGISTER_C(i);
        long argc = Instruction::GetParamB(i);
        COPY_ARG_RANDOM;
        CALL;
      }
      BREAK;
      CASE(TypeOp_CallRandom3) : {
        GET_REGISTER_A(i);
        GET_REGISTER_C(i);
        long argc = Instruction::GetParamB(i);

        COPY_ARG_RANDOM3;
        CALL;
      }
      BREAK;
      CASE(TypeOp_CallRandom2) : {
        GET_REGISTER_A(i);
        GET_REGISTER_C(i);
        long argc = Instruction::GetParamB(i);

        COPY_ARG_RANDOM2;
        CALL;
      }
      BREAK;
      CASE(TypeOp_CallRandom1) : {
        GET_REGISTER_A(i);
        GET_REGISTER_C(i);
        long argc = Instruction::GetParamB(i);

        COPY_ARG_RANDOM1;
        CALL;
      }
      BREAK;
      CASE(TypeOp_Call1) : {
        GET_REGISTER_ABC(i);
        *(a + 1) = (*b);
        long argc = 1;
        CALL;
      }
      BREAK;
      CASE(TypeOp_Call) : {
        GET_REGISTER_A(i);
        long argc = Instruction::GetParamB(i);
        GET_REGISTER_C(i);
        CALL;
      }
      BREAK;
      CASE(TypeOp_Ret) : {
        if (current_frame_->return_ != nullptr) {
          GET_REGISTER_A(i);
          RestrictedValue::Assign(*current_frame_->return_, *a);
        }
      }
      return;
      CASE(TypeOp_JmpFalse) : {
        GET_REGISTER_A(i);
        if (a->IsFalse()) pc += -1 + Instruction::GetParamsBx(i);
      }
      BREAK;
      CASE(TypeOp_BoolJmpFalse) : {
        GET_REGISTER_A(i);
        if (unlikely(!a->IsBool())) {
          TYPE_GUARD_TRAP("TypeError: expected boolean value");
        }
        if (!UnsafeOp::TypeSure::GetBool(*a))
          pc += -1 + Instruction::GetParamsBx(i);
      }
      BREAK;
      CASE(TypeOp_UnEqualJmpFalse) : {
        GET_REGISTER_A(i);
        GET_REGISTER_C(i);
        bool res = (*a != *c);
        if (!res) {
          pc += -1 + Instruction::GetParamB(i);
        }
      }
      BREAK;
      CASE(TypeOp_UnEqualJmpTrue) : {
        GET_REGISTER_A(i);
        GET_REGISTER_C(i);
        bool res = (*a != *c);
        if (res) {
          pc += -1 + Instruction::GetParamB(i);
        }
      }
      BREAK;
      CASE(TypeOp_EqualJmpFalse) : {
        GET_REGISTER_A(i);
        GET_REGISTER_C(i);
        bool res = false;
        if (a->IsString() && c->IsString()) {
          res = (UnsafeOp::TypeSure::GetStdString(*a) ==
                 UnsafeOp::TypeSure::GetStdString(*c));
        } else {
          res = (*a == *c);
        }
        if (!res) {
          pc += -1 + Instruction::GetParamB(i);
        }
      }
      BREAK;
      CASE(TypeOp_EqualJmpTrue) : {
        GET_REGISTER_A(i);
        GET_REGISTER_C(i);
        bool res = false;
        if (a->IsString() && c->IsString()) {
          res = (UnsafeOp::TypeSure::GetStdString(*a) ==
                 UnsafeOp::TypeSure::GetStdString(*c));
        } else {
          res = (*a == *c);
        }
        if (res) {
          pc += -1 + Instruction::GetParamB(i);
        }
      }
      BREAK;
      CASE(TypeOp_JmpTrue) : {
        GET_REGISTER_A(i);
        if (a->IsTrue()) pc += -1 + Instruction::GetParamsBx(i);
      }
      BREAK;
      CASE(TypeOp_BoolJmpTrue) : {
        GET_REGISTER_A(i);
        if (unlikely(!a->IsBool())) {
          TYPE_GUARD_TRAP("TypeError: expected boolean value");
        }
        if (UnsafeOp::TypeSure::GetBool(*a))
          pc += -1 + Instruction::GetParamsBx(i);
      }
      BREAK;
      CASE(TypeOp_Jmp) : pc += -1 + Instruction::GetParamsBx(i);
      BREAK;
      CASE(TypeLabel_Catch) : BREAK;
      CASE(TypeLabel_Throw) : {
        {
          GET_REGISTER_A(i);
          {
            std::string thrown_msg;
            if (a->IsString()) {
              thrown_msg = a->StdString();
            } else {
              std::ostringstream msg;
              Value(*a).PrintValue(msg);
              thrown_msg = msg.str();
            }
            bool caught = ReportException(thrown_msg, pc, length, closure,
                                          function, base, regs, false);
            if (caught) {
              continue;
            }
            return;
          }
        }
        BREAK;
      }
      CASE(TypeOp_Closure) : {
        GET_REGISTER_A(i);
        long index = Instruction::GetParamBx(i);
        std::string closure_error;
        if (unlikely(!GenerateClosure(a, index, closure_error))) {
          TYPE_GUARD_TRAP(closure_error);
        }
      }
      BREAK;
      CASE(TypeOp_SetContextSlotMove) : {
        GET_REGISTER_A(i);
        long array_index = Instruction::GetParamB(i);
        GET_REGISTER_C(i);
        a->Array()->set(static_cast<int>(array_index), *c);
      }
      BREAK;
      CASE(TypeOp_GetContextSlotMove) : {
        GET_REGISTER_A(i);
        long array_index = Instruction::GetParamB(i);
        GET_REGISTER_C(i);
        RestrictedValue::Assign(*a, c->Array()->get(array_index));
      }
      BREAK;
      CASE(TypeOp_Typeof) : {
        GET_REGISTER_A(i);
        TYPE_OF(a, a);
      }
      BREAK;
      CASE(TypeOp_Typeof2) : {
        GET_REGISTER_A(i);
        GET_REGISTER_B(i);
        TYPE_OF(a, b);
      }
      BREAK;
      CASE(TypeOp_Neg) : {
        GET_REGISTER_A(i);
        if (a->IsInt64()) {
          UnsafeOp::TypeSure::SetInt64(*a, -UnsafeOp::TypeSure::GetInt64(*a));
        } else if (a->IsNumber()) {
          UnsafeOp::NoFree::SetNumber(
              *a, -UnsafeOp::TypeSure::GetNumberDoubleFast(*a));
        } else if (a->IsString()) {
          RunFrame_Op_Neg_UnlikelyPath(a);
        }
      }
      BREAK;
      CASE(TypeOp_Neg2) : {
        GET_REGISTER_A(i);
        GET_REGISTER_B(i);
        // Preserve legacy semantics by copying src to dst first and then
        // applying the same in-place operation.
        RestrictedValue::Assign(*a, *b);
        if (a->IsInt64()) {
          UnsafeOp::TypeSure::SetInt64(*a, -UnsafeOp::TypeSure::GetInt64(*a));
        } else if (a->IsNumber()) {
          UnsafeOp::NoFree::SetNumber(
              *a, -UnsafeOp::TypeSure::GetNumberDoubleFast(*a));
        } else if (a->IsString()) {
          RunFrame_Op_Neg_UnlikelyPath(a);
        }
      }
      BREAK;
      CASE(TypeOp_Pos) : {
        GET_REGISTER_A(i);
        RunFrame_Op_Pos(a);
      }
      BREAK;
      CASE(TypeOp_Pos2) : {
        GET_REGISTER_A(i);
        GET_REGISTER_B(i);
        RestrictedValue::Assign(*a, *b);
        RunFrame_Op_Pos(a);
      }
      BREAK;
      CASE(TypeOp_Not) : {
        GET_REGISTER_A(i);
        a->SetBool(!a->Bool());
      }
      BREAK;
      CASE(TypeOp_Not2) : {
        GET_REGISTER_A(i);
        GET_REGISTER_B(i);
        a->SetBool(!b->Bool());
      }
      BREAK;
      CASE(TypeOp_ToString) : {
        GET_REGISTER_A(i);
        GET_REGISTER_B(i);
        if (b->IsNumber()) {
          char buffer[128];
          const char* num_str = base::StringConvertHelper::NumberToString(
              b->Number(), buffer, sizeof(buffer));
          if (num_str) {
            a->SetString(num_str);
          } else {
            if (b->IsInt64()) {
              a->SetString(std::to_string(UnsafeOp::TypeSure::GetInt64(*b)));
            } else {
              a->SetString(
                  base::StringConvertHelper::DoubleToString(b->Number()));
            }
          }
        } else if (b->IsString()) {
          // Keep the original string value without extra allocations.
          RestrictedValue::Assign(*a, *b);
        } else {
          a->SetString(b->StdString());
        }
      }
      BREAK;
      CASE(TypeOp_BitNot) : {
        GET_REGISTER_A(i);
        if (a->IsInt64()) {
          UnsafeOp::TypeSure::SetInt64(*a, ~(UnsafeOp::TypeSure::GetInt64(*a)));
        } else if (a->IsNumber()) {
          int64_t x = static_cast<int64_t>(a->Number()) & 0xffffffff;
          UnsafeOp::NoFree::SetNumber(*a, ~x);
        }
      }
      BREAK;
      CASE(TypeOp_BitNot2) : {
        GET_REGISTER_A(i);
        GET_REGISTER_B(i);
        RestrictedValue::Assign(*a, *b);
        if (a->IsInt64()) {
          UnsafeOp::TypeSure::SetInt64(*a, ~(UnsafeOp::TypeSure::GetInt64(*a)));
        } else if (a->IsNumber()) {
          int64_t x = static_cast<int64_t>(a->Number()) & 0xffffffff;
          UnsafeOp::NoFree::SetNumber(*a, ~x);
        }
      }
      BREAK;
      CASE(TypeOp_And) : {
        //&&
        GET_REGISTER_ABC(i);
        if (b->IsTrue()) {
          RestrictedValue::Assign(*a, *c);
        } else {
          RestrictedValue::Assign(*a, *b);
        }
      }
      BREAK;
      CASE(TypeOp_Or) : {
        //||
        GET_REGISTER_ABC(i);
        if (!b->IsFalse()) {
          RestrictedValue::Assign(*a, *b);
        } else {
          RestrictedValue::Assign(*a, *c);
        }
      }
      BREAK;
      CASE(TypeOp_Len) : BREAK;
      CASE(TypeOp_AddAnyString) : {
        GET_REGISTER_ABC(i);
        if (unlikely(!c->IsString())) {
          TYPE_GUARD_TRAP("TypeError: expected string");
        }
        double b_value;
        if (b->IsString()) {
          a->SetString(UnsafeOp::TypeSure::GetStdString(*b) +
                       UnsafeOp::TypeSure::GetStdString(*c));
        } else if (b->IsInt64()) {
          RunFrame_Op_Add_UnlikelyPath_B_Number(a, b, c);
        } else if (UnsafeOp::TypeSure::IsNumberDoubleFast(*b, b_value)) {
          RunFrame_Op_Add_UnlikelyPath_B_Number(a, b, c);
        } else {
          a->SetString(b->StdString() + c->StdString());
        }
      }
      BREAK;
      CASE(TypeOp_AddStringAny) : {
        GET_REGISTER_ABC(i);
        if (unlikely(!b->IsString())) {
          TYPE_GUARD_TRAP("TypeError: expected string");
        }
        if (likely(c->IsString())) {
          a->SetString(UnsafeOp::TypeSure::GetStdString(*b) +
                       UnsafeOp::TypeSure::GetStdString(*c));
        } else if (c->IsNumber()) {
          RunFrame_Op_Add_UnlikelyPath_C_Number(a, b, c);
        } else {
          // may string + null or null + string
          a->SetString(b->StdString() + c->StdString());
        }
      }
      BREAK;
      CASE(TypeOp_AddStringString) : {
        GET_REGISTER_ABC(i);
        if (unlikely(!b->IsString() || !c->IsString())) {
          TYPE_GUARD_TRAP("TypeError: expected string operands");
        }
        a->SetString(UnsafeOp::TypeSure::GetStdString(*b) +
                     UnsafeOp::TypeSure::GetStdString(*c));
      }
      BREAK;
      CASE(TypeOp_Add) : {
        GET_REGISTER_ABC(i);
        double b_value;
        double c_value;
        // most cases are string + string
        // some cases are int + string
        // we just optimized those two case
        if (b->IsString()) {
          if (likely(c->IsString())) {
            a->SetString(UnsafeOp::TypeSure::GetStdString(*b) +
                         UnsafeOp::TypeSure::GetStdString(*c));
          } else if (c->IsNumber()) {
            RunFrame_Op_Add_UnlikelyPath_C_Number(a, b, c);
          } else {
            // may string + null or null + string
            a->SetString(b->StdString() + c->StdString());
          }
        } else if (b->IsInt64()) {
          if (likely(c->IsInt64())) {
            a->SetNumber(UnsafeOp::TypeSure::GetInt64(*b) +
                         UnsafeOp::TypeSure::GetInt64(*c));
          } else if (UnsafeOp::TypeSure::IsNumberDoubleFast(*c, c_value)) {
            a->SetNumber(static_cast<double>(UnsafeOp::TypeSure::GetInt64(*b)) +
                         c_value);
          } else {
            RunFrame_Op_Add_UnlikelyPath_B_Number(a, b, c);
          }
        } else if (UnsafeOp::TypeSure::IsNumberDoubleFast(*b, b_value)) {
          if (likely(UnsafeOp::TypeSure::IsNumberDoubleFast(*c, c_value))) {
            a->SetNumber(b_value + c_value);
          } else {
            RunFrame_Op_Add_UnlikelyPath_B_Number(a, b, c);
          }
        } else if (c->IsNumber()) {
          RunFrame_Op_Add_UnlikelyPath_C_Number(a, b, c);
        } else {
          // may string + null or null + string
          a->SetString(b->StdString() + c->StdString());
        }
      }
      BREAK;
      CASE(TypeOp_Sub) : {
        GET_REGISTER_ABC(i);
        if (b->IsInt64() && c->IsInt64()) {
          a->SetNumber(UnsafeOp::TypeSure::GetInt64(*b) -
                       UnsafeOp::TypeSure::GetInt64(*c));
        } else {
          a->SetNumber(UnsafeOp::TypeSure::GetNumberFast(*b) -
                       UnsafeOp::TypeSure::GetNumberFast(*c));
        }
      }
      BREAK;
      CASE(TypeOp_Mul) : {
        GET_REGISTER_ABC(i);
        if (b->IsInt64() && c->IsInt64()) {
          a->SetNumber(UnsafeOp::TypeSure::GetInt64(*b) *
                       UnsafeOp::TypeSure::GetInt64(*c));
        } else {
          a->SetNumber(UnsafeOp::TypeSure::GetNumberFast(*b) *
                       UnsafeOp::TypeSure::GetNumberFast(*c));
        }
      }
      BREAK;
      CASE(TypeOp_Div) : {
        GET_REGISTER_ABC(i);
        auto cvalue = UnsafeOp::TypeSure::GetNumberFast(*c);
        if (unlikely(cvalue == 0)) {
          a->SetNil();
          LOGE("lepus-div: div 0");
          BREAK;
        }
        double ans = UnsafeOp::TypeSure::GetNumberFast(*b) / cvalue;
        if (lynx::base::StringConvertHelper::IsInt64Double(ans)) {
          a->SetNumber(static_cast<int64_t>(ans));
        } else {
          a->SetNumber(ans);
        }
      }
      BREAK;
      CASE(TypeOp_Pow) : run_frame_ctx.i = i;
      RunFrame_Op_Pow(run_frame_ctx);
      BREAK;
      CASE(TypeOp_Mod) : run_frame_ctx.i = i;
      RunFrame_Op_Mod(run_frame_ctx);
      BREAK;
      CASE(TypeOp_BitOr) : run_frame_ctx.i = i;
      RunFrame_Op_BitOr(run_frame_ctx);
      BREAK;
      CASE(TypeOp_BitAnd) : run_frame_ctx.i = i;
      RunFrame_Op_BitAnd(run_frame_ctx);
      BREAK;
      CASE(TypeOp_BitXor) : run_frame_ctx.i = i;
      RunFrame_Op_BitXor(run_frame_ctx);
      BREAK;
      CASE(TypeOp_Less) : {
        GET_REGISTER_ABC(i);
        if (b->IsNumber() && c->IsNumber()) {
          a->SetBool(UnsafeOp::TypeSure::GetNumberFast(*b) <
                     UnsafeOp::TypeSure::GetNumberFast(*c));
        } else if (b->IsString() && c->IsString()) {
          a->SetBool(UnsafeOp::TypeSure::GetStdString(*b) <
                     UnsafeOp::TypeSure::GetStdString(*c));
        } else {
          a->SetBool(false);
        }
      }
      BREAK;
      CASE(TypeOp_Greater) : {
        GET_REGISTER_ABC(i);
        if (b->IsNumber() && c->IsNumber()) {
          a->SetBool(UnsafeOp::TypeSure::GetNumberFast(*b) >
                     UnsafeOp::TypeSure::GetNumberFast(*c));
        } else if (b->IsString() && c->IsString()) {
          a->SetBool(UnsafeOp::TypeSure::GetStdString(*b) >
                     UnsafeOp::TypeSure::GetStdString(*c));
        } else {
          a->SetBool(false);
        }
      }
      BREAK;
      CASE(TypeOp_Equal) : CASE(TypeOp_AbsEqual) : {
        GET_REGISTER_ABC(i);
        if (b->IsString() && c->IsString()) {
          a->SetBool(UnsafeOp::TypeSure::GetStdString(*b) ==
                     UnsafeOp::TypeSure::GetStdString(*c));
        } else {
          a->SetBool(*b == *c);
        }
      }
      BREAK;
      CASE(TypeOp_EqualString) : {
        GET_REGISTER_ABC(i);
        if (unlikely(!b->IsString() || !c->IsString())) {
          TYPE_GUARD_TRAP("TypeError: expected string operands");
        }
        a->SetBool(UnsafeOp::TypeSure::GetStdString(*b) ==
                   UnsafeOp::TypeSure::GetStdString(*c));
      }
      BREAK;
      CASE(TypeOp_UnEqual) : CASE(TypeOp_AbsUnEqual) : {
        GET_REGISTER_ABC(i);
        a->SetBool(*b != *c);
      }
      BREAK;
      CASE(TypeOp_UnEqualString) : {
        GET_REGISTER_ABC(i);
        if (unlikely(!b->IsString() || !c->IsString())) {
          TYPE_GUARD_TRAP("TypeError: expected string operands");
        }
        a->SetBool(UnsafeOp::TypeSure::GetStdString(*b) !=
                   UnsafeOp::TypeSure::GetStdString(*c));
      }
      BREAK;
      CASE(TypeOp_LessEqual) : {
        GET_REGISTER_ABC(i);
        if (b->IsNumber() && c->IsNumber()) {
          a->SetBool(UnsafeOp::TypeSure::GetNumberFast(*b) <=
                     UnsafeOp::TypeSure::GetNumberFast(*c));
        } else if (b->IsString() && c->IsString()) {
          a->SetBool(UnsafeOp::TypeSure::GetStdString(*b) <=
                     UnsafeOp::TypeSure::GetStdString(*c));
        } else {
          a->SetBool(false);
        }
      }
      BREAK;
      CASE(TypeOp_GreaterEqual) : {
        GET_REGISTER_ABC(i);
        if (b->IsNumber() && c->IsNumber()) {
          a->SetBool(UnsafeOp::TypeSure::GetNumberFast(*b) >=
                     UnsafeOp::TypeSure::GetNumberFast(*c));
        } else if (b->IsString() && c->IsString()) {
          a->SetBool(UnsafeOp::TypeSure::GetStdString(*b) >=
                     UnsafeOp::TypeSure::GetStdString(*c));
        } else {
          a->SetBool(false);
        }
      }
      BREAK;
      CASE(TypeOp_NewArray) : {
        GET_REGISTER_A(i);
        long argc = Instruction::GetParamB(i);
        auto arr = CArray::Create();
        arr->reserve(argc);
        for (int i = 0; i < argc; ++i) {
          arr->push_back(*(a + i + 1));
        }
        a->SetArray(std::move(arr));
      }
      BREAK;
      CASE(TypeOp_NewArrayConsecutive) : {
        GET_REGISTER_A(i);
        GET_REGISTER_C(i);
        long argc = Instruction::GetParamB(i);
        auto arr = CArray::Create();
        arr->reserve(argc);
        for (int i = 0; i < argc; ++i) {
          arr->push_back(*(c + i));
        }
        a->SetArray(std::move(arr));
      }
      BREAK;
      CASE(TypeOp_NewArrayRandom) : {
        GET_REGISTER_A(i);
        long argc = Instruction::GetParamB(i);
        auto arr = CArray::Create();
        arr->reserve(argc);

        auto full_inst_count = argc / 4;
        auto* local_base = base;
        int local_pc = pc;

        for (auto inst = 0; inst < full_inst_count; ++inst) {
          i = *(local_base + local_pc++);
          GET_REGISTER_OP_AND_XYZ(i);
          arr->push_back(*d);
          arr->push_back(*x);
          arr->push_back(*y);
          arr->push_back(*z);
        }
        pc = local_pc;
        a->SetArray(std::move(arr));
      }
      BREAK;
      CASE(TypeOp_NewArrayRandom1) : {
        GET_REGISTER_A(i);
        long argc = Instruction::GetParamB(i);
        auto arr = CArray::Create();
        arr->reserve(argc);

        auto full_inst_count = argc / 4;
        auto* local_base = base;
        int local_pc = pc;

        for (auto inst = 0; inst < full_inst_count; ++inst) {
          i = *(local_base + local_pc++);
          GET_REGISTER_OP_AND_XYZ(i);
          arr->push_back(*d);
          arr->push_back(*x);
          arr->push_back(*y);
          arr->push_back(*z);
        }

        i = *(local_base + local_pc++);
        GET_REGISTER_OPCODE(i);
        arr->push_back(*d);

        pc = local_pc;
        a->SetArray(std::move(arr));
      }
      BREAK;
      CASE(TypeOp_NewArrayRandom2) : {
        GET_REGISTER_A(i);
        long argc = Instruction::GetParamB(i);
        auto arr = CArray::Create();
        arr->reserve(argc);

        auto full_inst_count = argc / 4;
        auto* local_base = base;
        int local_pc = pc;

        for (auto inst = 0; inst < full_inst_count; ++inst) {
          i = *(local_base + local_pc++);
          GET_REGISTER_OP_AND_XYZ(i);
          arr->push_back(*d);
          arr->push_back(*x);
          arr->push_back(*y);
          arr->push_back(*z);
        }

        i = *(local_base + local_pc++);
        GET_REGISTER_OPCODE(i);
        GET_REGISTER_X(i);
        arr->push_back(*d);
        arr->push_back(*x);

        pc = local_pc;
        a->SetArray(std::move(arr));
      }
      BREAK;
      CASE(TypeOp_NewArrayRandom3) : {
        GET_REGISTER_A(i);
        long argc = Instruction::GetParamB(i);
        auto arr = CArray::Create();
        arr->reserve(argc);

        auto full_inst_count = argc / 4;
        auto* local_base = base;
        int local_pc = pc;

        for (auto inst = 0; inst < full_inst_count; ++inst) {
          i = *(local_base + local_pc++);
          GET_REGISTER_OP_AND_XYZ(i);
          arr->push_back(*d);
          arr->push_back(*x);
          arr->push_back(*y);
          arr->push_back(*z);
        }

        i = *(local_base + local_pc++);
        GET_REGISTER_OP_AND_XY(i);
        arr->push_back(*d);
        arr->push_back(*x);
        arr->push_back(*y);

        pc = local_pc;
        a->SetArray(std::move(arr));
      }
      BREAK;
      CASE(TypeOp_CreateContext) : {
        GET_REGISTER_A(i);
        // context + data
        {
          long array_size = Instruction::GetParamB(i) + 1;
          auto arr = CArray::Create();
          arr->resize(array_size);
          arr->set(0, closure->GetContext());
          a->SetArray(std::move(arr));
        }
        RestrictedValue::Assign(closure_context_, *a);
      }
      BREAK;
      CASE(TypeOp_PushContext) : {
        GET_REGISTER_A(i);
        context_.push(*a);
      }
      BREAK;
      CASE(TypeOp_PopContext) : {
        if (unlikely(context_.empty())) {
          TYPE_GUARD_TRAP("Invalid Lepus context stack pop.");
        }
        context_.pop();
        BREAK;
      }
      CASE(TypeOp_NewTable) : {
        GET_REGISTER_A(i);
        a->SetTable(Dictionary::Create());
      }
      BREAK;
      CASE(TypeOp_SetObjectString) : {
        GET_REGISTER_ABC(i);
        if (unlikely(!a->IsTable() || !b->IsString())) {
          TYPE_GUARD_TRAP("TypeError: expected table and string key");
        }
        UnsafeOp::TypeSure::GetTable(*a)->SetValue(
            UnsafeOp::TypeSure::GetString(*b), *c);
      }
      BREAK;
      CASE(TypeOp_SetObjectConstString) : {
        GET_REGISTER_A(i);
        GET_REGISTER_C(i);
        const size_t index = static_cast<size_t>(Instruction::GetParamB(i));
        const Value* const_key = function->GetConstValue(index);
        if (unlikely(const_key == nullptr)) {
          TYPE_GUARD_TRAP(MakeInvalidBytecodeIndexMessage(
              "constant", index, function->GetConstValue().size()));
        }
        if (unlikely(!a->IsTable() || !const_key->IsString())) {
          TYPE_GUARD_TRAP("TypeError: expected table and string key");
        }
        auto key = base::String::Unsafe::ConstructWeakRefStringFromRawRef(
            reinterpret_cast<base::RefCountedStringImpl*>(
                const_key->value().val_ptr));
        UnsafeOp::TypeSure::GetTable(*a)->SetValue(key, *c);
      }
      BREAK;
      CASE(TypeOp_SetObjectNumber) : {
        GET_REGISTER_ABC(i);
        std::ostringstream s;
        s << b->Number();
        a->Table()->SetValue(s.str(), *c);
      }
      BREAK;
      CASE(TypeOp_SetTableNumber) : {
        GET_REGISTER_ABC(i);
        if (a->IsArray()) {
          if (likely(b->IsInt64())) {
            UnsafeOp::TypeSure::GetArray(*a)->set(
                UnsafeOp::TypeSure::GetInt64(*b), *c);
          } else if (b->IsNumber()) {
            UnsafeOp::TypeSure::GetArray(*a)->set(
                static_cast<size_t>(
                    UnsafeOp::TypeSure::GetNumberDoubleFast(*b)),
                *c);
          }
        } else if (a->IsTable() && b->IsNumber()) {
          std::ostringstream s;
          s << b->Number();
          a->Table()->SetValue(s.str(), *c);
        }
      }
      BREAK;
      CASE(TypeOp_SetTable) : {
        GET_REGISTER_ABC(i);
        if (a->IsTable() && b->IsString()) {
          UnsafeOp::TypeSure::GetTable(*a)->SetValue(
              UnsafeOp::TypeSure::GetString(*b), *c);
        } else if (a->IsArray()) {
          if (likely(b->IsInt64())) {
            UnsafeOp::TypeSure::GetArray(*a)->set(
                UnsafeOp::TypeSure::GetInt64(*b), *c);
          } else if (b->IsNumber()) {
            UnsafeOp::TypeSure::GetArray(*a)->set(
                static_cast<size_t>(
                    UnsafeOp::TypeSure::GetNumberDoubleFast(*b)),
                *c);
          }
        } else if (a->IsTable() && b->IsNumber()) {
          std::ostringstream s;
          s << b->Number();
          a->Table()->SetValue(s.str(), *c);
        }
      }
      BREAK;
      CASE(TypeOp_GetArrayInt64) : {
        GET_REGISTER_ABC(i);
        if (unlikely(!b->IsArray() || !c->IsInt64())) {
          TYPE_GUARD_TRAP("TypeError: expected array and integer index");
        }
        auto arr = UnsafeOp::TypeSure::GetArray(*b);
        RestrictedValue::Assign(*a, arr->get(UnsafeOp::TypeSure::GetInt64(*c)));
      }
      BREAK;
      CASE(TypeOp_GetObjectString) : {
        GET_REGISTER_ABC(i);
        if (unlikely(!b->IsTable() || !c->IsString())) {
          TYPE_GUARD_TRAP("TypeError: expected table and string key");
        }
        auto tbl = UnsafeOp::TypeSure::GetTable(*b);
        RestrictedValue::Assign(
            *a,
            enable_null_prop_as_undef_
                ? tbl->GetValueOrUndefined(UnsafeOp::TypeSure::GetString(*c))
                : tbl->GetValue(UnsafeOp::TypeSure::GetString(*c)));
      }
      BREAK;
      CASE(TypeOp_GetObjectNumber) : {
        GET_REGISTER_ABC(i);
        if (unlikely(!b->IsTable())) {
          TYPE_GUARD_TRAP("TypeError: expected table");
        }
        auto tbl = UnsafeOp::TypeSure::GetTable(*b);
        std::ostringstream s;
        s << c->Number();
        *a = enable_null_prop_as_undef_ ? tbl->GetValueOrUndefined(s.str())
                                        : tbl->GetValue(s.str());
      }
      BREAK;
      CASE(TypeOp_GetStringLength) : {
        GET_REGISTER_A(i);
        GET_REGISTER_B(i);
        if (unlikely(!b->IsString())) {
          TYPE_GUARD_TRAP("TypeError: expected string");
        }
        a->SetNumber(static_cast<int64_t>(
            UnsafeOp::TypeSure::GetString(*b).length_utf16()));
        BREAK;
      }
      CASE(TypeOp_DeepClone) : {
        GET_REGISTER_A(i);
        GET_REGISTER_B(i);
        if (b->IsArray()) {
          auto src_arr = UnsafeOp::TypeSure::GetArray(*b);
          auto dst_arr = CArray::Create();
          dst_arr->reserve(static_cast<long>(src_arr->size()));
          for (size_t idx = 0; idx < src_arr->size(); ++idx) {
            dst_arr->push_back(src_arr->get(idx));
          }
          RestrictedValue::Assign(*a, RestrictedValue(std::move(dst_arr)));
        } else if (b->IsTable()) {
          auto src_tbl = UnsafeOp::TypeSure::GetTable(*b);
          auto dst_tbl = Dictionary::Create();
          dst_tbl->reserve(src_tbl->size());
          src_tbl->for_each([&](const auto& key, const auto& value) {
            dst_tbl->SetValue(key, value);
          });
          RestrictedValue::Assign(*a, RestrictedValue(std::move(dst_tbl)));
        } else {
          *a = *b;
        }
      }
      BREAK;
      CASE(TypeOp_GetBuiltinFunc) : {
        GET_REGISTER_ABC(i);
        if (likely(c->IsString())) {
          if (unlikely(!b->IsBuiltinFunctionTable())) {
            TYPE_GUARD_TRAP("TypeError: expected builtin function table");
          }
          RestrictedValue::Assign(*a, b->FunctionTable()->GetFunction(
                                          UnsafeOp::TypeSure::GetString(*c)));
        } else {
          a->SetNil();
        }
      }
      BREAK;
      CASE(TypeOp_GetTable) : {
        GET_REGISTER_ABC(i);

        if (b->IsTable()) {
          auto tbl = UnsafeOp::TypeSure::GetTable(*b);
          if (likely(c->IsString())) {
            RestrictedValue::Assign(
                *a, enable_null_prop_as_undef_
                        ? tbl->GetValueOrUndefined(
                              UnsafeOp::TypeSure::GetString(*c))
                        : tbl->GetValue(UnsafeOp::TypeSure::GetString(*c)));
          } else if (c->IsNumber()) {
            std::ostringstream s;
            s << c->Number();
            *a = enable_null_prop_as_undef_ ? tbl->GetValueOrUndefined(s.str())
                                            : tbl->GetValue(s.str());
          } else {
            a->SetNil();
          }
        } else if (b->IsArray()) {
          auto arr = UnsafeOp::TypeSure::GetArray(*b);
          if (likely(c->IsInt64())) {
            RestrictedValue::Assign(*a,
                                    arr->get(UnsafeOp::TypeSure::GetInt64(*c)));
          } else if (c->IsString()) {
            auto c_str = UnsafeOp::TypeSure::GetString(*c);
            const auto& c_str_value = c_str.str();
            if (c_str_value == "length") {
              a->SetNumber(static_cast<int64_t>(arr->size()));
            } else if (unlikely(arr->GetIsMatchResult())) {
              if (c_str_value == "input") {
                *a = arr->GetMatchInput();
              } else if (c_str_value == "index") {
                *a = arr->GetMatchIndex();
              } else if (c_str_value == "groups") {
                *a = arr->GetMatchGroups();
              }
            } else {
              RestrictedValue::Assign(*a, GetArrayPrototypeAPI(c_str));
            }
          } else if (c->IsNumber()) {
            // Array index of other number type.
            *a = arr->get(c->Number());
          } else {
            a->SetNil();
          }
        } else if (b->IsBuiltinFunctionTable()) {
          if (likely(c->IsString())) {
            RestrictedValue::Assign(*a, b->FunctionTable()->GetFunction(
                                            UnsafeOp::TypeSure::GetString(*c)));
          } else {
            a->SetNil();
          }
        } else if (b->IsString()) {
          if (c->IsString()) {
            auto c_str = UnsafeOp::TypeSure::GetString(*c);
            const auto& c_str_value = c_str.str();
            constexpr char k_length[] = "length";
            if (c_str_value == k_length) {
              a->SetNumber(static_cast<int64_t>(
                  UnsafeOp::TypeSure::GetString(*b).length_utf16()));
            } else {
              RestrictedValue::Assign(*a, GetStringPrototypeAPI(c_str));
            }
          } else {
            RunFrame_Op_GetTable_UnlikelyPath_String(a, b, c);
          }
        } else if (b->IsNil() || b->IsUndefined()) {
          a->SetNil();
          if (enable_strict_check_) {
            {
              std::string key = "";
              if (c->IsString()) {
                key = c->StdString();
              }
              bool caught = ReportException("Cannot read " + key + " of null ",
                                            pc, length, closure, function, base,
                                            regs, enable_strict_check_);
              if (caught) {
                continue;
              }
              return;
            }
          }
          enable_null_prop_as_undef_ ? a->SetUndefined() : a->SetNil();
        } else {
          switch (b->Type()) {
            case Value_CDate:
              if (c->IsString()) {
                *a = GetDatePrototypeAPI(UnsafeOp::TypeSure::GetString(*c));
              } else {
                a->SetNil();
              }
              break;
            case Value_RegExp:
              if (c->IsString()) {
                *a = GetRegexPrototypeAPI(UnsafeOp::TypeSure::GetString(*c));
              } else {
                a->SetNil();
              }
              break;
            default:
              if (b->IsNumber() && c->IsString()) {
                *a = GetNumberPrototypeAPI(UnsafeOp::TypeSure::GetString(*c));
              } else {
                a->SetNil();
              }
              break;
          }
        }
      }
      BREAK;
      CASE(TypeOp_GetTableString) : {
        GET_REGISTER_ABC(i);
        if (unlikely(!c->IsString())) {
          TYPE_GUARD_TRAP("TypeError: expected string key");
        }
        constexpr char k_length[] = "length";
        constexpr char k_input[] = "input";
        constexpr char k_index[] = "index";
        constexpr char k_groups[] = "groups";
        if (b->IsTable()) {
          auto tbl = UnsafeOp::TypeSure::GetTable(*b);
          RestrictedValue::Assign(
              *a,
              enable_null_prop_as_undef_
                  ? tbl->GetValueOrUndefined(UnsafeOp::TypeSure::GetString(*c))
                  : tbl->GetValue(UnsafeOp::TypeSure::GetString(*c)));
        } else if (b->IsArray()) {
          auto arr = UnsafeOp::TypeSure::GetArray(*b);
          auto c_str = UnsafeOp::TypeSure::GetString(*c);
          const auto& c_str_value = c_str.str();
          if (c_str_value == k_length) {
            a->SetNumber(static_cast<int64_t>(arr->size()));
          } else if (unlikely(arr->GetIsMatchResult())) {
            if (c_str_value == k_input) {
              *a = arr->GetMatchInput();
            } else if (c_str_value == k_index) {
              *a = arr->GetMatchIndex();
            } else if (c_str_value == k_groups) {
              *a = arr->GetMatchGroups();
            }
          } else {
            RestrictedValue::Assign(*a, GetArrayPrototypeAPI(c_str));
          }
        } else if (b->IsBuiltinFunctionTable()) {
          RestrictedValue::Assign(*a, b->FunctionTable()->GetFunction(
                                          UnsafeOp::TypeSure::GetString(*c)));
        } else if (b->IsString()) {
          if (c->IsString()) {
            auto c_str = UnsafeOp::TypeSure::GetString(*c);
            const auto& c_str_value = c_str.str();
            if (c_str_value == k_length) {
              a->SetNumber(static_cast<int64_t>(
                  UnsafeOp::TypeSure::GetString(*b).length_utf16()));
            } else {
              RestrictedValue::Assign(*a, GetStringPrototypeAPI(c_str));
            }
          }
        } else if (b->IsNil() || b->IsUndefined()) {
          a->SetNil();
          if (enable_strict_check_) {
            std::string key;
            if (c->IsString()) {
              key = c->StdString();
            }
            bool caught = ReportException("Cannot read " + key + " of null ",
                                          pc, length, closure, function, base,
                                          regs, enable_strict_check_);
            if (caught) {
              continue;
            }
            return;
          }
          enable_null_prop_as_undef_ ? a->SetUndefined() : a->SetNil();
        } else {
          switch (b->Type()) {
            case Value_CDate:
              *a = GetDatePrototypeAPI(UnsafeOp::TypeSure::GetString(*c));
              break;
            case Value_RegExp:
              *a = GetRegexPrototypeAPI(UnsafeOp::TypeSure::GetString(*c));
              break;
            default:
              if (b->IsNumber()) {
                *a = GetNumberPrototypeAPI(UnsafeOp::TypeSure::GetString(*c));
              } else {
                a->SetNil();
              }
              break;
          }
        }
      }
      BREAK;
      CASE(TypeOp_GetTableConstString) : {
        GET_REGISTER_A(i);
        GET_REGISTER_B(i);

        const size_t index = static_cast<size_t>(Instruction::GetParamC(i));
        const Value* const_key_val = function->GetConstValue(index);
        if (unlikely(const_key_val == nullptr)) {
          TYPE_GUARD_TRAP(MakeInvalidBytecodeIndexMessage(
              "constant", index, function->GetConstValue().size()));
        }
        if (unlikely(!const_key_val->IsString())) {
          TYPE_GUARD_TRAP("TypeError: expected string constant key");
        }
        auto key = base::String::Unsafe::ConstructWeakRefStringFromRawRef(
            reinterpret_cast<base::RefCountedStringImpl*>(
                const_key_val->value().val_ptr));
        if (b->IsTable()) {
          auto tbl = UnsafeOp::TypeSure::GetTable(*b);
          RestrictedValue::Assign(*a, enable_null_prop_as_undef_
                                          ? tbl->GetValueOrUndefined(key)
                                          : tbl->GetValue(key));
        } else if (b->IsArray()) {
          constexpr char k_length[] = "length";
          constexpr char k_input[] = "input";
          constexpr char k_index[] = "index";
          constexpr char k_groups[] = "groups";
          const auto& key_str_value = key.str();
          auto arr = UnsafeOp::TypeSure::GetArray(*b);
          if (key_str_value == k_length) {
            a->SetNumber(static_cast<int64_t>(arr->size()));
          } else if (unlikely(arr->GetIsMatchResult())) {
            if (key_str_value == k_input) {
              *a = arr->GetMatchInput();
            } else if (key_str_value == k_index) {
              *a = arr->GetMatchIndex();
            } else if (key_str_value == k_groups) {
              *a = arr->GetMatchGroups();
            }
          } else {
            RestrictedValue::Assign(*a, GetArrayPrototypeAPI(key));
          }
        } else if (b->IsBuiltinFunctionTable()) {
          RestrictedValue::Assign(*a, b->FunctionTable()->GetFunction(key));
        } else if (b->IsString()) {
          const auto& key_str_value = key.str();
          constexpr char k_length[] = "length";
          if (key_str_value == k_length) {
            a->SetNumber(static_cast<int64_t>(
                UnsafeOp::TypeSure::GetString(*b).length_utf16()));
          } else {
            RestrictedValue::Assign(*a, GetStringPrototypeAPI(key));
          }
        } else if (b->IsNil() || b->IsUndefined()) {
          a->SetNil();
          if (enable_strict_check_) {
            const auto& key_str_value = key.str();
            bool caught = ReportException(
                "Cannot read " + key_str_value + " of null ", pc, length,
                closure, function, base, regs, enable_strict_check_);
            if (caught) {
              continue;
            }
            return;
          }
          enable_null_prop_as_undef_ ? a->SetUndefined() : a->SetNil();
        } else {
          switch (b->Type()) {
            case Value_CDate:
              *a = GetDatePrototypeAPI(key);
              break;
            case Value_RegExp:
              *a = GetRegexPrototypeAPI(key);
              break;
            default:
              if (b->IsNumber()) {
                *a = GetNumberPrototypeAPI(key);
              } else {
                a->SetNil();
              }
              break;
          }
        }
      }
      BREAK;
      CASE(TypeOp_GetTableNumber) : {
        GET_REGISTER_ABC(i);

        if (b->IsTable()) {
          auto tbl = UnsafeOp::TypeSure::GetTable(*b);
          std::ostringstream s;
          s << c->Number();
          *a = enable_null_prop_as_undef_ ? tbl->GetValueOrUndefined(s.str())
                                          : tbl->GetValue(s.str());
        } else if (b->IsArray()) {
          auto arr = UnsafeOp::TypeSure::GetArray(*b);
          if (likely(c->IsInt64())) {
            RestrictedValue::Assign(*a,
                                    arr->get(UnsafeOp::TypeSure::GetInt64(*c)));
          } else if (c->IsNumber()) {
            // Array index of other number type.
            *a = arr->get(c->Number());
          } else {
            a->SetNil();
          }
        } else if (b->IsBuiltinFunctionTable()) {
          a->SetNil();
        } else if (b->IsString()) {
          RunFrame_Op_GetTable_UnlikelyPath_String(a, b, c);
        } else if (b->IsNil() || b->IsUndefined()) {
          a->SetNil();
          if (enable_strict_check_) {
            std::string key;
            if (c->IsString()) {
              key = c->StdString();
            }
            bool caught = ReportException("Cannot read " + key + " of null ",
                                          pc, length, closure, function, base,
                                          regs, enable_strict_check_);
            if (caught) {
              continue;
            }
            return;
          }
          enable_null_prop_as_undef_ ? a->SetUndefined() : a->SetNil();
        } else {
          a->SetNil();
          break;
        }
      }
      BREAK;
      CASE(TypeOp_Switch) : {
        GET_REGISTER_A(i);
        const size_t index = static_cast<size_t>(Instruction::GetParamBx(i));
        auto* sw = function->GetSwitch(static_cast<long>(index));
        if (unlikely(sw == nullptr)) {
          TYPE_GUARD_TRAP(MakeInvalidBytecodeIndexMessage(
              "switch", index, function->SwitchesSize()));
        }
        long jmp = sw->Switch(a);
        pc += -1 + jmp;
      }
      BREAK;
      CASE(TypeOp_Inc) : {
        GET_REGISTER_A(i);
        double a_value;
        if (a->IsInt64()) {
          UnsafeOp::TypeSure::SetInt64(*a,
                                       UnsafeOp::TypeSure::GetInt64(*a) + 1);
        } else if (UnsafeOp::TypeSure::IsNumberDoubleFast(*a, a_value)) {
          UnsafeOp::NoFree::SetNumber(*a, a_value + 1);
        }
      }
      BREAK;
      CASE(TypeOp_Inc2) : {
        GET_REGISTER_A(i);
        GET_REGISTER_B(i);
        RestrictedValue::Assign(*a, *b);
        double a_value;
        if (a->IsInt64()) {
          UnsafeOp::TypeSure::SetInt64(*a,
                                       UnsafeOp::TypeSure::GetInt64(*a) + 1);
        } else if (UnsafeOp::TypeSure::IsNumberDoubleFast(*a, a_value)) {
          UnsafeOp::NoFree::SetNumber(*a, a_value + 1);
        }
      }
      BREAK;
      CASE(TypeOp_Dec) : {
        GET_REGISTER_A(i);
        double a_value;
        if (a->IsInt64()) {
          UnsafeOp::TypeSure::SetInt64(*a,
                                       UnsafeOp::TypeSure::GetInt64(*a) - 1);
        } else if (UnsafeOp::TypeSure::IsNumberDoubleFast(*a, a_value)) {
          UnsafeOp::NoFree::SetNumber(*a, a_value - 1);
        }
      }
      BREAK;
      CASE(TypeOp_Dec2) : {
        GET_REGISTER_A(i);
        GET_REGISTER_B(i);
        RestrictedValue::Assign(*a, *b);
        double a_value;
        if (a->IsInt64()) {
          UnsafeOp::TypeSure::SetInt64(*a,
                                       UnsafeOp::TypeSure::GetInt64(*a) - 1);
        } else if (UnsafeOp::TypeSure::IsNumberDoubleFast(*a, a_value)) {
          UnsafeOp::NoFree::SetNumber(*a, a_value - 1);
        }
      }
      BREAK;
      CASE(TypeOp_LoadConstAndClone) : {
        // load const value from constant pool and clone it to register, so that
        // the const value in constant pool is not modified.
        GET_REGISTER_A(i);
        const size_t index = static_cast<size_t>(Instruction::GetParamBx(i));
        auto* b = function->GetConstValue(index);
        if (unlikely(b == nullptr)) {
          TYPE_GUARD_TRAP(MakeInvalidBytecodeIndexMessage(
              "constant", index, function->GetConstValue().size()));
        }
        RestrictedValue::Assign(*a, RestrictedValue(Value::Clone(*b)));
      }
      BREAK;
      CASE(TypeOp_Noop) : BREAK;
      CASE(TypeLabel_EnterBlock) : RunFrame_Label_EnterBlock(closure);
      BREAK;
      CASE(TypeLabel_LeaveBlock) : {
        if (unlikely(!RunFrame_Label_LeaveBlock())) {
          TYPE_GUARD_TRAP("Invalid Lepus block context leave.");
        }
      }
      BREAK;
      CASE(TypeOp_CreateBlockContext) : {
        run_frame_ctx.i = i;
        if (unlikely(!RunFrame_Op_CreateBlockContext(run_frame_ctx, closure))) {
          TYPE_GUARD_TRAP("Invalid Lepus frame closure.");
        }
      }
      BREAK;
    }
  }
  CASE(default) : {
    if (current_frame_->return_ != nullptr) {
      current_frame_->return_->SetNil();
    }
    return;
  }
  CASE(debug) : {
    if (is_debug_enabled_) {
      auto debug_delegate = debug_delegate_.lock();
      if (debug_delegate != nullptr) {
        debug_delegate->UpdateCurrentPC(pc - 1);
      }
    }
    goto* dispatch_table[Instruction::GetOpCode(i)];
  }
  CASE(invalid_opcode) : {
    // Invalid opcode is a bytecode corruption / tampering signal.
    // Keep this handler off the hot switch body; it is only reached when
    // untrusted bytecode is corrupted/tampered.
    if (current_frame_->return_ != nullptr) {
      current_frame_->return_->SetNil();
    }
    const long opcode = Instruction::GetOpCode(i);
    bool caught = false;
    {
      const std::string msg =
          "Invalid Lepus opcode: " + std::to_string(opcode) + ".";
      caught =
          ReportException(msg, pc, length, closure, function, base, regs, true);
    }
    if (caught) {
      BREAK;
    }
    return;
  }
}

bool VMContext::GenerateClosure(RestrictedValue* value, long index,
                                std::string& error_msg) {
  Frame* frame = current_frame_;
  if (unlikely(frame == nullptr || !frame->closure_ ||
               !frame->closure_->function())) {
    error_msg = "Invalid Lepus frame closure.";
    return false;
  }
  const auto& current_closure = frame->closure_;
  auto parent_function = current_closure->function();
  auto function = parent_function->GetChildFunction(index);
  if (unlikely(function == nullptr)) {
    error_msg = MakeInvalidBytecodeIndexMessage(
        "child function", static_cast<size_t>(index),
        parent_function->GetChildFunction().size());
    return false;
  }
  auto closure = Closure::Create(function);

  std::size_t upvalues_count = function->UpvaluesSize();
  if (upvalues_count) {
    closure->upvalues_.reserve(upvalues_count);
    for (int i = 0; static_cast<size_t>(i) < upvalues_count; ++i) {
      UpvalueInfo* info = function->GetUpvalue(i);
      if (unlikely(info == nullptr)) {
        error_msg = MakeInvalidBytecodeIndexMessage(
            "upvalue", static_cast<size_t>(i), upvalues_count);
        return false;
      }
      if (info->in_parent_vars_) {
        if (unlikely(info->register_ < 0 ||
                     info->register_ >= Heap::kMaxFrameRegisterCount ||
                     frame->register_ == nullptr ||
                     frame->register_ + info->register_ >= heap_.end())) {
          error_msg = MakeInvalidBytecodeIndexMessage(
              "parent register", static_cast<size_t>(info->register_),
              Heap::kMaxFrameRegisterCount);
          return false;
        }
        auto* v = frame->register_ + info->register_;
        closure->AddUpvalue(v);
      } else {
        auto* v = current_closure->GetUpvalue(info->register_);
        if (unlikely(v == nullptr)) {
          error_msg = MakeInvalidBytecodeIndexMessage(
              "parent upvalue", static_cast<size_t>(info->register_),
              current_closure->GetUpvalues().size());
          return false;
        }
        closure->AddUpvalue(v);
      }
    }
  }
  closure->SetContext(closure_context_);
  value->SetRefCounted(closure);

  if (!closure_context_.IsNil()) {
    closures_.AddClosure(closure, executed_);
  }
  return true;
}

fml::RefPtr<Function> VMContext::GetRootFunction() {
  return fml::RefPtr<Function>(root_function_.get());
}

Frame* VMContext::GetCurrentFrame() { return current_frame_; }

/**
 * @brief Iterate through the array and delete elements with a reference count
 * of 1
 * For saving reverse the array's time, lepus processes up to one hundred
 * elements at a time, and the remaining elements are processed in the next
 * round.
 */
void VMContext::ClosureManager::ClearClosure() {
  int64_t i = 0;
  int64_t step = all_closures_after_executed_.size() > 100
                     ? 100
                     : all_closures_after_executed_.size();
  while (i++ < step) {
    if (itr_ < all_closures_after_executed_.size()) {
      if (all_closures_after_executed_[itr_]->HasOneRef()) {
        all_closures_after_executed_.erase(
            all_closures_after_executed_.begin() + itr_);
      }
      itr_++;
    } else {
      itr_ = 0;
    }
  }
}

void VMContext::ClosureManager::AddClosure(fml::RefPtr<lepus::Closure>& closure,
                                           bool context_executed) {
  ClearClosure();
  if (context_executed) {
    all_closures_after_executed_.push_back(closure);
  } else {
    all_closures_before_executed_.push_back(closure);
  }
}

void VMContext::ClosureManager::CleanUpClosuresCreatedAfterExecuted() {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, VM_CONTEXT_CLEAN_CLOSURES_AFTER_EXECUTED);
  for (auto& itr : all_closures_after_executed_) {
    itr->ClearContext();
  }
  all_closures_after_executed_.clear();
  itr_ = 0;
}

void VMContext::SetGlobalData(const base::String& name, Value value) {
  global_.Add(name, std::move(value));
}

void VMContext::ResetGlobalData(const base::String& name, Value value) {
  global_.Set(name, std::move(value));
}

lepus::Value VMContext::GetGlobalData(const base::String& name) {
  auto ptr = global_.Find(name);
  if (ptr == nullptr) {
    return lepus::Value();
  }
  return lepus::Value(*ptr);
}

VMContext::ClosureManager::~ClosureManager() {
  CleanUpClosuresCreatedAfterExecuted();
  for (auto& itr : all_closures_before_executed_) {
    itr->ClearContext();
  }
  itr_ = 0;
}

void VMContext::RegisterLepusVerion() {
  BASE_STATIC_STRING_DECL(kLepusVersion, "__lepus_version__");
  static constexpr const char kLepusVersionValue[] = LYNX_LEPUS_VERSION;
  builtin_.Set(kLepusVersion, Value(BASE_STATIC_STRING(kLepusVersionValue)));
}

void VMContext::OnReload() { closures_.CleanUpClosuresCreatedAfterExecuted(); }

bool VMContext::DeSerialize(const runtime::ContextBundle& bundle, bool,
                            Value* ret, const char* file_name) {
  auto bundle_copy = static_cast<const VMContextBundle&>(bundle);
  return MoveContextBundle(bundle_copy);
}

const std::unordered_map<base::String, long>& VMContext::GetToplevelVariables()
    const {
  return top_level_variables_;
}

void VMContext::UpdateToplevelVarReg(const base::String& key, long new_reg) {
  top_level_variables_[key] = new_reg;
}

long VMContext::GetToplevelVarOffset(long reg) const {
  auto it = top_level_reg_to_offset_.find(reg);
  if (it == top_level_reg_to_offset_.end()) {
    return -1;
  }
  return it->second;
}

void VMContext::UpdateToplevelVarRegToOffset(long reg, long offset) {
  top_level_reg_to_offset_[reg] = offset;
}

bool VMContext::MoveContextBundle(VMContextBundle& bundle) {
  for (auto& pair : bundle.lepus_root_global_) {
    global_.Add(std::move(pair.first), std::move(pair.second));
  }

  root_function_.swap(bundle.lepus_root_function_);
  top_level_variables_.swap(bundle.lepus_top_variables_);

  PrepareInspector(nullptr);

  return true;
}

void VMContext::ApplyConfig(
    const std::shared_ptr<tasm::PageConfig>& page_config,
    const tasm::CompileOptions& options) {
  SetEnableStrictCheck(page_config->GetEnableLepusStrictCheck());
  bool data_strict_mode =
      page_config->GetDSL() == tasm::PackageInstanceDSL::REACT
          ? false
          : page_config->GetDataStrictMode();
  SetEnableTopVarStrictMode(data_strict_mode);
  SetNullPropAsUndef(page_config->GetEnableLepusNullPropAsUndef());
  return;
}

bool VMContextBundle::IsLepusNG() const { return false; }
bool VMContextBundle::IsRTS() const { return false; }
bool VMContextBundle::IsRTSNative() const { return false; }

lepus::Value VMContext::ReportFatalError(const std::string& error_message,
                                         bool exit, int32_t code) {
  if (exit) {
    LOGE("VMContext::ReportFatalError: " << error_message);
    abort();
  }

  current_exception_ = std::make_optional(error_message);
  err_code_ = code;
  return lepus::Value();
}

lepus::Value VMContext::GetCurrentThis(lepus::Value* argv, int32_t offset) {
  return *(argv + offset);
}

void VMContext::PrepareInspector(const char* file_name) {
  if (unlikely(is_debug_enabled_)) {
    auto debug_delegate = debug_delegate_.lock();
    if (debug_delegate != nullptr) {
      debug_delegate->OnRootFunctionReady();
    }
  }
}

}  // namespace lepus
}  // namespace lynx
