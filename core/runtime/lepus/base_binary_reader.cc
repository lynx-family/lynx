// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/lepus/base_binary_reader.h"

#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/value/array.h"
#include "base/include/value/base_value.h"
#include "base/include/value/byte_array.h"
#include "base/include/value/table.h"
#include "base/trace/native/trace_event.h"
#include "core/renderer/tasm/config.h"
#include "core/runtime/lepus/lepus_date.h"
#include "core/runtime/lepus/vm_context.h"
#include "core/runtime/lepusng/quick_context.h"
#include "core/runtime/trace/runtime_trace_event_def.h"

namespace lynx {
namespace lepus {

#if !ENABLE_JUST_LEPUSNG
bool BaseBinaryReader::DeserializeFunction(fml::RefPtr<Function>& parent,
                                           fml::RefPtr<Function>& function) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, DESERIALIZE_FUNCTION);
  // const value
  DECODE_COMPACT_U32(size);
  function->const_values_.reserve(size);
  for (size_t i = 0; i < size; ++i) {
    DECODE_VALUE_INTO(function->const_values_.emplace_back());
  }
  function->const_size_ = size;

  // instruction
  ERROR_UNLESS(ReadCompactU32(&size));
  constexpr size_t kOpCodeSentinelCount = 1;
  constexpr size_t kMaxSafeOpCodeCount =
      static_cast<size_t>(std::numeric_limits<int32_t>::max()) -
      kOpCodeSentinelCount;
  const size_t op_code_count = static_cast<size_t>(size);
  ERROR_UNLESS(op_code_count <= kMaxSafeOpCodeCount);
  function->op_codes_.resize<false>(op_code_count + kOpCodeSentinelCount);
  for (size_t i = 0; i < op_code_count; ++i) {
    ERROR_UNLESS(ReadCompactU32(&function->op_codes_[i].op_code_));
  }
  // this sentinel inst is used to ensure direct dispatch does not go out of
  // range
  function->op_codes_[op_code_count] = Instruction::Code(OP_PLACEHOLDER);

  // up value info
  DECODE_COMPACT_U32(update_value_size);
  function->upvalues_.reserve(update_value_size);
  for (size_t i = 0; i < update_value_size; ++i) {
    DECODE_STR(name);
    DECODE_COMPACT_U64(reg);
    DECODE_BOOL(in_parent_var);
    if (in_parent_var) {
      ERROR_UNLESS(reg < static_cast<uint64_t>(Heap::kMaxFrameRegisterCount));
    } else {
      ERROR_UNLESS(parent.get() != nullptr &&
                   reg < static_cast<uint64_t>(parent->UpvaluesSize()));
    }
    function->AddUpvalue(std::move(name), static_cast<long>(reg),
                         in_parent_var);
  }

  // switch info
  if (unlikely(has_feature_lepus_closure_ < 0)) {
    const char* version = compile_options_.target_sdk_version_.c_str();
    has_feature_lepus_closure_ =
        lynx::tasm::Config::IsHigherOrEqual(
            version, FEATURE_LEPUS_CLOSURE_AND_SWITCH_VERSION)
            ? 1
            : 0;
  }

  if (likely(has_feature_lepus_closure_ == 1)) {
    DECODE_COMPACT_U32(switch_info_size);
    function->switches_.reserve(switch_info_size);
    for (size_t i = 0; i < switch_info_size; ++i) {
      DECODE_COMPACT_U64(key_type);
      DECODE_COMPACT_U64(min);
      DECODE_COMPACT_U64(max);
      DECODE_COMPACT_U64(default_offset);
      DECODE_COMPACT_U64(switch_table_size);
      DECODE_COMPACT_U64(type);
      std::vector<std::pair<long, long>> vec;
      vec.reserve(switch_table_size);
      for (size_t j = 0; j < switch_table_size; j++) {
        DECODE_COMPACT_U64(v1);
        DECODE_COMPACT_U64(v2);
        vec.emplace_back(std::pair<long, long>{v1, v2});
      }
      function->AddSwitch(static_cast<long>(key_type), static_cast<long>(min),
                          static_cast<long>(max),
                          static_cast<long>(default_offset),
                          static_cast<SwitchType>(type), vec);
    }
  }

