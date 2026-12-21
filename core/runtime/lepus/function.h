// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef CORE_RUNTIME_LEPUS_FUNCTION_H_
#define CORE_RUNTIME_LEPUS_FUNCTION_H_

#include <memory>
#include <stack>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/value/array.h"
#include "base/include/value/base_value.h"
#include "base/include/value/ref_counted_class.h"
#include "base/include/value/ref_type.h"
#include "base/include/vector.h"
#include "core/base/lynx_export.h"
#include "core/runtime/lepus/op_code.h"
#include "core/runtime/lepus/regexp.h"
#include "core/runtime/lepus/restricted_value.h"
#include "core/runtime/lepus/switch.h"
#include "core/runtime/lepus/upvalue.h"

namespace lynx {
namespace lepus {
// hash function for unordered map which has std::pair as key
// from boost (functional/hash): see
// http://www.boost.org/doc/libs/1_35_0/doc/html/hash/combine.html template
template <typename T>
inline void hash_combine(std::size_t& seed, const T& val) {
  seed ^= std::hash<T>()(val) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
}
// auxiliary generic functions to create a hash value using a seed
template <typename T>
inline void hash_val(std::size_t& seed, const T& val) {
  hash_combine(seed, val);
}
template <typename T, typename... Types>
inline void hash_val(std::size_t& seed, const T& val, const Types&... args) {
  hash_combine(seed, val);
  hash_val(seed, args...);
}

template <typename... Types>
inline std::size_t hash_val(const Types&... args) {
  std::size_t seed = 0;
  hash_val(seed, args...);
  return seed;
}

struct pair_hash {
  template <class T1, class T2>
  std::size_t operator()(const std::pair<T1, T2>& p) const {
    return hash_val(p.first, p.second);
  }
};

class Function : public fml::RefCountedThreadSafeStorage {
 public:
  constexpr static const char kFuncName[] = "__func_name__";
  constexpr static const char kLineColInfo[] = "__line_col_info__";
  constexpr static const char kParamsSize[] = "__params_sizs__";
  constexpr static const char* kFuncSource = "__function_source__";
  constexpr static const char kFuncId[] = "$$__function_id__$$";
  constexpr static const char kScopesName[] = "$$$scopes$$$";
  constexpr static const char* kLepusPrev = "$$lepus$$prev$$";
  constexpr static const char* kStartLine = "$$startline$$";
  constexpr static const char* kEndLine = "$$endline$$";
  constexpr static const char* kChilds = "$$childs$$";

  constexpr static const int32_t kLineBitsShiftBefore = 16;
  constexpr static const int32_t kLineBitsShift = 30;
  constexpr static const int32_t kTypeBitsShift = 28;
  constexpr static const int32_t kArrayIndexShift = 12;

  constexpr static const int32_t kTypeMask = 0xf;
  constexpr static const int32_t kArrayIndexMask = 0x0ffff000;
  constexpr static const int32_t kOffsetMask = 0xfff;
  static fml::RefPtr<Function> Create() {
    return fml::AdoptRef<Function>(new Function());
  }
  ~Function() override = default;

  void SetParamsSize(int32_t params_size) { params_size_ = params_size; }

  int32_t GetParamsSize();

  void SetRegisterCount(long register_count) {
    register_count_ = static_cast<int32_t>(register_count);
  }

  int32_t GetRegisterCount() { return register_count_; }

  std::size_t OpCodeSize() { return op_codes_.size(); }

  const Instruction* GetOpCodes() const {
    return op_codes_.empty() ? nullptr : &op_codes_[0];
  }

  std::size_t AddInstruction(Instruction i) {
    op_codes_.push_back(i);
    debug_line_col_.push_back(current_line_col_);
    return op_codes_.size() - 1;
  }

  void ResetOpcodes(base::Vector<Instruction>& op_codes,
                    std::vector<int64_t>& line_cols) {
    op_codes_.swap(op_codes);
    debug_line_col_.swap(line_cols);
  }

  // Clear bytecode + debug line/col info.
  void ClearOpCodes() {
    op_codes_.clear();
    debug_line_col_.clear();
  }

  void ClearUpvalues() { upvalues_.clear(); }

  void ReleaseSelf() const override { delete this; }

  Instruction* GetInstruction(std::size_t index) { return &op_codes_[index]; }

  std::size_t AddConstNumber(double number);

  std::size_t AddConstString(const base::String& string);

  std::size_t AddConstRegExp(fml::RefPtr<RegExp> regexp);

  std::size_t AddConstBoolean(bool boolean);

