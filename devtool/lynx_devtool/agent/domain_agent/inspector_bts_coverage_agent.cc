// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/domain_agent/inspector_bts_coverage_agent.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "base/include/fml/task_runner.h"
#include "core/renderer/utils/lynx_env.h"
#include "devtool/base_devtool/native/public/cdp_param_utils.h"
#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator_base.h"
#include "devtool/lynx_devtool/bts_coverage/bts_coverage.h"
#include "devtool/lynx_devtool/js_debug/helper/js_debug_helper.h"
#include "third_party/modp_b64/modp_b64.h"

namespace lynx::devtool {
namespace {
using CoverageHandler = void (*)(BtsCoverage*,
                                 const std::shared_ptr<CDPResponder>&,
                                 const Json::Value&,
                                 const fml::RefPtr<fml::TaskRunner>&);

Json::Value CoverageResultInfo(const std::string& recording_id) {
  Json::Value result(Json::objectValue);
  result["recordingId"] = recording_id;
  result["thread"] = "background";
  result["runtime"] = "quickjs";
  return result;
}

void GetCoverageStatus(BtsCoverage* coverage,
                       const std::shared_ptr<CDPResponder>& responder,
                       const Json::Value&,
                       const fml::RefPtr<fml::TaskRunner>&) {
  const auto status = coverage ? coverage->GetStatus() : BtsCoverage::Status{};
  auto result = CoverageResultInfo(status.recording_id);
  result["supported"] = coverage != nullptr;
  result["recording"] = status.recording;
  result["stopping"] = status.stopping;
  result["ended"] = status.ended;
  result["runtimeCount"] = static_cast<Json::UInt64>(status.runtime_count);
  responder->SendSuccess(std::move(result));
}

void StartCoverage(BtsCoverage* coverage,
                   const std::shared_ptr<CDPResponder>& responder,
                   const Json::Value&, const fml::RefPtr<fml::TaskRunner>&) {
  auto& env = tasm::LynxEnv::GetInstance();
  if (!env.IsDevToolEnabled() && !env.IsDebugModeEnabled()) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Enable Lynx DevTool to start BTS coverage");
    return;
  }
  std::string recording_id, error;
  if (!coverage->Start(recording_id, error)) {
    responder->SendError(CDPErrorCode::ServerError, error);
    return;
  }
  auto result = CoverageResultInfo(recording_id);
  result["started"] = true;
  responder->SendSuccess(std::move(result));
}

void EndCoverage(BtsCoverage* coverage,
                 const std::shared_ptr<CDPResponder>& responder,
                 const Json::Value& params,
                 const fml::RefPtr<fml::TaskRunner>& runner) {
  if (params.isMember("recordingId") &&
      (!params["recordingId"].isString() ||
       params["recordingId"].asString().empty())) {
    responder->SendError(CDPErrorCode::InvalidParams,
                         "recordingId must be a nonempty string");
    return;
  }
  int timeout_ms = 5000;
  if ((params.isMember("timeoutMs") &&
       !ReadIntParam(params["timeoutMs"], timeout_ms)) ||
      timeout_ms < 1 || timeout_ms > 60000) {
    responder->SendError(CDPErrorCode::InvalidParams,
                         "timeoutMs must be an integer between 1 and 60000");
    return;
  }
  std::string error;
  if (!coverage->End(
          params.get("recordingId", "").asString(), timeout_ms, runner,
          [responder](const BtsCoverage::Result& result) {
            Json::Value response(Json::objectValue);
            response["recordingId"] = result.recording_id;
            response["dataLossOccurred"] = result.data_loss;
            responder->SendSuccess(std::move(response));
          },
          error)) {
    responder->SendError(CDPErrorCode::ServerError, error);
    return;
  }
}

void ReadCoverage(BtsCoverage* coverage,
                  const std::shared_ptr<CDPResponder>& responder,
                  const Json::Value& params,
                  const fml::RefPtr<fml::TaskRunner>&) {
  int requested_offset = 0;
  if (!params["recordingId"].isString() ||
      params["recordingId"].asString().empty() ||
      !ReadIntParam(params["offset"], requested_offset) ||
      requested_offset < 0) {
    responder->SendError(
        CDPErrorCode::InvalidParams,
        "Expected a recordingId and a nonnegative byte offset");
    return;
  }
  const auto capture = coverage->GetResult(params["recordingId"].asString());
  if (!capture) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Coverage capture is unavailable");
    return;
  }
  const auto offset = static_cast<size_t>(requested_offset);
  if (offset > capture->json.size()) {
    responder->SendError(CDPErrorCode::InvalidParams,
                         "Offset exceeds coverage capture size");
    return;
  }
  constexpr size_t kChunkSize = 1024 * 1024;
  const auto remaining = capture->json.size() - offset;
  const auto count = std::min(remaining, kChunkSize);
  std::string data(lynx_modp_b64_encode_len(count), '\0');
  data.resize(
      lynx_modp_b64_encode(data.data(), capture->json.data() + offset, count));
  Json::Value result(Json::objectValue);
  result["data"] = std::move(data);
  result["eof"] = count == remaining;
  responder->SendSuccess(std::move(result));
}
}  // namespace

void InspectorBtsCoverageAgent::CallMethod(
    const std::shared_ptr<CDPResponder>& responder,
    const Json::Value& message) {
  const auto method = message["method"].asString();
  CoverageHandler handler;
  if (method == "BtsCoverage.start") {
    handler = StartCoverage;
  } else if (method == "BtsCoverage.getStatus") {
    handler = GetCoverageStatus;
  } else if (method == "BtsCoverage.end") {
    handler = EndCoverage;
  } else if (method == "BtsCoverage.read") {
    handler = ReadCoverage;
  } else {
    responder->SendError(CDPErrorCode::MethodNotFound,
                         "'" + method + "' wasn't found");
    return;
  }
  const auto& params = message["params"];
  if (!params.isNull() && !params.isObject()) {
    responder->SendError(CDPErrorCode::InvalidParams, "Expected an object");
    return;
  }
  auto runner = LynxDevToolMediatorBase::GetDevToolsThread().GetTaskRunner();
  if (!runner) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Cannot find default task runner");
    return;
  }
  fml::TaskRunner::RunNowOrPostTask(runner, [handler, responder, params,
                                             runner] {
    auto* coverage = JSDebugHelper::GetInstance()->GetBtsCoverage();
    if (!coverage && handler != GetCoverageStatus) {
      responder->SendError(CDPErrorCode::ServerError,
                           "BTS coverage requires a compatible QuickJS bridge");
      return;
    }
    handler(coverage, responder, params, runner);
  });
}

}  // namespace lynx::devtool
