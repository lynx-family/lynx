// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/base_devtool/native/cdp_contract.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iterator>
#include <map>
#include <mutex>
#include <utility>

#include "base/include/log/logging.h"
#include "third_party/jsoncpp/include/json/reader.h"

namespace lynx {
namespace devtool {
namespace cdp_contract {
namespace {

// JSON value kinds a schema accepts. A schema may accept several kinds, which
// is how union types are represented. `number` also accepts integers.
enum TypeBits : uint16_t {
  kTypeNull = 1 << 0,
  kTypeBoolean = 1 << 1,
  kTypeInteger = 1 << 2,
  kTypeNumber = 1 << 3,
  kTypeString = 1 << 4,
  kTypeObject = 1 << 5,
  kTypeArray = 1 << 6,
  kTypeAny = 0xffff,
};

struct Schema;

struct Property {
  std::string_view name;
  const Schema* schema;
  bool required;
};

struct Schema {
  uint16_t types;
  const Property* properties;
  size_t property_count;
  const Schema* items;
  const std::string_view* enum_values;
  size_t enum_count;
  bool has_minimum;
  double minimum;
  bool has_maximum;
  double maximum;
};

struct Method {
  std::string_view name;
  const Schema* params;
  const Schema* result;
  bool engine;
};

struct Event {
  std::string_view name;
  const Schema* params;
};

#include "cdp_contract_data.inc"

template <typename T, size_t N>
const T* Lookup(const T (&table)[N], std::string_view name) {
  auto it = std::lower_bound(
      std::begin(table), std::end(table), name,
      [](const T& entry, std::string_view key) { return entry.name < key; });
  return it != std::end(table) && it->name == name ? it : nullptr;
}

std::string_view String(const Json::Value& value) {
  const char* begin = nullptr;
  const char* end = nullptr;
  if (!value.isString() || !value.getString(&begin, &end)) {
    return {};
  }
  return {begin, static_cast<size_t>(end - begin)};
}

bool Compressed(const Json::Value& value) {
  return value.isObject() && value["compress"].isBool() &&
         value["compress"].asBool();
}

// Bound both parsing and traversal. JsonCpp can abort on excessive nesting,
// so conservatively count opening delimiters before parsing a raw envelope.
bool Parse(const std::string& raw, Json::Value& value) {
  if (raw.size() > 64 * 1024) return false;
  size_t containers = 0;
  for (char c : raw) {
    if ((c == '[' || c == '{') && ++containers > 64) return false;
  }
  return Json::Reader().parse(raw, value, false);
}

TypeBits Kind(const Json::Value& value) {
  switch (value.type()) {
    case Json::objectValue:
      return kTypeObject;
    case Json::arrayValue:
      return kTypeArray;
    case Json::stringValue:
      return kTypeString;
    case Json::booleanValue:
      return kTypeBoolean;
    case Json::intValue:
    case Json::uintValue:
      return kTypeInteger;
    case Json::realValue:
      return kTypeNumber;
    default:
      return kTypeNull;
  }
}

std::string TypeNames(uint16_t types) {
  constexpr const char* names[] = {"null",   "boolean", "integer", "number",
                                   "string", "object",  "array"};
  std::string result;
  for (size_t i = 0; i < std::size(names); ++i) {
    if (types & (1u << i)) {
      if (!result.empty()) result += " or ";
      result += names[i];
    }
  }
  return result;
}

struct Check {
  std::string_view name;
  std::string path;
  size_t remaining = 2048;

  Status Fail(std::string_view reason) const {
    // All text comes from the compiled schema. Never include a payload,
    // a user-provided key, an expression or a file name.
    static std::atomic<unsigned> count{0};
    const auto n = count.fetch_add(1, std::memory_order_relaxed);
    if (n < 20 || n % 1024 == 0) {
      LOGW("CDP " << std::string(name) << " " << path << " "
                  << std::string(reason));
    }
    return Status::kMismatch;
  }