  std::size_t AddConstValue(const Value& v);

  std::size_t AddChildFunction(fml::RefPtr<Function> function) {
    child_functions_.push_back(std::move(function));
    return child_functions_.size() - 1;
  }

  void SetFunctionId(int64_t function_id) { function_id_ = function_id; }

  LYNX_EXPORT_FOR_DEVTOOL int64_t GetFunctionId();

  fml::WeakRefPtr<Function> GetChildFunction(long index) {
    if (unlikely(index < 0 ||
                 static_cast<std::size_t>(index) >= child_functions_.size())) {
      return nullptr;
    }
    return fml::WeakRefPtr<Function>(child_functions_[index].get());
  }

  const auto& GetChildFunction() { return child_functions_; }

  inline Value* GetConstValue(std::size_t index) {
    if (unlikely(index >= const_values_.size())) {
      return nullptr;
    }
    return &const_values_[index];
  }

  LYNX_EXPORT_FOR_DEVTOOL const auto& GetConstValue() { return const_values_; }

  // Replace the whole constant pool (used by IR->bytecode lowering passes).
  // Callers must rewrite any bytecode const indices accordingly.
  void ResetConstValues(base::InlineVector<Value, 8>&& values);

  long SearchUpvalue(const base::String& name) {
    for (long i = 0; static_cast<size_t>(i) < upvalues_.size(); ++i) {
      if (upvalues_[i].name_ == name) {
        return i;
      }
    }
    return -1;
  }

  long AddUpvalue(base::String name, long register_index, bool in_parent_vars) {
    upvalues_.emplace_back(std::move(name), register_index, in_parent_vars);
    return upvalues_.size() - 1;
  }

  UpvalueInfo* GetUpvalue(int index) {
    if (unlikely(index < 0 ||
                 static_cast<std::size_t>(index) >= upvalues_.size())) {
      return nullptr;
    }
    return &upvalues_[index];
  }

  SwitchInfo* GetSwitch(long index) {
    if (unlikely(index < 0 ||
                 static_cast<std::size_t>(index) >= switches_.size())) {
      return nullptr;
    }
    return switches_[index].get();
  }

  std::size_t SwitchesSize() const { return switches_.size(); }

  std::size_t UpvaluesSize() { return upvalues_.size(); }

  std::size_t AddSwitch(long key_type, long min, long max, long default_offset,
                        SwitchType type,
                        std::vector<std::pair<long, long>> switch_table) {
    auto* info =
        new SwitchInfo(key_type, min, max, default_offset, type, switch_table);
    switches_.push_back(std::unique_ptr<SwitchInfo>(info));
    return switches_.size() - 1;
  }

  void set_index(size_t index) { index_ = index; }

  std::size_t index() { return index_; }

  void SetFunctionName(const std::string& function_name) {
    function_name_ = function_name;
  }

  void SetTopLevelFunction(bool is_toplevel_function) {
    is_toplevel_function_ = is_toplevel_function;
  }

  bool IsToplevelFunction() const { return is_toplevel_function_; }

  LYNX_EXPORT_FOR_DEVTOOL std::string GetFunctionName();

  void SetUpvalueArray(const std::unordered_map<
                       std::pair<lynx::base::String, uint64_t>, long, pair_hash>
                           upvalue_array) {
    upvalue_array_.clear();
    upvalue_array_ = upvalue_array;
  }

  const std::unordered_map<std::pair<lynx::base::String, uint64_t>, long,
                           pair_hash>&
  GetUpvalueArray() {
    return upvalue_array_;
  }

  void SetCurrentLineCol(int64_t num) { current_line_col_ = num; }

  int64_t CurrentLineCol() { return current_line_col_; }

  LYNX_EXPORT_FOR_DEVTOOL Value GetLineInfo();

  LYNX_EXPORT_FOR_DEVTOOL void SetLineInfo(int32_t index, int64_t line_col);

  LYNX_EXPORT_FOR_DEVTOOL void PushDebugInfoToConstValues(const Value& value);

  LYNX_EXPORT_FOR_DEVTOOL void GetLineCol(int index, int& line, int& col);

  void SetSource(const std::string& source) { source_ = source; }
  const std::string GetSource() { return source_; }
  LYNX_EXPORT_FOR_DEVTOOL Value& GetScope();
  LYNX_EXPORT_FOR_DEVTOOL static void DecodeLineCol(uint64_t line_col,
                                                    int32_t& line,
                                                    int32_t& col);

