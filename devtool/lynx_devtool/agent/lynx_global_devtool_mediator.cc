// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/agent/lynx_global_devtool_mediator.h"

#include <algorithm>
#include <atomic>
#include <utility>
#include <vector>

#include "base/include/application_directory.h"
#include "base/include/file_utils.h"
#include "base/trace/native/trace_event.h"
#include "core/runtime/js/runtime_constant.h"
#include "core/runtime/profile/runtime_profiler_manager.h"
#include "core/services/performance/memory_monitor/global_memory_monitor.h"
#include "core/services/recorder/recorder_controller.h"
#include "core/services/recorder/recorder_types.h"
#include "core/services/replay/replay_controller.h"
#include "devtool/base_devtool/native/public/abstract_devtool.h"
#include "devtool/base_devtool/native/public/cdp_param_utils.h"
#include "devtool/lynx_devtool/agent/global_devtool_platform_facade.h"
#include "devtool/lynx_devtool/base/file_stream.h"
#include "devtool/lynx_devtool/tracing/devtool_trace_event_def.h"
#include "third_party/modp_b64/modp_b64.h"

namespace lynx {
namespace devtool {

namespace {

constexpr char kMemoryUsageTimeoutMs[] = "timeoutMs";
constexpr int64_t kMaxMemoryUsageTimeoutMs = 5 * 60 * 1000;

using HeapMonitor = tasm::performance::GlobalMemoryMonitor;

constexpr char kHeapPending[] = "pending";

// The DevTool runner owns the file and reader. Completion publishes the
// description written on the VM thread and a static error (null on success).
struct HeapSpool {
  const Json::Value process =
      std::to_string(fml::TimePoint::Now().ToEpochDelta().ToNanoseconds());
  Json::Value key;
  std::string path;
  std::atomic<const char*> status{nullptr};
  std::string description;
  int32_t instance = -1;
  int64_t requested_at_ms = 0;
  int handle = -1;
};

HeapSpool& Spool() {
  static base::NoDestructor<HeapSpool> spool;
  return *spool;
}

bool ParseRecordingArtifactFormat(
    const Json::Value& message,
    lynx::tasm::recorder::ArtifactFormat& artifact_format,
    std::string& error_message) {
  artifact_format = lynx::tasm::recorder::ArtifactFormat::kJson;
  const Json::Value& params = message["params"];
  if (params.isNull()) {
    return true;
  }
  if (!params.isObject()) {
    error_message = "Invalid params: expected object";
    return false;
  }
  if (!params.isMember("format")) {
    return true;
  }
  const Json::Value& format = params["format"];
  if (!format.isString()) {
    error_message = "Invalid format: expected string";
    return false;
  }
  const std::string value = format.asString();
  if (value == "json") {
    return true;
  }
  if (value == "both") {
    artifact_format = lynx::tasm::recorder::ArtifactFormat::kBoth;
    return true;
  }
  if (value == "fixture") {
    artifact_format = lynx::tasm::recorder::ArtifactFormat::kFixture;
    return true;
  }
  error_message = "Invalid format: expected json, both, or fixture";
  return false;
}

bool ParseMemoryUsageTimeoutMs(const Json::Value& params, int64_t& timeout_ms,
                               std::string& error_message) {
  timeout_ms = 0;
  // Memory.getAllMemoryUsage accepts optional params. When timeoutMs is absent
  // we pass 0 down to the platform bridge, letting the platform choose its
  // default wait policy.
  if (params.isNull()) {
    return true;
  }
  if (!params.isObject()) {
    error_message = "Invalid params: expected object";
    return false;
  }
  if (!params.isMember(kMemoryUsageTimeoutMs)) {
    return true;
  }
  const Json::Value& timeout_value = params[kMemoryUsageTimeoutMs];
  if (!timeout_value.isIntegral()) {
    error_message = "Invalid timeoutMs: expected integer milliseconds";
    return false;
  }
  if (!timeout_value.isInt64()) {
    error_message = "Invalid timeoutMs: expected value <= 300000";
    return false;
  }
  timeout_ms = timeout_value.asInt64();
  if (timeout_ms < 0) {
    error_message =
        "Invalid timeoutMs: expected non-negative integer milliseconds";
    return false;
  }
  if (timeout_ms == 0) {
    timeout_ms = 0;
    return true;
  }
  if (timeout_ms > kMaxMemoryUsageTimeoutMs) {
    error_message = "Invalid timeoutMs: expected value <= 300000";
    return false;
  }
  return true;
}

}  // namespace

LynxGlobalDevToolMediator::LynxGlobalDevToolMediator()
    : tracing_session_id_(-1) {
  ui_task_runner_ = base::UIThread::GetRunner();
}

LynxGlobalDevToolMediator& LynxGlobalDevToolMediator::GetInstance() {
  static lynx::base::NoDestructor<LynxGlobalDevToolMediator> instance;
  return *instance;
}

void LynxGlobalDevToolMediator::SendCDPEvent(const Json::Value& event) const {
  auto sender = AbstractDevTool::GetGlobalSender();
  if (sender) {
    sender->SendMessage("CDP", event);
  }
}

bool LynxGlobalDevToolMediator::IsRecorderEnabled() const {
  return lynx::tasm::recorder::RecorderController::Enable();
}

void LynxGlobalDevToolMediator::RecordingStart(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  LOGI("start recording");
  int64_t id = message["id"].asInt64();
  lynx::tasm::recorder::ArtifactFormat artifact_format;
  std::string error_message;
  if (!ParseRecordingArtifactFormat(message, artifact_format, error_message)) {
    sender->SendErrorResponse(id, error_message);
    return;
  }
  // json keeps its historical best-effort behavior, but an explicit request
  // for fixture output on a build without the recorder must fail loudly
  // instead of being silently downgraded to json (or dropped entirely).
  if (artifact_format != lynx::tasm::recorder::ArtifactFormat::kJson &&
      !IsRecorderEnabled()) {
    sender->SendErrorResponse(
        id, "Fixture artifact is not supported by this Lynx build");
    return;
  }
  if (ui_task_runner_) {
    RunOnTaskRunner(ui_task_runner_, [artifact_format] {
      lynx::tasm::recorder::RecorderController::StartRecord(artifact_format);
    });
  } else {
    sender->SendErrorResponse(id, "Cannot find ui task runner");
    return;
  }

  Json::Value res;
  res["result"] = Json::Value(Json::ValueType::objectValue);
  res["id"] = id;
  sender->SendMessage("CDP", res);
}

const char* LynxGlobalDevToolMediator::RecordFormatFromFiles(
    const std::vector<std::string>& files) {
  bool has_json = false;
  bool has_fixture = false;
  for (const auto& file : files) {
    has_json |=
        file.size() >= 5 && file.compare(file.size() - 5, 5, ".json") == 0;
    has_fixture |=
        file.size() >= 4 && file.compare(file.size() - 4, 4, ".zip") == 0;
  }
  if (has_fixture) {
    return has_json ? "both" : "fixture";
  }
  return "json";
}

void LynxGlobalDevToolMediator::RecordingEnd(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  LOGI("End recording");
  if (ui_task_runner_) {
    RunOnTaskRunner(ui_task_runner_, [sender, message] {
      lynx::base::MoveOnlyClosure<void, std::vector<std::string>&,
                                  std::vector<int64_t>&>
          send_complete([sender](std::vector<std::string>& files,
                                 std::vector<int64_t>& sessions) {
            Json::Value msg;
            msg["method"] = "Recording.recordingComplete";
            Json::Value handlers, filenames, session_ids;
            for (auto i : sessions) {
              session_ids.append(i);
            }
            for (auto item : files) {
              int stream_handle = FileStream::Open(item);
              handlers.append(std::to_string(stream_handle));
              filenames.append(item);
            }
            msg["params"]["stream"] = handlers;
            msg["params"]["filenames"] = filenames;
            msg["params"]["sessionIDs"] = session_ids;
            msg["params"]["recordFormat"] = RecordFormatFromFiles(files);
            sender->SendMessage("CDP", msg);
          });
      lynx::tasm::recorder::RecorderController::EndRecord(
          std::move(send_complete));
      sender->SendOKResponse(message["id"].asInt64());
    });
  }
}

void LynxGlobalDevToolMediator::ReplayStart(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  LOGI("start replay test");
  int64_t id = message["id"].asInt64();
  if (ui_task_runner_) {
    RunOnTaskRunner(ui_task_runner_,
                    [] { lynx::tasm::replay::ReplayController::StartTest(); });
  } else {
    sender->SendErrorResponse(id, "Cannot find ui task runner");
    return;
  }

  Json::Value res;
  res["result"] = Json::Value(Json::ValueType::objectValue);
  res["id"] = id;
  sender->SendMessage("CDP", res);
}

void LynxGlobalDevToolMediator::SendReplayEndEvent(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    int stream_handle) {
  LOGI("send replay end");
  Json::Value content(Json::ValueType::objectValue);
  content["method"] = "Replay.end";
  content["params"]["stream"] = std::to_string(stream_handle);
  sender->SendMessage("CDP", content);
}

void LynxGlobalDevToolMediator::ReplayEnd(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const Json::Value& message) {
  if (default_task_runner_) {
    RunOnTaskRunner(default_task_runner_, [this, sender, message] {
      int64_t id = message["id"].asInt64();
      if (!lynx::tasm::replay::ReplayController::Enable()) {
        sender->SendErrorResponse(id, "Replay doesn't enable");
        return;
      }
      // The dump path is chosen by native replay code. Request params are
      // ignored so that clients cannot open arbitrary files.
      if (!message["params"].isNull()) {
        LOGW("Replay.end params are ignored; the latest replay dump is used");
      }
      if (last_replay_dump_path_.empty()) {
        sender->SendErrorResponse(id, "Replay dump file is not available");
        return;
      }
      int stream_handle = FileStream::Open(last_replay_dump_path_);
      if (stream_handle == -1) {
        sender->SendErrorResponse(id, "Replay dump file doesn't exist");
        return;
      }
      SendReplayEndEvent(sender, stream_handle);
    });
  }
}

void LynxGlobalDevToolMediator::EndReplayTest(
    const std::shared_ptr<lynx::devtool::MessageSender>& sender,
    const std::string& file_path) {
  if (default_task_runner_) {
    RunOnTaskRunner(default_task_runner_, [this, sender, file_path] {
      last_replay_dump_path_ = file_path;
      int stream_handle = FileStream::Open(file_path);
      if (stream_handle == -1) {
        LOGE("Failed to open replay dump file");
        return;
      }
      SendReplayEndEvent(sender, stream_handle);
    });
  }
}

void LynxGlobalDevToolMediator::IORead(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  int handle = 0;
  if (!ReadIntStringParam(params["handle"], handle) || handle < 0) {
    responder->SendError(CDPErrorCode::InvalidParams, "Invalid stream handle");
    return;
  }
  int size = 0;
  if (params.isMember("size") && !ReadIntParam(params["size"], size)) {
    responder->SendError(CDPErrorCode::InvalidParams,
                         "Invalid size: expected integer");
    return;
  }
  if (size <= 0) {
    // Nothing to read: report an empty base64-encoded end-of-file chunk. The
    // empty string is the base64 representation of zero bytes.
    Json::Value result;
    result["base64Encoded"] = true;
    result["data"] = "";
    result["eof"] = true;
    responder->SendSuccess(std::move(result));
    return;
  }
  RunOnDefaultTaskRunnerOrSendError(responder, [handle, size, responder] {
    std::unique_ptr<char[]> buff = std::make_unique<char[]>(size);
    int total_read = FileStream::Read(handle, buff.get(), size);
    Json::Value result;
    result["base64Encoded"] = true;
    if (total_read > 0) {
      int encode_length = lynx_modp_b64_encode_len(total_read);
      std::unique_ptr<char[]> encode_buff =
          std::make_unique<char[]>(encode_length);
      lynx_modp_b64_encode(encode_buff.get(), buff.get(), total_read);
      result["data"] = std::string(encode_buff.get(), encode_length - 1);
      result["eof"] = total_read != size;
    } else {
      result["data"] = "";
      result["eof"] = true;
    }
    responder->SendSuccess(std::move(result));
  });
}

void LynxGlobalDevToolMediator::IOClose(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  int handle = 0;
  if (!ReadIntStringParam(params["handle"], handle) || handle < 0) {
    responder->SendError(CDPErrorCode::InvalidParams, "Invalid stream handle");
    return;
  }
  RunOnDefaultTaskRunnerOrSendError(responder, [handle, responder] {
    FileStream::Close(handle);
    responder->SendSuccess();
  });
}

void LynxGlobalDevToolMediator::RunOnDefaultTaskRunnerOrSendError(
    const std::shared_ptr<CDPResponder>& responder,
    lynx::base::closure&& task) {
  if (!default_task_runner_) {
    responder->SendError(CDPErrorCode::ServerError,
                         "Cannot find default task runner");
    return;
  }
  RunOnTaskRunner(default_task_runner_, std::move(task));
}

void LynxGlobalDevToolMediator::MemoryGetAllMemoryUsage(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  RunOnDefaultTaskRunnerOrSendError(responder, [this, responder, params]() {
    int64_t timeout_ms = 0;
    std::string error_message;
    if (!ParseMemoryUsageTimeoutMs(params, timeout_ms, error_message)) {
      responder->SendError(CDPErrorCode::InvalidParams, error_message);
      return;
    }

    auto task_runner = default_task_runner_;
    GlobalDevToolPlatformFacade::GetInstance().GetAllMemoryUsage(
        timeout_ms, [responder, task_runner](const std::string& result_json,
                                             const std::string& error_message) {
          // Platform bridges may finish on their own worker thread. Marshal the
          // CDP response back through the mediator task runner so response
          // ordering stays consistent with the other global DevTool commands.
          auto send_response = [responder, result_json, error_message]() {
            if (!error_message.empty()) {
              responder->SendError(CDPErrorCode::ServerError, error_message);
              return;
            }

            Json::Value result(Json::ValueType::objectValue);
            Json::Reader reader;
            // The CDP response shape is owned by the responder. Platforms only
            // return the "result" object as JSON so native bridges do not need
            // to construct protocol envelopes or know the request id.
            if (!reader.parse(result_json, result, false) ||
                !result.isObject()) {
              responder->SendError(CDPErrorCode::InternalError,
                                   "Invalid memory usage result JSON");
              return;
            }

            responder->SendSuccess(std::move(result));
          };
          if (task_runner) {
            lynx::fml::TaskRunner::RunNowOrPostTask(task_runner,
                                                    std::move(send_response));
          } else {
            send_response();
          }
        });
  });
}

void LynxGlobalDevToolMediator::HeapSnapshot(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  RunOnDefaultTaskRunnerOrSendError(responder, [this, responder, params] {
    if (params.isNull() || (params.isObject() && params.empty())) {
      // The monitor visits all pages on its reporter thread in one task.
      HeapMonitor::GetInstance().GetHeapSnapshotTargets(
          [runner = default_task_runner_, responder,
           pages = Json::Value(Json::arrayValue),
           ids = std::vector<const void*>{}](
              const HeapMonitor::HeapTarget* target) mutable {
            // Inventory-local VM identities: never expose addresses or assume
            // that two VMs with the same group name are the same generation.
            if (target) {
              const auto& t = *target;
              auto& p = pages[pages.size()];
              p["instanceId"] = t.id;
              if (t.vm) {
                auto it = std::find(ids.begin(), ids.end(), t.vm);
                p["vm"] = static_cast<int>(it - ids.begin());
                if (it == ids.end()) ids.push_back(t.vm);
              }
              p["groupId"] = t.group;
              p["engine"] = t.engine;
              p["url"] = t.url;
              p["pageId"] = t.page_key;
              p["slot"] = t.slot;
              p["slotTracked"] = t.can_capture_residual;
              p["exitedAtMs"] = Json::Int64(t.exited_at_ms);
              p["postExitBindings"] = t.bindings_after_exit;
              p["lastFullGcAtMs"] = Json::Int64(t.full_gc_at_ms);
              p["lastFullGcBytes"] = Json::Int64(t.full_gc_bytes);
              for (const auto& kv : t.resources)
                p["resources"][kv.first] = kv.second;
              return;
            }
            runner->PostTask([responder, pages = std::move(pages)]() mutable {
              Json::Value result(Json::objectValue);
              result["process"] = Spool().process;
              result["pages"] = std::move(pages);
              responder->SendSuccess(std::move(result));
            });
          });
      return;
    }
    auto code = CDPErrorCode::InvalidParams;
    const char* error = "";
    do {
      auto& s = Spool();
      if (!params.isObject() || params["process"] != s.process) break;
      const auto& key = params["captureId"];
      const bool current = s.instance >= 0 && key == s.key;
      if (params.isMember("instanceId")) {
        int id;
        if (!ReadIntParam(params["instanceId"], id) || id < 0) break;
        if (current) {
          if (s.instance != id) break;
        } else {
          // Only a new capture can install a key. Polls just match it.
          const char *begin, *end;
          if (!key.getString(&begin, &end) || begin == end || end - begin > 64)
            break;
          code = CDPErrorCode::ServerError;
          if (s.status.load(std::memory_order_acquire) == kHeapPending) break;
          auto dir = base::GetApplicationDataSubDirectory("devtool-heap");
          if (dir.empty()) break;
          FileStream::Close(s.handle);
          s.handle = -1;
          s.path = std::move(dir) + "/latest.heapsnapshot";
          base::RemoveFile(s.path);
          s.key = key;
          s.instance = id;
          s.requested_at_ms =
              fml::TimePoint::Now().ToEpochDelta().ToMilliseconds();
          s.status.store(kHeapPending, std::memory_order_relaxed);
          HeapMonitor::GetInstance().TakeBtsResidualHeapSnapshot(
              s.path,
              [&s](const char* error) {
                s.status.store(error, std::memory_order_release);
              },
              id, &s.description);
        }
        responder->SendSuccess();  // A repeated start leaves the reader alone.
        return;
      }

      if (!current) break;  // A read cannot start another GC.
      code = CDPErrorCode::ServerError;
      const char* status = s.status.load(std::memory_order_acquire);
      int64_t size = 0;
      if (!status) {
        FileStream::Close(s.handle);
        s.handle = FileStream::Open(s.path);
        size = FileStream::Size(s.handle);
        if (size <= 0) break;
      } else if (status != kHeapPending) {
        // Preserve engine failures used by the CLI for whole-VM fallback.
        error = status;
        break;
      }
      Json::Value result(Json::objectValue);
      result["pending"] = size == 0;
      if (size > 0) {
        result["stream"] = std::to_string(s.handle);
        result["size"] = Json::Int64(size);
        result["requestedAtMs"] = Json::Int64(s.requested_at_ms);
        result["description"] = s.description;
      }
      responder->SendSuccess(std::move(result));
      return;
    } while (false);
    responder->SendError(code, error);
  });
}

void LynxGlobalDevToolMediator::SystemInfoGetInfo(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value&) {
  Json::Value result(Json::ValueType::objectValue);
  result["modelName"] =
      GlobalDevToolPlatformFacade::GetInstance().GetSystemModelName();
  // TODO: This platform detection is outdated. It only distinguishes Android
  // and treats every other build target as "iOS", but this code also builds on
  // other platforms (e.g. macOS via OS_OSX and Windows via OS_WIN), which are
  // all misreported as "iOS" here. The platform string should come from the
  // GlobalDevToolPlatformFacade instead of this two-way macro branch.
#if defined(OS_ANDROID)
  result["platform"] = "Android";
#else
  result["platform"] = "iOS";
#endif
  responder->SendSuccess(std::move(result));
}

void LynxGlobalDevToolMediator::TracingStart(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  RunOnDefaultTaskRunnerOrSendError(responder, [this, responder, params]() {
    if (!tracing_notification_callback_) {
      tracing_notification_callback_ =
          std::make_unique<base::NotificationCallback>(
              runtime::kVMSnapshotCaptured,
              [](const std::string& tag, intptr_t data) {
                Json::Value msg;
                msg["method"] = "VM.snapshotCaptured";
                LynxGlobalDevToolMediator::GetInstance().SendCDPEvent(msg);
              });
    }

    if (!lynx::tasm::LynxEnv::GetInstance().IsDebugModeEnabled()) {
      responder->SendError(CDPErrorCode::ServerError, "Tracing not enabled");
      return;
    }
    if (this->tracing_session_id_ > 0) {
      responder->SendError(CDPErrorCode::ServerError,
                           "Tracing already started");
      return;
    }
    LOGI("start tracing");

    auto config = std::make_shared<lynx::trace::TraceConfig>();
    if (params.isMember("traceConfig")) {
      const auto& trace_config = params["traceConfig"];
      const auto to_vector = [](const Json::Value& array,
                                std::vector<std::string>& result) {
        for (const auto& e : array) {
          result.push_back(e.asString());
        }
        return result;
      };
      to_vector(trace_config["includedCategories"],
                config->included_categories);
      to_vector(trace_config["excludedCategories"],
                config->excluded_categories);
      config->enable_systrace = trace_config["enableSystrace"].asBool();
      if (trace_config.isMember("bufferSize")) {
        config->buffer_size = trace_config["bufferSize"].asInt();
      }

      if (trace_config.isMember("recordMod")) {
        const auto& record_mod = trace_config["recordMod"];
        if (record_mod == "recordContinuously") {
          config->record_mode = lynx::trace::TraceConfig::RECORD_CONTINUOUSLY;
        }
      }
      if (trace_config.isMember("enableCompress")) {
        config->enable_compress = trace_config["enableCompress"].asBool();
      }
      if (trace_config.isMember("enableMemoryTrace")) {
        config->enable_memory_trace =
            trace_config["enableMemoryTrace"].asBool();
        if (config->enable_memory_trace) {
          // When memory data tracing is enabled, use continuous file writing
          // mode to reduce the impact on physical memory.
          config->record_mode = trace::TraceConfig::RECORD_CONTINUOUSLY;
          config->file_write_period_ms =
              trace::TraceConfig::kMemoryTraceFileWritePeriodMs;
        }
      }

      config->js_profile_interval =
          trace_config.isMember("JSProfileInterval")
              ? trace_config["JSProfileInterval"].asInt()
              : -1;
      if (config->js_profile_interval > 0) {
        // JSProfileType has 3 options:
        // 1. disable: don't allow js profile
        // 2. quickjs: if JSProfileInterval is greater than 0, allow quickjs
        // and lepusng profile
        // 3. v8: if JSProfileInterval is greater than 0, allow v8 profile
        auto js_profile_type = trace_config.isMember("JSProfileType")
                                   ? trace_config["JSProfileType"].asString()
                                   : "quickjs";
        if (js_profile_type == "quickjs") {
          config->js_profile_type = trace::RuntimeProfilerType::quickjs;
        } else if (js_profile_type == "v8") {
          config->js_profile_type = trace::RuntimeProfilerType::v8;
        }
      }
    } else {
      config->excluded_categories = {"*"};
    }

    auto controller =
        GlobalDevToolPlatformFacade::GetInstance().GetTraceController();
    if (controller == nullptr) {
      responder->SendError(CDPErrorCode::ServerError,
                           "Failed to get trace controller");
      return;
    }
    if (config->enable_memory_trace) {
      controller->AddTracePlugin(
          GlobalDevToolPlatformFacade::GetInstance().GetMemoryTracePlugin());
    }
    controller->AddTracePlugin(
        GlobalDevToolPlatformFacade::GetInstance().GetFPSTracePlugin());
    controller->AddTracePlugin(
        GlobalDevToolPlatformFacade::GetInstance().GetInstanceTracePlugin());

    if (config->js_profile_interval > 0) {
      controller->AddTracePlugin(
          lynx::runtime::profile::GetRuntimeProfilerManager());
    }
    if (std::find(config->included_categories.begin(),
                  config->included_categories.end(),
                  LYNX_TRACE_CATEGORY_SCREENSHOTS) !=
        config->included_categories.end()) {
      controller->AddTracePlugin(
          GlobalDevToolPlatformFacade::GetInstance().GetFrameViewTracePlugin());
    }
    this->tracing_session_id_ = controller->StartTracing(config);
    if (this->tracing_session_id_ > 0) {
      controller->AddCompleteCallback(this->tracing_session_id_, [config]() {
        Json::Value msg;
        msg["method"] = "Tracing.tracingComplete";
        int stream_handle = FileStream::Open(config->file_path);
        msg["params"]["dataLossOccurred"] = (stream_handle <= 0);
        msg["params"]["stream"] = std::to_string(stream_handle);
        msg["params"]["traceFormat"] = "proto";
        msg["params"]["streamCompression"] = "none";
        LynxGlobalDevToolMediator::GetInstance().SendCDPEvent(msg);
      });
      TRACE_EVENT_INSTANT(
          "vitals", LYNX_ENGINE_VERSION, "version",
          GlobalDevToolPlatformFacade::GetInstance().GetLynxVersion());
      responder->SendSuccess();
    } else {
      responder->SendError(CDPErrorCode::ServerError,
                           "Failed to start tracing");
    }
  });
}

void LynxGlobalDevToolMediator::TracingEnd(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value&) {
  RunOnDefaultTaskRunnerOrSendError(responder, [this, responder]() {
    LOGI("End tracing");
    if (this->tracing_session_id_ <= 0) {
      responder->SendError(CDPErrorCode::ServerError, "Tracing is not started");
      return;
    }

    auto controller =
        GlobalDevToolPlatformFacade::GetInstance().GetTraceController();
    if (controller == nullptr) {
      responder->SendError(CDPErrorCode::ServerError,
                           "Failed to get trace controller");
      return;
    }
    controller->StopTracing(this->tracing_session_id_);
    //  controller->RemoveCompleteCallbacks(this->tracing_session_id_);
    this->tracing_session_id_ = -1;

    responder->SendSuccess();
  });
}

void LynxGlobalDevToolMediator::SetStartupTracingConfig(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  RunOnDefaultTaskRunnerOrSendError(responder, [responder, params]() {
    auto controller =
        GlobalDevToolPlatformFacade::GetInstance().GetTraceController();
    if (controller == nullptr) {
      responder->SendError(CDPErrorCode::ServerError,
                           "Failed to get trace controller");
      return;
    }
    if (!params.isObject() || !params["config"].isString()) {
      responder->SendError(CDPErrorCode::InvalidParams,
                           "Invalid config: expected string");
      return;
    }
    controller->SetStartupTracingConfig(params["config"].asString());
    responder->SendSuccess();
  });
}

void LynxGlobalDevToolMediator::GetStartupTracingConfig(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value&) {
  RunOnDefaultTaskRunnerOrSendError(responder, [responder]() {
    auto controller =
        GlobalDevToolPlatformFacade::GetInstance().GetTraceController();
    if (controller == nullptr) {
      responder->SendError(CDPErrorCode::ServerError,
                           "Failed to get trace controller");
      return;
    }
    Json::Value result(Json::ValueType::objectValue);
    result["config"] = controller->GetStartupTracingConfig();
    responder->SendSuccess(std::move(result));
  });
}

void LynxGlobalDevToolMediator::GetStartupTracingFile(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value&) {
  RunOnDefaultTaskRunnerOrSendError(responder, [responder]() {
    auto controller =
        GlobalDevToolPlatformFacade::GetInstance().GetTraceController();
    if (controller == nullptr) {
      responder->SendError(CDPErrorCode::ServerError,
                           "Failed to get trace controller");
      return;
    }

    const std::string file_path = controller->GetStartupTracingFilePath();
    if (file_path != "") {
      responder->SendSuccess();
      Json::Value msg;
      msg["method"] = "Tracing.tracingComplete";
      int stream_handle = FileStream::Open(file_path);
      msg["params"]["dataLossOccurred"] = (stream_handle <= 0);
      msg["params"]["stream"] = std::to_string(stream_handle);
      msg["params"]["isStartupTracing"] = true;
      LynxGlobalDevToolMediator::GetInstance().SendCDPEvent(msg);
    } else {
      bool isTracingStarted = controller->IsTracingStarted();
      if (isTracingStarted) {
        responder->SendError(CDPErrorCode::ServerError,
                             "Startup Tracing is running");
      } else {
        responder->SendError(CDPErrorCode::ServerError,
                             "Failed to get startup tracing file");
      }
    }
  });
}

void LynxGlobalDevToolMediator::TakeVMSnapshotByUrl(
    const std::shared_ptr<CDPResponder>& responder, const Json::Value& params) {
  RunOnDefaultTaskRunnerOrSendError(responder, [this, responder, params]() {
    if (this->tracing_session_id_ > 0) {
      if (params.isObject() && params["url"].isString() &&
          params["type"].isString()) {
        const auto url = params["url"].asString();
        const auto type = params["type"].asString();
        intptr_t payload[2] = {reinterpret_cast<intptr_t>(url.c_str()),
                               reinterpret_cast<intptr_t>(type.c_str())};
        base::NotificationCallback::Notify(runtime::kTakeVMSnapshotByUrl,
                                           reinterpret_cast<intptr_t>(payload));
        responder->SendSuccess();
        return;
      }
      responder->SendError(CDPErrorCode::InvalidParams,
                           "Invalid url or type: expected strings");
    } else {
      responder->SendError(CDPErrorCode::ServerError, "Tracing is not started");
    }
  });
}

}  // namespace devtool
}  // namespace lynx