  Status Visit(const Schema& schema, const Json::Value& value,
               size_t depth = 0) {
    if (depth > 32 || remaining == 0) return Status::kSkipped;
    --remaining;
    if (schema.types == kTypeAny) return Status::kValid;
    auto kind = Kind(value);
    if (!(kind & schema.types) &&
        !(kind == kTypeInteger && (schema.types & kTypeNumber))) {
      return Fail("expected " + TypeNames(schema.types) + ", got " +
                  TypeNames(kind));
    }
    if (kind == kTypeNumber || kind == kTypeInteger) {
      auto number = value.asDouble();
      if (!std::isfinite(number) ||
          (schema.has_minimum && number < schema.minimum) ||
          (schema.has_maximum && number > schema.maximum)) {
        return Fail("out of range");
      }
    }
    if (kind == kTypeString && schema.enum_count) {
      auto end = schema.enum_values + schema.enum_count;
      if (std::find(schema.enum_values, end, String(value)) == end) {
        return Fail("invalid enum");
      }
    }
    const size_t prefix = path.size();
    if (kind == kTypeObject) {
      for (size_t i = 0; i < schema.property_count; ++i) {
        const auto& field = schema.properties[i];
        const char* key = field.name.data();
        auto child = value.find(key, key + field.name.size());
        if (!field.required && (!child || child->isNull())) continue;
        path += '.';
        path.append(field.name);
        if (!child) return Fail("missing required field");
        auto status = Visit(*field.schema, *child, depth + 1);
        if (status != Status::kValid) return status;
        path.resize(prefix);
      }
    } else if (kind == kTypeArray && schema.items) {
      if (value.size() > remaining) return Status::kSkipped;
      for (Json::ArrayIndex i = 0; i < value.size(); ++i) {
        path += "[" + std::to_string(i) + "]";
        auto status = Visit(*schema.items, value[i], depth + 1);
        if (status != Status::kValid) return status;
        path.resize(prefix);
      }
    }
    return Status::kValid;
  }
};

Status Params(std::string_view name, const Schema& schema,
              const Json::Value& params, const char* path) {
  if (params.isNull()) {
    return Check{name, path}.Visit(schema, Json::Value(Json::objectValue));
  }
  return Check{name, path}.Visit(schema, params);
}

Status Reply(const Method& method, int64_t id, const Json::Value& msg) {
  if (!msg.isObject() || !msg["id"].isInt64() || msg["id"].asInt64() != id) {
    return Status::kSkipped;
  }
  if (msg.isMember("error")) {
    const auto& error = msg["error"];
    if (!msg.isMember("result") && error.isObject() && error["code"].isInt() &&
        error["message"].isString()) {
      return Status::kValid;
    }
    return Check{method.name, "error"}.Fail("invalid error envelope");
  }
  if (!msg.isMember("result")) {
    return Check{method.name, "result"}.Fail("missing result");
  }
  if (Compressed(msg["result"])) return Status::kSkipped;
  return Check{method.name, "result"}.Visit(*method.result, msg["result"]);
}

// The responder still controls fallback and one-shot delivery. Legacy
// handlers that retrieve its sender keep the same checks, even asynchronously.
class ObservedSender final : public MessageSender {
 public:
  ObservedSender(const std::shared_ptr<MessageSender>& sender, int64_t id,
                 const Method& method)
      : sender_(sender), id_(id), method_(method) {}
  void SendMessage(const std::string& type, const Json::Value& msg) override {
    if (type == "CDP") Reply(method_, id_, msg);
    sender_->SendMessage(type, msg);
  }
  void SendMessage(const std::string& type, const std::string& msg) override {
    Json::Value value;
    if (type == "CDP" && Parse(msg, value)) Reply(method_, id_, value);
    sender_->SendMessage(type, msg);
  }

 private:
  std::shared_ptr<MessageSender> sender_;
  int64_t id_;
  const Method& method_;
};

using Clock = std::chrono::steady_clock;
struct Pending {
  const Method* method;
  Clock::time_point started;
  size_t outstanding = 1;
};

// Keep weak ownership and bound pending requests per live delegate. A
// duplicate id is quarantined until every outstanding reply is accounted
// for. No connection or debugger lifetime is extended.
struct Registry {
  std::mutex mutex;
  using Owner = std::weak_ptr<void>;
  using Key = std::pair<int, int>;
  struct Entries {
    std::map<Key, Pending> pending;
    size_t outstanding = 0;
    bool saturated = false;
  };
  std::map<Owner, Entries, std::owner_less<Owner>> delegates;