  static uint32_t EncodeVariableInfo(int32_t type, int32_t reg_index,
                                     int32_t array_index, int32_t offset);

  LYNX_EXPORT_FOR_DEVTOOL static void DecodeVariableInfo(uint32_t val,
                                                         int32_t& type,
                                                         int32_t& reg_index,
                                                         int32_t& array_index,
                                                         int32_t& offset);

  void SetScope(Value& scopes) { scopes_ = scopes; }

  const auto& block_scope_stack() { return block_scope_stack_; }

  void PushBSStack(uint64_t id);

  void PopBSStack();

  const auto& loop_block_stack() { return loop_block_stack_; }

  void PushLoopBlockStack(uint64_t id);

  void PopLoopBlockStack();

  uint64_t GetLoopBlockStack();

  const std::vector<int64_t>& GetLineCol() const { return debug_line_col_; }

 protected:
  Function() = default;

 private:
  base::Vector<Instruction> op_codes_;

  base::InlineVector<Value, 8> const_values_;
  size_t const_size_ = 0;

  base::InlineVector<UpvalueInfo, 4> upvalues_;

  base::InlineVector<std::unique_ptr<SwitchInfo>, 4> switches_;

  base::InlineVector<fml::RefPtr<Function>, 4> child_functions_;

  int32_t params_size_ = -1;

  int32_t register_count_ = -1;

  // we use function-id and pc-index to generate sourceMap, then sourceMap treat
  // function-id as line number
  // and treat pc-index as column number, but sourceMap assume tha line number
  // is start from 1, so the function_id will start from 1, other than 0
  int64_t function_id_ = 0;
  std::string function_name_;
  std::size_t index_ = 0;
  int64_t current_line_col_ = -1;

  // blew is for debug
  std::vector<int64_t> debug_line_col_;
  // root function will hold compile source
  std::string source_;
  Value scopes_;

  friend class ContextBinaryWriter;
  friend class BaseBinaryReader;

  std::unordered_map<std::pair<lynx::base::String, uint64_t>, long, pair_hash>
      upvalue_array_;

  // These two stacks are used by code generator only.
  base::Stack<uint64_t> block_scope_stack_;
  base::Stack<uint64_t> loop_block_stack_;
  bool is_toplevel_function_ = false;
};

class Closure : public lepus::RefCounted {
 public:
  static fml::RefPtr<Closure> Create(fml::RefPtr<Function> function) {
    return fml::AdoptRef<Closure>(new Closure(std::move(function)));
  }
  static fml::RefPtr<Closure> From(const RestrictedValue& value) {
    if (unlikely(!value.IsClosure() || value.Ptr() == nullptr)) {
      return nullptr;
    }
    auto* ref = reinterpret_cast<lepus::RefCounted*>(value.Ptr());
    if (unlikely(ref->GetRefType() != RefType::kClosure)) {
      return nullptr;
    }
    return fml::RefPtr<Closure>(static_cast<Closure*>(ref));
  }
  void set_function(fml::RefPtr<Function> function) {
    function_ = std::move(function);
  }
  ~Closure() override = default;

  fml::WeakRefPtr<Function> function() {
    return fml::WeakRefPtr<Function>(function_.get());
  }

  void AddUpvalue(RestrictedValue* value) { upvalues_.push_back(value); }
  RestrictedValue* GetUpvalue(long index) {
    if (unlikely(index < 0 ||
                 static_cast<std::size_t>(index) >= upvalues_.size())) {
      return nullptr;
    }
    return upvalues_[index];
  }
  const auto& GetUpvalues() { return upvalues_; }
  void ClearUpvalues() { upvalues_.clear(); }
  void ReleaseSelf() const override { delete this; }

  void SetContext(const RestrictedValue& v) { context_ = v; }
  void ClearContext() { context_.SetNil(); }
  const RestrictedValue& GetContext() const { return context_; }

  RefType GetRefType() const override { return RefType::kClosure; }

 protected:
  Closure() = default;
  Closure(fml::RefPtr<Function> function) : function_(std::move(function)) {}

  friend class Value;

  void Reset() {
    function_ = nullptr;
    context_.SetNil();
    upvalues_.clear();
  }

 private:
  friend class ContextBinaryWriter;
  friend class BaseBinaryReader;
  friend class VMContext;

  base::InlineVector<RestrictedValue*, 4> upvalues_;
  RestrictedValue context_;
  fml::RefPtr<Function> function_;
};
}  // namespace lepus
}  // namespace lynx

#endif  // CORE_RUNTIME_LEPUS_FUNCTION_H_