  func_vec.push_back(function);

  // children
  ERROR_UNLESS(ReadCompactU32(&size));
  function->child_functions_.reserve(size);
  for (size_t i = 0; i < size; ++i) {
    DECODE_FUNCTION(function, child_function);
  }

  ERROR_UNLESS(ValidateFunctionBytecode(*function, op_code_count));

  if (parent.get() != nullptr) {
    parent->AddChildFunction(function);
  }
  return true;
}

bool BaseBinaryReader::ValidateFunctionBytecode(Function& function,
                                                size_t instruction_count) {
  const size_t const_count = function.GetConstValue().size();
  const size_t child_count = function.GetChildFunction().size();
  const size_t upvalue_count = function.UpvaluesSize();
  const size_t switch_count = function.SwitchesSize();

  const auto fail = [this](const char* kind, size_t index, size_t limit) {
    error_message_ = "Invalid Lepus bytecode " + std::string(kind) + " index " +
                     std::to_string(index) + " (limit " +
                     std::to_string(limit) + ").";
    return false;
  };

  for (size_t i = 0; i < upvalue_count; ++i) {
    const UpvalueInfo* info = function.GetUpvalue(static_cast<int>(i));
    if (info == nullptr) {
      return fail("upvalue", i, upvalue_count);
    }
    if (info->in_parent_vars_ &&
        (info->register_ < 0 ||
         info->register_ >= Heap::kMaxFrameRegisterCount)) {
      return fail("parent register", static_cast<size_t>(info->register_),
                  static_cast<size_t>(Heap::kMaxFrameRegisterCount));
    }
  }

  for (size_t pc = 0; pc < instruction_count; ++pc) {
    const Instruction instruction = function.GetOpCodes()[pc];
    const long opcode = Instruction::GetOpCode(instruction);

    size_t packed_operand_count = 0;
    switch (opcode) {
      case TypeOp_CallRandom:
      case TypeOp_NewArrayRandom:
        packed_operand_count =
            static_cast<size_t>(Instruction::GetParamB(instruction)) / 4;
        break;
      case TypeOp_CallRandom1:
      case TypeOp_CallRandom2:
      case TypeOp_CallRandom3:
      case TypeOp_NewArrayRandom1:
      case TypeOp_NewArrayRandom2:
      case TypeOp_NewArrayRandom3:
        packed_operand_count =
            static_cast<size_t>(Instruction::GetParamB(instruction)) / 4 + 1;
        break;
      default:
        break;
    }
    const size_t remaining_instruction_count = instruction_count - pc - 1;
    if (packed_operand_count > remaining_instruction_count) {
      error_message_ = "Invalid Lepus bytecode packed operand count " +
                       std::to_string(packed_operand_count) +
                       " (remaining instructions " +
                       std::to_string(remaining_instruction_count) + ").";
      return false;
    }
    if (packed_operand_count != 0) {
      pc += packed_operand_count;
      continue;
    }

    switch (opcode) {
      case TypeOp_LoadConst:
      case TypeOp_LoadConstAndClone: {
        const size_t index =
            static_cast<size_t>(Instruction::GetParamBx(instruction));
        if (index >= const_count) {
          return fail("constant", index, const_count);
        }
        break;
      }
      case TypeOp_SetObjectConstString: {
        const size_t index =
            static_cast<size_t>(Instruction::GetParamB(instruction));
        if (index >= const_count) {
          return fail("constant", index, const_count);
        }
        break;
      }
      case TypeOp_GetTableConstString: {
        const size_t index =
            static_cast<size_t>(Instruction::GetParamC(instruction));
        if (index >= const_count) {
          return fail("constant", index, const_count);
        }
        break;
      }
      case TypeOp_Closure: {
        const size_t index =
            static_cast<size_t>(Instruction::GetParamBx(instruction));
        if (index >= child_count) {
          return fail("child function", index, child_count);
        }
        break;
      }
      case TypeOp_GetUpvalue:
      case TypeOp_SetUpvalue: {
        const size_t index =
            static_cast<size_t>(Instruction::GetParamB(instruction));
        if (index >= upvalue_count) {
          return fail("upvalue", index, upvalue_count);
        }
        break;
      }
      case TypeOp_Switch: {
        const size_t index =
            static_cast<size_t>(Instruction::GetParamBx(instruction));
        if (index >= switch_count) {
          return fail("switch", index, switch_count);
        }
        break;
      }
      default:
        break;
    }
  }
  return true;
}