  static Registry& Get() {
    static Registry registry;
    return registry;
  }

  void Sweep() {
    for (auto it = delegates.begin(); it != delegates.end();) {
      if (it->first.expired()) {
        it = delegates.erase(it);
      } else {
        ++it;
      }
    }
  }
};
}  // namespace

Status CheckParams(std::string_view name, const Json::Value& params) {
  auto method = Lookup(kMethods, name);
  return method ? Params(method->name, *method->params, params, "params")
                : Status::kUnknown;
}

std::shared_ptr<MessageSender> ObserveRequest(
    const std::shared_ptr<MessageSender>& sender, int64_t id,
    std::string_view name, const Json::Value& request) {
  auto method = Lookup(kMethods, name);
  if (!method) return sender;
  Params(method->name, *method->params, request["params"], "params");
  if (method->engine || !sender) return sender;
  return std::make_shared<ObservedSender>(sender, id, *method);
}

Status ObserveEvent(const std::string& type, const Json::Value& msg) {
  if (type != "CDP" || !msg.isObject() || msg.isMember("id") ||
      !msg["method"].isString() || Compressed(msg["params"])) {
    return Status::kSkipped;
  }
  auto event = Lookup(kEvents, String(msg["method"]));
  return event ? Params(event->name, *event->params, msg["params"],
                        "event.params")
               : Status::kUnknown;
}

Status ObserveEvent(const std::string& type, const std::string& msg) {
  Json::Value value;
  return type == "CDP" && Parse(msg, value) ? ObserveEvent(type, value)
                                            : Status::kSkipped;
}

void Remember(const std::weak_ptr<void>& delegate, int view, int id,
              std::string_view name) {
  if (id <= 0 || delegate.expired()) return;
  auto method = Lookup(kMethods, name);
  auto& registry = Registry::Get();
  std::lock_guard<std::mutex> lock(registry.mutex);
  registry.Sweep();
  auto& state = registry.delegates[delegate];
  if (state.saturated) return;
  if (state.outstanding >= 256) {
    // A discarded command might reply after id reuse. Pause this delegate
    // until it is destroyed, without affecting other engines.
    state.saturated = true;
    state.pending.clear();
    return;
  }
  ++state.outstanding;
  // Unknown engine extensions must also participate in collision detection.
  auto result = state.pending.emplace(
      Registry::Key{view, id},
      Pending{method && method->engine ? method : nullptr, Clock::now()});
  if (!result.second) {
    result.first->second.method = nullptr;
    ++result.first->second.outstanding;
  }
}

Status ObserveReply(const std::weak_ptr<void>& delegate, int view, int id,
                    const std::string& reply) {
  const Method* method;
  {
    auto& registry = Registry::Get();
    std::lock_guard<std::mutex> lock(registry.mutex);
    auto owner = registry.delegates.find(delegate);
    if (owner == registry.delegates.end()) return Status::kSkipped;
    auto& entries = owner->second.pending;
    auto it = entries.find({view, id});
    if (it == entries.end()) return Status::kSkipped;
    auto& entry = it->second;
    method = Clock::now() - entry.started > std::chrono::seconds(30)
                 ? nullptr
                 : entry.method;
    --owner->second.outstanding;
    if (--entry.outstanding == 0) entries.erase(it);
    if (entries.empty()) registry.delegates.erase(owner);
  }
  if (!method) return Status::kSkipped;
  Json::Value value;
  return Parse(reply, value) ? Reply(*method, id, value) : Status::kSkipped;
}

void Invalidate(const std::weak_ptr<void>& delegate, int view) {
  auto& registry = Registry::Get();
  std::lock_guard<std::mutex> lock(registry.mutex);
  auto owner = registry.delegates.find(delegate);
  if (owner == registry.delegates.end()) return;
  for (auto& entry : owner->second.pending) {
    if (entry.first.first == view) entry.second.method = nullptr;
  }
}

}  // namespace cdp_contract
}  // namespace devtool
}  // namespace lynx
