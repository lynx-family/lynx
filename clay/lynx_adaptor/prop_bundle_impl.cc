// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/lynx_adaptor/prop_bundle_impl.h"

#include <stdint.h>

#include <utility>

#include "clay/lynx_adaptor/value_converter.h"
#include "clay/ui/component/keywords.h"
#include "core/gesture/gesture_config.h"

namespace lynx {

namespace {

clay::Value::Map ShallowCloneMap(const clay::Value::Map& map) {
  clay::Value::Map result;
  result.reserve(map.size());
  for (const auto& [key, value] : map) {
    ValueConverter::InitShallowCopy(value, result[key]);
  }
  return result;
}

}  // namespace

PropBundleImpl::SharedData::SharedData(
    const clay::Value::Map& props,
    const std::vector<std::string>& event_handlers)
    : map_(ShallowCloneMap(props)), event_handlers_(event_handlers) {}

PropBundleImpl::SharedData::SharedData(const SharedData& other)
    : map_(ShallowCloneMap(other.map_)),
      event_handlers_(other.event_handlers_),
      gesture_detector_map_(other.gesture_detector_map_) {}

PropBundleImpl::PropBundleImpl() : data_(std::make_shared<SharedData>()) {}

PropBundleImpl::PropBundleImpl(std::shared_ptr<SharedData> data)
    : data_(std::move(data)) {
  if (!data_) {
    data_ = std::make_shared<SharedData>();
  }
}

PropBundleImpl::~PropBundleImpl() = default;

PropBundleImpl::PropBundleImpl(const clay::Value::Map& props,
                               const std::vector<std::string>& event_handlers)
    : data_(std::make_shared<SharedData>(props, event_handlers)) {}

PropBundleImpl::SharedData& PropBundleImpl::UniqueData() {
  if (!data_) {
    data_ = std::make_shared<SharedData>();
    return *data_;
  }

  if (data_.use_count() != 1) {
    data_ = std::make_shared<SharedData>(*data_);
  }
  return *data_;
}

void PropBundleImpl::SetNullProps(const char* key) {
  UniqueData().map_[key] = clay::Value::Null();
}

void PropBundleImpl::SetProps(const char* key, unsigned int value) {
  UniqueData().map_[key] = clay::Value{value};
}

void PropBundleImpl::SetProps(const char* key, int value) {
  UniqueData().map_[key] = clay::Value{value};
}

bool PropBundleImpl::Contains(const char* key) const {
  return data_->map_.find(key) != data_->map_.end();
}

void PropBundleImpl::SetProps(const char* key, const char* value) {
  UniqueData().map_[key] = clay::Value(value);
}
void PropBundleImpl::SetProps(const char* key, bool value) {
  UniqueData().map_[key] = clay::Value{value};
}

void PropBundleImpl::SetProps(const char* key, double value) {
  UniqueData().map_[key] = clay::Value{value};
}

void PropBundleImpl::SetProps(const char* key, const pub::Value& value) {
  UniqueData().map_[key] = ValueConverter::CreateClayValue(value);
}

void PropBundleImpl::SetProps(const pub::Value& value) {
  auto prev_value_vector =
      pub::ScopedCircleChecker::InitVectorIfNecessary(value);
  auto& map = UniqueData().map_;
  value.ForeachMap(
      [&map, &prev_value_vector](const pub::Value& k, const pub::Value& v) {
        map[k.str().c_str()] =
            ValueConverter::CreateClayValue(v, prev_value_vector.get(), 1);
      });
}

void PropBundleImpl::SetNullPropsByID(tasm::CSSPropertyID id) {
  auto property_name = clay::GetCSSPropertyName(id);
  SetNullProps(property_name);
}

void PropBundleImpl::SetPropsByID(tasm::CSSPropertyID id, unsigned int value) {
  auto property_name = clay::GetCSSPropertyName(id);
  SetProps(property_name, value);
}

void PropBundleImpl::SetPropsByID(tasm::CSSPropertyID id, int value) {
  auto property_name = clay::GetCSSPropertyName(id);
  SetProps(property_name, value);
}

void PropBundleImpl::SetPropsByID(tasm::CSSPropertyID id, const char* value) {
  auto property_name = clay::GetCSSPropertyName(id);
  SetProps(property_name, value);
}

void PropBundleImpl::SetPropsByID(tasm::CSSPropertyID id, bool value) {
  auto property_name = clay::GetCSSPropertyName(id);
  SetProps(property_name, value);
}

void PropBundleImpl::SetPropsByID(tasm::CSSPropertyID id, double value) {
  auto property_name = clay::GetCSSPropertyName(id);
  SetProps(property_name, value);
}

void PropBundleImpl::SetPropsByID(tasm::CSSPropertyID id,
                                  const pub::Value& value) {
  auto property_name = clay::GetCSSPropertyName(id);
  SetProps(property_name, value);
}

void PropBundleImpl::SetPropsByID(tasm::CSSPropertyID id, const uint8_t* data,
                                  size_t size) {
  auto property_name = clay::GetCSSPropertyName(id);
  auto array = ValueConverter::CreateClayValue(data, size);
  UniqueData().map_[property_name] = std::move(array);
}

void PropBundleImpl::SetPropsByID(tasm::CSSPropertyID id, const uint32_t* data,
                                  size_t size) {
  auto property_name = clay::GetCSSPropertyName(id);
  auto array = ValueConverter::CreateClayValue(data, size);
  UniqueData().map_[property_name] = std::move(array);
}

void PropBundleImpl::SetEventHandler(const pub::Value& event) {
  auto name = event.GetValueAtIndex(0);
  UniqueData().event_handlers_.emplace_back(name->str().c_str());
}

void PropBundleImpl::ResetEventHandler() {
  UniqueData().event_handlers_.clear();
}

void PropBundleImpl::SetGestureDetector(const tasm::GestureDetector& detector) {
  auto& data = UniqueData();
  if (!data.gesture_detector_map_) {
    data.gesture_detector_map_ = clay::GestureMap();
  }
  if (auto definition = tasm::gesture::SnapshotGestureDetector(detector)) {
    data.gesture_detector_map_->insert_or_assign(detector.gesture_id(),
                                                 std::move(*definition));
  } else {
    data.gesture_detector_map_->erase(detector.gesture_id());
  }
}

void PropBundleImpl::ResetGestureDetector() {
  UniqueData().gesture_detector_map_ = clay::GestureMap();
}

fml::RefPtr<tasm::PropBundle> PropBundleCreatorClay::CreatePropBundle() {
  return fml::MakeRefCounted<PropBundleImpl>();
}

}  // namespace lynx
