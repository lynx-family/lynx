// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/js/bindings/js_intersection_observer_manager.h"

#include <cmath>
#include <limits>
#include <string>
#include <string_view>

#include "base/include/string/string_number_convert.h"
#include "base/include/string/string_utils.h"
#include "base/include/value/base_string.h"
#include "core/runtime/js/jsi/jsi.h"
#include "core/value_wrapper/value_impl_piper.h"
#include "core/value_wrapper/value_wrapper_utils.h"

namespace lynx::runtime::js {
namespace {

std::optional<int32_t> IntersectionObserverId(const Value& value) {
  if (!value.isNumber()) {
    return std::nullopt;
  }
  const double number = value.getNumber();
  if (!(number >= 0 && number <= std::numeric_limits<int32_t>::max())) {
    return std::nullopt;
  }
  return static_cast<int32_t>(number);
}

tasm::IntersectionObserverMargin ParseIntersectionObserverMargin(
    const lepus::Value& value) {
  using Unit = tasm::IntersectionObserverMargin::Unit;
  if (value.IsNumber()) {
    const float number = static_cast<float>(value.Number());
    return {std::isfinite(number) ? number : 0.f, Unit::kCssPx};
  }
  if (!value.IsString()) {
    return {};
  }
  const std::string input = value.StdString();
  auto text =
      base::TrimString(std::string_view(input), " \t\n\r\f\v", base::TRIM_ALL);
  auto unit = Unit::kCssPx;
  if (base::EndsWith(text, "rpx")) {
    unit = Unit::kRpx;
    text.remove_suffix(3);
  } else if (base::EndsWith(text, "ppx")) {
    unit = Unit::kPhysicalPx;
    text.remove_suffix(3);
  } else if (base::EndsWith(text, "px")) {
    text.remove_suffix(2);
  }
  float number = 0.f;
  return base::StringToFloat(std::string(text), number, true)
             ? tasm::IntersectionObserverMargin{number, unit}
             : tasm::IntersectionObserverMargin{};
}

}  // namespace

std::optional<tasm::IntersectionObserverCommand>
JSIntersectionObserverManager::PrepareCommand(Runtime& rt, const Value* args,
                                              size_t count) {
  BASE_STATIC_STRING_DECL(kThresholds, "thresholds");
  BASE_STATIC_STRING_DECL(kInitialRatio, "initialRatio");
  BASE_STATIC_STRING_DECL(kEnableGlobalEvent, "__enableGlobalEvent");
  BASE_STATIC_STRING_DECL(kLeft, "left");
  BASE_STATIC_STRING_DECL(kTop, "top");
  BASE_STATIC_STRING_DECL(kRight, "right");
  BASE_STATIC_STRING_DECL(kBottom, "bottom");
  using Operation = tasm::IntersectionObserverCommand::Operation;
  if (count < 3 || !args[0].isString() || !args[2].isString()) {
    return std::nullopt;
  }
  const auto id = IntersectionObserverId(args[1]);
  if (!id) {
    return std::nullopt;
  }
  const auto operation = args[0].getString(rt).utf8(rt);
  tasm::IntersectionObserverCommand command;
  command.selector = args[2].getString(rt).utf8(rt);
  if (count > 5 && args[5].isString()) {
    command.component_id = args[5].getString(rt).utf8(rt);
  }
  if (operation == "create") {
    command.operation = Operation::kCreate;
    command.options.observer_id = *id;
  } else if (operation == "disconnect") {
    command.operation = Operation::kDisconnect;
  } else if (operation == "observe") {
    const auto callback =
        count > 4 ? IntersectionObserverId(args[4]) : std::nullopt;
    if (!callback) {
      return std::nullopt;
    }
    command.operation = Operation::kObserve;
    command.callback_id = *callback;
  } else if (operation == "element") {
    command.operation = Operation::kElement;
  } else if (operation == "viewport") {
    command.operation = Operation::kViewport;
  } else if (operation == "screen") {
    command.operation = Operation::kScreen;
  } else {
    return std::nullopt;
  }

  if (command.operation == Operation::kCreate) {
    auto [entry, inserted] = registrations_.try_emplace(*id);
    if (!inserted) {
      return std::nullopt;
    }
    entry->second = std::make_shared<tasm::IntersectionObserverRegistration>();
    command.registration = entry->second;
  } else {
    const auto entry = registrations_.find(*id);
    if (entry == registrations_.end()) {
      return std::nullopt;
    }
    command.registration = entry->second;
    if (command.operation == Operation::kDisconnect) {
      registrations_.erase(entry);
    }
  }

  if (count > 3 && args[3].isObject()) {
    const auto options = pub::ValueUtils::ConvertValueToLepusValue(
        pub::ValueImplPiper(rt, args[3]));
    if (command.operation == Operation::kCreate) {
      const auto thresholds = options.GetProperty(kThresholds);
      if (thresholds.IsArrayOrJSArray()) {
        for (int i = 0; i < thresholds.GetLength(); ++i) {
          const auto value = thresholds.GetProperty(static_cast<uint32_t>(i));
          if (value.IsNumber()) {
            command.options.thresholds.push_back(value.Number());
          }
        }
      }
      const auto initial_ratio = options.GetProperty(kInitialRatio);
      if (initial_ratio.IsNumber()) {
        command.options.initial_ratio = initial_ratio.Number();
      }
      const auto global = options.GetProperty(kEnableGlobalEvent);
      command.options.global_event = global.IsBool() && global.Bool();
    } else {
      const base::String keys[] = {kLeft, kTop, kRight, kBottom};
      for (size_t side = 0; side < command.margins.size(); ++side) {
        command.margins[side] =
            ParseIntersectionObserverMargin(options.GetProperty(keys[side]));
      }
    }
  }
  return command;
}

bool JSIntersectionObserverManager::CanDeliver(
    const tasm::IntersectionObserverNotification& notification) const {
  const auto entry = registrations_.find(notification.observer_id);
  return entry != registrations_.end() &&
         entry->second == notification.registration.lock() &&
         entry->second->active;
}

bool JSIntersectionObserverManager::Reset() {
  if (registrations_.empty()) {
    return false;
  }
  registrations_.clear();
  return true;
}

}  // namespace lynx::runtime::js
