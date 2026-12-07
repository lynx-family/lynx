// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/event/key_event.h"

#include <atomic>
#include <sstream>

namespace clay {
namespace {
const char* c_key_event_type_string[] = {
    "KeyDown",
    "KeyUp",
    "KeyRepeat",
};

// Left and right keys are tracked separately so releasing one side does not
// clear a modifier still held on the other.
enum SidedModifierBits : uint32_t {
  kShiftLeftBit = 1 << 0,
  kShiftRightBit = 1 << 1,
  kControlLeftBit = 1 << 2,
  kControlRightBit = 1 << 3,
  kAltLeftBit = 1 << 4,
  kAltRightBit = 1 << 5,
  kMetaLeftBit = 1 << 6,
  kMetaRightBit = 1 << 7,
};

std::atomic<uint32_t> g_sided_modifiers{0};

uint32_t SidedBitForKey(LogicalKeyboardKey key) {
  switch (key) {
    case LogicalKeyboardKey::kShiftLeft:
    case LogicalKeyboardKey::kShift:
      return kShiftLeftBit;
    case LogicalKeyboardKey::kShiftRight:
      return kShiftRightBit;
    case LogicalKeyboardKey::kControlLeft:
    case LogicalKeyboardKey::kControl:
      return kControlLeftBit;
    case LogicalKeyboardKey::kControlRight:
      return kControlRightBit;
    case LogicalKeyboardKey::kAltLeft:
    case LogicalKeyboardKey::kAlt:
      return kAltLeftBit;
    case LogicalKeyboardKey::kAltRight:
      return kAltRightBit;
    case LogicalKeyboardKey::kMetaLeft:
    case LogicalKeyboardKey::kMeta:
      return kMetaLeftBit;
    case LogicalKeyboardKey::kMetaRight:
      return kMetaRightBit;
    default:
      return 0;
  }
}
}  // namespace

void UpdateKeyModifierState(const KeyEvent& event) {
  const uint32_t bit = SidedBitForKey(event.GetLogical());
  if (bit == 0) {
    return;
  }
  switch (event.GetType()) {
    case KeyEventType::kDown:
    case KeyEventType::kRepeat:
      g_sided_modifiers.fetch_or(bit, std::memory_order_relaxed);
      break;
    case KeyEventType::kUp:
      g_sided_modifiers.fetch_and(~bit, std::memory_order_relaxed);
      break;
    default:
      break;
  }
}

uint32_t GetKeyModifierState() {
  const uint32_t sided = g_sided_modifiers.load(std::memory_order_relaxed);
  uint32_t flags = kKeyModifierNone;
  if (sided & (kShiftLeftBit | kShiftRightBit)) {
    flags |= kKeyModifierShift;
  }
  if (sided & (kControlLeftBit | kControlRightBit)) {
    flags |= kKeyModifierControl;
  }
  if (sided & (kAltLeftBit | kAltRightBit)) {
    flags |= kKeyModifierAlt;
  }
  if (sided & (kMetaLeftBit | kMetaRightBit)) {
    flags |= kKeyModifierMeta;
  }
  return flags;
}

std::string KeyEvent::ToString() const {
  if (type_ < KeyEventType::kDown || type_ > KeyEventType::kRepeat) {
    return "InvalidKeyEvent";
  }
  std::stringstream ss;
  ss << "KeyEvent{" << c_key_event_type_string[static_cast<int>(type_)]
     << ",Time=" << timestamp_ << std::hex << ",PhysicalKey=0x"
     << static_cast<uint64_t>(physical_) << ",LogicalKey=0x"
     << static_cast<uint64_t>(logical_) << ",Character=" << character_ << "} ";
  return ss.str();
}

}  // namespace clay
