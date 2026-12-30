// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/hsr_script_request.h"

#include <utility>

namespace lynx {
namespace devtool {
namespace {

bool ParseThread(const Json::Value& params, HSRScriptRequest& request,
                 std::string& error) {
  if (!params.isMember("thread")) return true;
  const auto& value = params["thread"];
  const auto thread = value.isString() ? value.asString() : std::string();
  if (thread == "bts") {
    request.thread = HSRScriptRequest::Thread::kBTS;
  } else if (thread == "mts") {
    request.thread = HSRScriptRequest::Thread::kMTS;
  } else if (thread == "ui") {
    request.thread = HSRScriptRequest::Thread::kUI;
  } else {
    error = "Expected thread: bts, mts or ui";
    return false;
  }
  return true;
}

bool ParseNamespace(const Json::Value& params, HSRScriptRequest& request,
                    std::string& error) {
  if (!params.isMember("namespace")) return true;
  const auto& value = params["namespace"];
  if (!value.isString()) {
    error = "Expected string namespace";
    return false;
  }
  request.ns = value.asString() == "agent-lynx" ? "agent-lynx" : "default";
  return true;
}

}  // namespace

bool ParseHSRLoadScript(const Json::Value& params, HSRScriptRequest& request,
                        std::string& error) {
  if (!params.isObject() || !params["source"].isObject()) {
    error = "Expected object source";
    return false;
  }
  const auto& source = params["source"];
  if (!source["type"].isString()) {
    error = "Expected source.type: inline or url";
    return false;
  }
  const auto type = source["type"].asString();
  HSRScriptRequest parsed;
  if (!ParseThread(params, parsed, error)) return false;
  if (!ParseNamespace(params, parsed, error)) return false;
  if (type == "inline") {
    if (!source["script"].isString() || source.isMember("url")) {
      error = "Expected source.script without source.url for inline scripts";
      return false;
    }
    parsed.source = source["script"].asString();
  } else if (type == "url") {
    const auto& url = source["url"];
    if (url.isString() && !source.isMember("script")) {
      parsed.source = url.asString();
    }
    if (parsed.source.empty()) {
      error = "Expected non-empty source.url without source.script";
      return false;
    }
    parsed.source_type = HSRScriptRequest::SourceType::kUrl;
  } else {
    error = "Expected source.type: inline or url";
    return false;
  }
  request = std::move(parsed);
  return true;
}

bool ParseHSREvaluate(const Json::Value& params, HSRScriptRequest& request,
                      std::string& error) {
  if (!params.isObject() || !params["expression"].isString()) {
    error = "Expected string expression";
    return false;
  }
  HSRScriptRequest parsed{HSRScriptRequest::Operation::kEvaluate,
                          HSRScriptRequest::SourceType::kInline,
                          params["expression"].asString()};
  if (!ParseThread(params, parsed, error)) return false;
  if (!ParseNamespace(params, parsed, error)) return false;
  if (params.isMember("debug")) {
    if (!params["debug"].isBool()) {
      error = "Expected boolean debug";
      return false;
    }
    parsed.debug = params["debug"].asBool();
  }
  request = std::move(parsed);
  return true;
}

bool ParseHSRSchemaLoad(const Json::Value& params, HSRScriptRequest& request,
                        std::string& error) {
  if (!params.isObject() || !params["target"].isString()) {
    error = "Expected schema target: script or url";
    return false;
  }
  Json::Value normalized(Json::objectValue);
  if (params.isMember("thread")) normalized["thread"] = params["thread"];
  if (params.isMember("namespace")) {
    normalized["namespace"] = params["namespace"];
  }
  auto& source = normalized["source"];
  const auto target = params["target"].asString();
  if (target == "script") {
    if (params.isMember("url")) {
      error = "Unexpected schema url for target=script";
      return false;
    }
    source["type"] = "inline";
    source["script"] = params["script"];
  } else if (target == "url") {
    if (params.isMember("script")) {
      error = "Unexpected schema script for target=url";
      return false;
    }
    source["type"] = "url";
    source["url"] = params["url"];
  } else {
    error = "Expected schema target: script or url";
    return false;
  }
  return ParseHSRLoadScript(normalized, request, error);
}

}  // namespace devtool
}  // namespace lynx