bool BaseBinaryReader::DeserializeGlobal(
    std::unordered_map<base::String, lepus::Value>& global) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, DESERIALIZE_GLOBAL);
  DECODE_COMPACT_U32(size);
  for (size_t i = 0; i < size; ++i) {
    DECODE_STR(name);
    DECODE_VALUE_INTO(global[std::move(name)]);
  }
  return true;
}

bool BaseBinaryReader::DeserializeTopVariables(
    std::unordered_map<base::String, long>& top_level_variables) {
  TRACE_EVENT(LYNX_TRACE_CATEGORY, DESERIALIZE_TOP_VARIABLES);
  DECODE_COMPACT_U32(top_size);
  ERROR_UNLESS(static_cast<size_t>(top_size) + 1 +
                   static_cast<size_t>(Heap::kMaxFrameRegisterCount) <=
               static_cast<size_t>(Heap::kBaseHeapSize));
  for (size_t i = 0; i < top_size; i++) {
    DECODE_STR(str);
    DECODE_COMPACT_S32(pos);
    ERROR_UNLESS(pos >= 0 && static_cast<size_t>(pos) + 1 <
                                 static_cast<size_t>(Heap::kBaseHeapSize));
    top_level_variables.emplace(std::move(str), pos);
  }
  return true;
}

bool BaseBinaryReader::DecodeClosure(fml::RefPtr<Closure>& out_value) {
  uint32_t value_count = 0;
  ERROR_UNLESS(ReadCompactU32(&value_count));
  uint32_t index = 0;
  ERROR_UNLESS(ReadCompactU32(&index));
  ERROR_UNLESS(index < func_vec.size());
  out_value->function_ = func_vec[index];
  return true;
}

bool BaseBinaryReader::DecodeRegExp(fml::RefPtr<RegExp>& reg) {
  DECODE_VALUE(pattern);
  DECODE_VALUE(flags);
  reg->set_pattern(pattern.String());
  reg->set_flags(flags.String());
  return true;
}

bool BaseBinaryReader::DecodeDate(fml::RefPtr<CDate>& date) {
  tm_extend date_;
  DECODE_COMPACT_S32(language);
  DECODE_COMPACT_S32(ms_);
  DECODE_COMPACT_S32(tm_year);
  DECODE_COMPACT_S32(tm_mon);
  DECODE_COMPACT_S32(tm_mday);
  DECODE_COMPACT_S32(tm_hour);
  DECODE_COMPACT_S32(tm_min);
  DECODE_COMPACT_S32(tm_sec);
  DECODE_COMPACT_S32(tm_wday);
  DECODE_COMPACT_S32(tm_yday);
  DECODE_COMPACT_S32(tm_isdst);
  DECODE_DOUBLE(tm_gmtoff);

  date_.tm_year = tm_year;
  date_.tm_mon = tm_mon;
  date_.tm_mday = tm_mday;
  date_.tm_hour = tm_hour;
  date_.tm_min = tm_min;
  date_.tm_sec = tm_sec;
  date_.tm_wday = tm_wday;
  date_.tm_yday = tm_yday;
  date_.tm_isdst = tm_isdst;
  date_.tm_gmtoff = tm_gmtoff;

  date->SetDate(date_, ms_, language);
  return true;
}
#endif

bool BaseBinaryReader::DeserializeStringSection() { return true; }

bool BaseBinaryReader::DecodeUtf8Str(base::String& result) {
  ReadStringDirectly(result);
  return true;
}

bool BaseBinaryReader::DecodeUtf8Str(std::string* result) {
  ReadStringDirectly(result);
  return true;
}

bool BaseBinaryReader::DecodeUtf8Str(lynx_value& result) {
  base::String tmp;
  ReadStringDirectly(tmp);
  auto* ptr = base::String::Unsafe::GetUntaggedStringRawRef(tmp);
  result.val_ptr = reinterpret_cast<lynx_value_ptr>(ptr);
  result.type = lynx_value_string;
  base::String::Unsafe::SetStringToEmpty(tmp);
  return true;
}

