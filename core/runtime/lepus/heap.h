// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef CORE_RUNTIME_LEPUS_HEAP_H_
#define CORE_RUNTIME_LEPUS_HEAP_H_

#include <utility>
#include <vector>

#include "core/runtime/lepus/function.h"
#include "core/runtime/lepus/op_code.h"
#include "core/runtime/lepus/restricted_value.h"

namespace lynx {
namespace lepus {
class Heap {
 public:
  Heap() : heap_(kBaseHeapSize) { top_ = &heap_[0]; }
  RestrictedValue* top_;
  RestrictedValue* base() { return &heap_[0]; }

 private:
  friend class ContextBinaryWriter;
  static constexpr int kBaseHeapSize = 10240;
  std::vector<RestrictedValue> heap_;
};

struct Frame {
  RestrictedValue* register_;

  // The closure being executed, null for C function frames and the top frame.
  // The register that held the callee stays writable by bytecode while the
  // frame is live, so the frame owns the closure validated at call time instead
  // of pointing back to that register.
  fml::RefPtr<Closure> closure_;

  RestrictedValue* return_;

  const Instruction* instruction_;

  const Instruction* end_;

  Frame* prev_frame_;

  int current_pc_;

  // for lepus debugger
  int32_t debugger_frame_id_;

  Frame()
      : register_(nullptr),
        return_(nullptr),
        instruction_(nullptr),
        end_(nullptr),
        prev_frame_(nullptr),
        current_pc_(0) {}

  Frame(RestrictedValue* reg, fml::RefPtr<Closure> closure,
        RestrictedValue* ret, const Instruction* ins, const Instruction* end,
        Frame* prev_frame, int current_pc)
      : register_(reg),
        closure_(std::move(closure)),
        return_(ret),
        instruction_(ins),
        end_(end),
        prev_frame_(prev_frame),
        current_pc_(current_pc) {}
  void SetDebuggerFrameId(int32_t id) { debugger_frame_id_ = id; }
};
}  // namespace lepus
}  // namespace lynx

#endif  // CORE_RUNTIME_LEPUS_HEAP_H_
