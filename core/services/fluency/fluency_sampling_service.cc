// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/services/fluency/fluency_sampling_service.h"

#include <cmath>
#include <random>

#include "third_party/rapidjson/document.h"

namespace lynx {
namespace tasm {
namespace {

constexpr size_t kMaxRules = 50000;
constexpr int64_t kMaxConfigVersion = 9007199254740991LL;
constexpr std::string_view kFluencyEvent = "lynxsdk_fluency_event";

bool IsValidPageId(std::string_view id) {
  constexpr std::string_view kSuffix = "/template.js";
  if (id.size() > FluencySamplingService::kMaxPageIdBytes ||
      id.size() <= kSuffix.size() ||
      id.substr(id.size() - kSuffix.size()) != kSuffix) {
    return false;
  }
  for (size_t start = 0;;) {
    const size_t slash = id.find('/', start);
    const auto segment = id.substr(start, slash - start);
    if (segment.empty() || segment == "." || segment == "..") {
      return false;
    }
    for (const char c : segment) {
      if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) {
        return false;
      }
    }
    if (slash == std::string_view::npos) {
      return true;
    }
    start = slash + 1;
  }
}

bool DrawSample(double rate) {
  if (rate <= 0 || rate >= 1) {
    return rate == 1;
  }
  thread_local std::mt19937 random(std::random_device{}());
  return std::generate_canonical<double, 53>(random) < rate;
}

}  // namespace

FluencySamplingService& FluencySamplingService::GetInstance() {
  static FluencySamplingService service;
  return service;
}

bool FluencySamplingService::Install(std::string_view config) {
  if (config.empty() || config.size() > kMaxConfigBytes ||
      config.find('\0') != std::string_view::npos) {
    return false;
  }

  rapidjson::Document doc;
  doc.Parse<rapidjson::kParseIterativeFlag>(config.data(), config.size());
  if (doc.HasParseError() || !doc.IsObject() || doc.MemberCount() != 2) {
    return false;
  }
  const auto version = doc.FindMember("config_version");
  const auto rules = doc.FindMember("rules");
  if (version == doc.MemberEnd() || !version->value.IsInt64() ||
      rules == doc.MemberEnd() || !rules->value.IsArray() ||
      rules->value.Size() > kMaxRules) {
    return false;
  }
  const int64_t candidate_version = version->value.GetInt64();
  if (candidate_version <= 0 || candidate_version > kMaxConfigVersion) {
    return false;
  }

  std::unordered_map<std::string, double> candidate;
  candidate.reserve(rules->value.Size());
  for (const auto& rule : rules->value.GetArray()) {
    if (!rule.IsObject() || rule.MemberCount() != 3) {
      return false;
    }
    const auto event = rule.FindMember("event");
    const auto page = rule.FindMember("page_id");
    const auto rate = rule.FindMember("sample_rate");
    if (event == rule.MemberEnd() || !event->value.IsString() ||
        std::string_view(event->value.GetString(),
                         event->value.GetStringLength()) != kFluencyEvent ||
        page == rule.MemberEnd() || !page->value.IsString() ||
        rate == rule.MemberEnd() || !rate->value.IsNumber()) {
      return false;
    }
    const std::string_view page_id(page->value.GetString(),
                                   page->value.GetStringLength());
    const double probability = rate->value.GetDouble();
    if (!IsValidPageId(page_id) || !std::isfinite(probability) ||
        probability < 0 || probability > 1 ||
        !candidate.emplace(page_id, probability).second) {
      return false;
    }
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (candidate_version <= config_version_) {
      return false;
    }
    config_version_ = candidate_version;
    rates_.swap(candidate);
  }
  return true;
}

std::optional<FluencySamplingService::Decision>
FluencySamplingService::SamplePage(const std::string& page_id) {
  Decision result;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto rule = rates_.find(page_id);
    if (rule == rates_.end()) {
      return std::nullopt;
    }
    result.config_version = config_version_;
    result.sample_rate = rule->second;
  }
  result.collect = DrawSample(result.sample_rate);
  return result;
}

}  // namespace tasm
}  // namespace lynx