bool BaseBinaryReader::DecodeTable(fml::RefPtr<Dictionary>& out_value,
                                   bool is_header) {
  DCHECK(out_value->empty());
  DECODE_COMPACT_U32(size);
  out_value->reserve(size);
  for (size_t i = 0; i < size; ++i) {
    // If encode happens in parsing header stage, nothing in string_list, so
    // read string directly
    if (is_header) {
      std::string key;
      ERROR_UNLESS(ReadStringDirectly(&key));
      DECODE_VALUE_HEADER_INTO(
          Dictionary::Unsafe::SetValueUniqueKey(*out_value, std::move(key)));
    } else {
      DECODE_STR(key);
      DECODE_VALUE_INTO(
          Dictionary::Unsafe::SetValueUniqueKey(*out_value, std::move(key)));
    }
  }
  return true;
}

bool BaseBinaryReader::DecodeArray(fml::RefPtr<CArray>& ary) {
  DECODE_COMPACT_U32(size);
  ary->reserve(size);
  for (size_t i = 0; i < size; i++) {
    DECODE_VALUE_INTO(*ary->push_back_default());
  }
  return true;
}

bool BaseBinaryReader::DecodeValue(Value* result, bool is_header) {
  DECODE_U8(type);
  switch (type) {
    case ValueType::Value_Int32: {
      DECODE_COMPACT_S32(number);
      result->SetNumber(static_cast<int32_t>(number));
    } break;
    case ValueType::Value_UInt32: {
      DECODE_COMPACT_U32(number);
      result->SetNumber(static_cast<uint32_t>(number));
    } break;
    case ValueType::Value_Int64: {
      DECODE_COMPACT_U64(number);
      result->SetNumber(static_cast<int64_t>(number));
    } break;
    case ValueType::Value_Double: {
      DECODE_DOUBLE(number);
      result->SetNumber(number);
    } break;
    case ValueType::Value_Bool: {
      DECODE_BOOL(boolean);
      result->SetBool(boolean);
    } break;
    case ValueType::Value_String: {
      // If encode happens in parsing header stage, nothing in string_list, so
      // read string directly
      if (is_header) {
        std::string temp;
        ERROR_UNLESS(ReadStringDirectly(&temp));
        result->SetString(std::move(temp));
      } else {
        DECODE_STR(str);
        result->SetString(std::move(str));
      }
    } break;
    case ValueType::Value_Table: {
      DECODE_DICTIONARY(table, is_header);
      result->SetTable(std::move(table));
    } break;
    case ValueType::Value_Array: {
      DECODE_ARRAY(ary);
      result->SetArray(std::move(ary));
    } break;
#if !ENABLE_JUST_LEPUSNG
    case ValueType::Value_Closure: {
      DECODE_CLOSURE(closure);
      result->SetRefCounted(std::move(closure));
    } break;
    case ValueType::Value_CFunction:
    case ValueType::Value_CPointer:
    case ValueType::Value_RefCounted:
      break;
    case ValueType::Value_Nil:
      result->SetNil();
      break;
    case ValueType::Value_Undefined:
      result->SetUndefined();
      break;
    case ValueType::Value_CDate: {
      DECODE_DATE(date);
      result->SetRefCounted(std::move(date));
      break;
    }
    case ValueType::Value_ByteArray: {
      uint64_t code_len;
      ERROR_UNLESS(ReadCompactU64(&code_len));
      auto data = std::make_unique<uint8_t[]>(code_len);
      ERROR_UNLESS(ReadData(data.get(), static_cast<int>(code_len)));
      result->SetByteArray(lepus::ByteArray::Create(std::move(data), code_len));
      break;
    }
    case ValueType::Value_RegExp: {
      DECODE_REGEXP(reg);
      result->SetRefCounted(std::move(reg));
      break;
    }
    case ValueType::Value_NaN: {
      DECODE_BOOL(NaaN);
      result->SetNan(NaaN);
      break;
    }
#endif
    default:
      break;
  }
  return true;
}

