// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/resource/lynx_resource_loader_embedder_host_script.h"

#include <string>
#include <utility>
#include <vector>

#include "base/include/byte_utils.h"
#include "base/include/value/base_string.h"
#include "base/include/value/byte_array.h"
#include "base/include/value/table.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/shell/host_script/runtime/host_script_constants.h"
#include "core/shell/host_script/runtime/interceptor.h"

namespace lynx {
namespace embedder {
namespace {

const char* HostScriptResourceType(const pub::LynxResourceRequest& request) {
  if (request.type == pub::LynxResourceType::kExternalJs) {
    return "externalJs";
  }
  if (request.type == pub::LynxResourceType::kFrame) {
    return "frame";
  }
  if (request.type == pub::LynxResourceType::kLazyBundle) {
    return request.is_frame ? "frame" : "lazyBundle";
  }
  return nullptr;
}

}  // namespace

bool TryInterceptEmbedderHostScriptResource(
    std::weak_ptr<pub::LynxResourceLoader> weak_loader,
    base::LynxEntityId view_id, const pub::LynxResourceRequest& request,
    EmbedderResourceFallbackFn fallback,
    base::MoveOnlyClosure<void, pub::LynxResourceResponse&>& callback) {
  const char* hsr_type = HostScriptResourceType(request);
  if (!hsr_type || request.url.empty() ||
      !shell::Interceptor::HasResourceFetchHandler(view_id)) {
    return false;
  }
  auto ui_runner = base::UIThread::GetRunner();
  if (!ui_runner) {
    return false;
  }

  const bool run_inline = request.request_in_current_thread &&
                          ui_runner->RunsTasksOnCurrentThread();
  auto dispatch_on_ui = [weak_loader = std::move(weak_loader), view_id, request,
                         resource_type = std::string(hsr_type), run_inline,
                         fallback = std::move(fallback),
                         callback = std::move(callback)]() mutable {
    auto decision = shell::Interceptor::DispatchResourceFetch(
        view_id, request.url, std::move(resource_type));
    const auto kBytes = BASE_STATIC_STRING(shell::kHostScriptKeyBytes);
    const auto kUrl = BASE_STATIC_STRING(shell::kHostScriptKeyUrl);
    bool has_mock = false;
    std::vector<uint8_t> mock_bytes;
    if (decision.mock.IsTable()) {
      auto bytes_val = decision.mock.GetProperty(kBytes);
      if (bytes_val.IsByteArray() && bytes_val.ByteArray()) {
        has_mock = true;
        auto arr = bytes_val.ByteArray();
        if (arr->GetLength() > 0) {
          mock_bytes = base::CopyByteArray(arr->GetPtr(), arr->GetLength());
        }
      } else {
        shell::Interceptor::ReportCoverageGap(
            shell::InterceptKind::kResourceFetch,
            "Mock payload is missing bytes");
      }
    }
    pub::LynxResourceRequest next_request = request;
    if (!has_mock && decision.patch.IsTable()) {
      if (auto url_patch = decision.patch.GetProperty(kUrl);
          url_patch.IsString()) {
        next_request.url = url_patch.StdString();
      }
    }
    auto resume = [weak_loader = std::move(weak_loader), has_mock,
                   mock_bytes = std::move(mock_bytes),
                   next_request = std::move(next_request),
                   fallback = std::move(fallback),
                   callback = std::move(callback)]() mutable {
      if (has_mock) {
        pub::LynxResourceResponse response;
        response.data = std::move(mock_bytes);
        callback(response);
        return;
      }
      if (!weak_loader.lock()) {
        pub::LynxResourceResponse response{
            .err_code = -1, .err_msg = "Resource loader destroyed"};
        callback(response);
        return;
      }
      fallback(next_request, std::move(callback));
    };
    if (run_inline) {
      resume();
      return;
    }
    base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
        std::move(resume), base::ConcurrentTaskType::NORMAL_PRIORITY);
  };

  if (ui_runner->RunsTasksOnCurrentThread()) {
    dispatch_on_ui();
  } else {
    ui_runner->PostTask(std::move(dispatch_on_ui));
  }
  return true;
}

}  // namespace embedder
}  // namespace lynx