bool BaseBinaryReader::DecodeRawLynxValue(lynx_value& result) {
  DECODE_U8(type);
  switch (type) {
    case lepus::ValueType::Value_Int32: {
      DECODE_COMPACT_S32(number);
      result.val_int32 = number;
      result.type = lynx_value_int32;
    } break;
    case lepus::ValueType::Value_UInt32: {
      DECODE_COMPACT_U32(number);
      result.val_uint32 = number;
      result.type = lynx_value_uint32;
    } break;
    case lepus::ValueType::Value_Int64: {
      DECODE_COMPACT_U64(number);
      result.val_int64 = static_cast<int64_t>(number);
      result.type = lynx_value_int64;
    } break;
    case lepus::ValueType::Value_Double: {
      DECODE_DOUBLE(number);
      result.val_double = number;
      result.type = lynx_value_double;
    } break;
    case lepus::ValueType::Value_Bool: {
      DECODE_BOOL(boolean);
      result.val_bool = boolean;
      result.type = lynx_value_bool;
    } break;
    case lepus::ValueType::Value_String: {
      ERROR_UNLESS(DecodeUtf8Str(result));
    } break;
    case lepus::ValueType::Value_Table: {
      DECODE_DICTIONARY(table, false);
      result.val_ptr = reinterpret_cast<lynx_value_ptr>(table.AbandonRef());
      result.type = lynx_value_map;
    } break;
    case lepus::ValueType::Value_Array: {
      DECODE_ARRAY(ary);
      result.val_ptr = reinterpret_cast<lynx_value_ptr>(ary.AbandonRef());
      result.type = lynx_value_array;
    } break;
#if !ENABLE_JUST_LEPUSNG
    case lepus::ValueType::Value_Closure: {
      DECODE_CLOSURE(closure);
      result.tag = static_cast<int32_t>(closure->GetRefType());
      result.val_ptr = reinterpret_cast<lynx_value_ptr>(closure.AbandonRef());
      result.type = lynx_value_object;
    } break;
    case lepus::ValueType::Value_CFunction:
    case lepus::ValueType::Value_CPointer:
    case lepus::ValueType::Value_RefCounted:
    case lepus::ValueType::Value_Nil:
      result.type = lynx_value_null;
      break;
    case lepus::ValueType::Value_Undefined:
      result.type = lynx_value_undefined;
      break;
    case lepus::ValueType::Value_CDate: {
      DECODE_DATE(date);
      result.tag = static_cast<int32_t>(date->GetRefType());
      result.val_ptr = reinterpret_cast<lynx_value_ptr>(date.AbandonRef());
      result.type = lynx_value_object;
    } break;
    case lepus::ValueType::Value_RegExp: {
      DECODE_REGEXP(reg);
      result.tag = static_cast<int32_t>(reg->GetRefType());
      result.val_ptr = reinterpret_cast<lynx_value_ptr>(reg.AbandonRef());
      result.type = lynx_value_object;
    } break;
    case lepus::ValueType::Value_NaN: {
      DECODE_BOOL(NaaN);
      result.val_bool = NaaN;
      result.type = lynx_value_nan;
      break;
    }
#endif
    default:
      break;
  }
  return true;
}

bool BaseBinaryReader::DecodeContextBundle(runtime::ContextBundle* bundle) {
  if (bundle->IsLepusNG()) {
    auto quick_bundle = static_cast<QuickContextBundle*>(bundle);
    do {
      if (!ReadCompactU64(&quick_bundle->lepusng_code_len())) break;
      quick_bundle->lepus_code().resize(quick_bundle->lepusng_code_len());
      if (!ReadData(quick_bundle->lepus_code().data(),
                    static_cast<int>(quick_bundle->lepusng_code_len())))
        break;
      return true;
    } while (false);
    PrintError("Function %s, %d\n", __FUNCTION__, __LINE__);
    return false;
  }
#if !ENABLE_JUST_LEPUSNG
  auto vm_bundle = static_cast<VMContextBundle*>(bundle);
  auto parent = fml::Ref<Function>(nullptr);
  if (DeserializeGlobal(vm_bundle->lepus_root_global()) &&
      DeserializeFunction(parent, vm_bundle->lepus_root_function()) &&
      DeserializeTopVariables(vm_bundle->lepus_top_variables())) {
    return true;
  }
#endif
  PrintError("Function: %s, %d\n", __FUNCTION__, __LINE__);
  return false;
}

}  // namespace lepus
}  // namespace lynx
