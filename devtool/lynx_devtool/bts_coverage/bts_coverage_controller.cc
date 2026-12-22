// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/bts_coverage/bts_coverage_controller.h"

#include <algorithm>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

#include "base/include/fml/message_loop.h"
#include "base/include/no_destructor.h"
#include "base/include/timer/time_utils.h"
#include "core/runtime/js/jsi/jsi.h"
#include "core/shell/lynx_entity_id_generator.h"
#include "third_party/rapidjson/document.h"
#include "third_party/rapidjson/writer.h"

#if ENABLE_INSPECTOR
namespace lynx::devtool {
namespace {

using runtime::js::QuickjsBtsCoverageCallbacks;
using runtime::js::QuickjsBtsCoverageScript;
using runtime::js::Runtime;

int32_t RecordScript(Runtime& runtime, const QuickjsBtsCoverageScript& script,
                     QuickjsBtsCoverageCallbacks::Dump dump) {
  std::weak_ptr<runtime::js::JSIContext> context = runtime.getSharedContext();
  return BtsCoverageController::GetInstance().RecordScript(
      reinterpret_cast<uintptr_t>(&runtime), runtime.getRuntimeId(),
      runtime.GetPageUrl(), script,
      [context, dump](int32_t id, size_t limit) {
        auto owner = context.lock();
        return owner ? dump(*owner, id, limit) : std::string();
      },
      // Snapshot and destruction run on the owning JS thread. Destruction
      // removes the record before the runtime is released.
      [&runtime] { return runtime.GetPageUrl(); });
}

void FinishRuntime(const Runtime& runtime) {
  BtsCoverageController::GetInstance().RuntimeDestroyed(
      reinterpret_cast<uintptr_t>(&runtime));
}

constexpr QuickjsBtsCoverageCallbacks kRecordingCallbacks{RecordScript,
                                                          FinishRuntime};
constexpr QuickjsBtsCoverageCallbacks kStoppingCallbacks{nullptr,
                                                         FinishRuntime};

constexpr size_t kCaptureByteLimit = 128 * 1024 * 1024;
constexpr size_t kSourceByteLimit = 8 * 1024 * 1024;
constexpr size_t kRuntimeLimit = 256;
constexpr size_t kScriptLimit = 4096;
constexpr size_t kDiagnosticLimit = 16;
constexpr char kDumpUnavailable[] = "coverage_dump_unavailable_or_invalid";
constexpr char kCaptureLimitExceeded[] = "coverage_capture_limit_exceeded";
// The footer is bounded by a uint64 count and one fixed diagnostic.
constexpr size_t kCaptureFooterBudget =
    sizeof(
        R"(],"missingRuntimeCount":18446744073709551615,"dataLossOccurred":false,"diagnostics":["coverage_capture_limit_exceeded"]})") -
    1;

struct JsonOutput {
  using Ch = char;
  std::string data;

  void Put(char ch) { data.push_back(ch); }
  void Flush() {}
};

struct JsonSize {
  using Ch = char;
  size_t bytes = 0;

  void Put(char) { ++bytes; }
  void Flush() {}
};

std::string EncodeString(std::string_view value) {
  JsonOutput output;
  rapidjson::Writer<JsonOutput>(output).String(value.data(), value.size());
  return std::move(output.data);
}

struct Script {
  int32_t id;
  std::string url;
  std::string source;
  std::string coverage_json{};
  bool selected = false;

  template <typename Writer>
  void WriteSource(Writer& writer) const {
    writer.StartObject();
    writer.Key("scriptId");
    writer.String(std::to_string(id).c_str());
    writer.Key("url");
    writer.String(url.data(), url.size());
    writer.Key("source");
    writer.String(source.data(), source.size());
    writer.EndObject();
  }

  // Each array needs at most one comma before this entry.
  size_t ExportSize() const {
    JsonSize size;
    rapidjson::Writer<JsonSize> writer(size);
    WriteSource(writer);
    return size.bytes + 1 +
           (coverage_json.empty() ? 0 : coverage_json.size() + 1);
  }
};

void AppendGap(std::vector<std::string>& diagnostics, const char* reason) {
  if (diagnostics.size() < kDiagnosticLimit &&
      std::find(diagnostics.begin(), diagnostics.end(), reason) ==
          diagnostics.end()) {
    diagnostics.emplace_back(reason);
  }
}

struct RuntimeRecord {
  int32_t target_id;
  int64_t runtime_id;
  std::string page_url_json;
  fml::RefPtr<fml::TaskRunner> runner;
  BtsCoverageController::Dump dump;
  BtsCoverageController::PageUrl read_page_url;
  std::vector<Script> scripts{};
  std::vector<std::string> diagnostics{};
  size_t processed_scripts = 0;
  bool finished = false;

  void AddGap(const char* reason) { AppendGap(diagnostics, reason); }

  static std::string ReadScriptCoverage(const BtsCoverageController::Dump& dump,
                                        int32_t id, std::string_view source_url,
                                        size_t limit,
                                        std::vector<std::string>& diagnostics) {
    auto raw = dump(id, limit);
    if (raw.size() > limit) {
      AppendGap(diagnostics, kCaptureLimitExceeded);
      return {};
    }
    rapidjson::Document parsed;
    // cspell:ignore Insitu
    parsed.ParseInsitu(raw.data());
    if (parsed.HasParseError() || !parsed.IsObject() ||
        !parsed.HasMember("result") || !parsed["result"].IsArray()) {
      AppendGap(diagnostics, kDumpUnavailable);
      return {};
    }

    // A direct eval can add scripts with the same evaluation ID. Keep
    // functions only from entries that match the captured source URL.
    JsonOutput output;
    rapidjson::Writer<JsonOutput> writer(output);
    writer.StartObject();
    writer.Key("scriptId");
    writer.String(std::to_string(id).c_str());
    writer.Key("url");
    writer.String(source_url.data(), source_url.size());
    writer.Key("functions");
    writer.StartArray();
    bool matched = false;
    for (const auto& entry : parsed["result"].GetArray()) {
      if (!entry.IsObject() || !entry.HasMember("url") ||
          !entry["url"].IsString() || !entry.HasMember("functions") ||
          !entry["functions"].IsArray()) {
        AppendGap(diagnostics, kDumpUnavailable);
        continue;
      }
      const auto& url = entry["url"];
      if (std::string_view(url.GetString(), url.GetStringLength()) !=
          source_url) {
        AppendGap(diagnostics, "coverage_source_unavailable");
        continue;
      }
      matched = true;
      for (const auto& function : entry["functions"].GetArray()) {
        function.Accept(writer);
      }
    }
    writer.EndArray();
    writer.EndObject();
    if (!matched) {
      AppendGap(diagnostics, kDumpUnavailable);
      return {};
    }
    return std::move(output.data);
  }

  // Before script selection, this writes only the record metadata.
  template <typename Writer>
  void Write(Writer& writer) {
    writer.StartObject();
    writer.Key("targetId");
    writer.String(std::to_string(target_id).c_str());
    writer.Key("runtimeId");
    writer.String(std::to_string(runtime_id).c_str());
    writer.Key("pageUrl");
    writer.RawValue(page_url_json.data(), page_url_json.size(),
                    rapidjson::kStringType);
    writer.Key("coverage");
    writer.StartObject();
    writer.Key("result");
    writer.StartArray();
    for (auto& script : scripts) {
      if (script.selected && !script.coverage_json.empty()) {
        writer.RawValue(script.coverage_json.data(),
                        script.coverage_json.size(), rapidjson::kObjectType);
        std::string().swap(script.coverage_json);
      }
    }
    writer.EndArray();
    writer.EndObject();
    writer.Key("sources");
    writer.StartArray();
    for (auto& script : scripts) {
      if (script.selected) {
        script.WriteSource(writer);
        std::string().swap(script.source);
      }
    }
    writer.EndArray();
    writer.Key("diagnostics");
    writer.StartArray();
    for (const auto& diagnostic : diagnostics)
      writer.String(diagnostic.c_str());
    writer.EndArray();
    writer.EndObject();
  }
};

}  // namespace

struct BtsCoverageController::Session {
  explicit Session(uint64_t generation) : generation(generation) {}

  const uint64_t generation;
  int64_t started_at = base::CurrentSystemTimeMilliseconds();
  std::string id =
      std::to_string(started_at) + "-" + std::to_string(generation);
  // The key is the runtime's address, used only as an identity. Finish erases
  // it before release and queued snapshots also check the session generation.
  std::map<uintptr_t, RuntimeRecord> live;
  std::vector<RuntimeRecord> saved;
  size_t runtime_count = 0;
  size_t finished_count = 0;
  size_t script_count = 0;
  size_t staged_bytes = 0;
  bool data_loss = false;
  fml::RefPtr<fml::TaskRunner> runner;
  std::function<void(const Result&)> reply;
};

BtsCoverageController& BtsCoverageController::GetInstance() {
  static base::NoDestructor<BtsCoverageController> instance;
  return *instance;
}

bool BtsCoverageController::Start(std::string& recording_id,
                                  std::string& error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (session_) {
    error = "A coverage recording is already active or stopping";
    return false;
  }
  session_ = std::make_shared<Session>(++generation_);
  last_result_.reset();
  recording_id = session_->id;
  runtime::js::SetQuickjsBtsCoverageCallbacks(&kRecordingCallbacks);
  return true;
}

BtsCoverageController::Status BtsCoverageController::GetStatus() {
  std::lock_guard<std::mutex> lock(mutex_);
  Status status;
  if (session_) {
    status.recording = !session_->reply;
    status.stopping = !status.recording;
    status.recording_id = session_->id;
    status.runtime_count = session_->runtime_count;
  } else if (last_result_) {
    status.ended = true;
    status.recording_id = last_result_->recording_id;
  }
  return status;
}

int32_t BtsCoverageController::RecordScript(
    uintptr_t runtime, int64_t runtime_id, const std::string& page_url,
    const runtime::js::QuickjsBtsCoverageScript& script, Dump dump,
    PageUrl read_page_url) {
  std::lock_guard<std::mutex> lock(mutex_);
  // End sets the reply before scheduling snapshots. Reject even callers
  // that loaded the recording callbacks just before End.
  if (!session_ || session_->reply) return -1;
  auto& session = *session_;
  auto it = session.live.find(runtime);
  if (it == session.live.end()) {
    if (session.runtime_count == kRuntimeLimit ||
        page_url.size() > kSourceByteLimit) {
      session.data_loss = true;
      return -1;
    }
    auto encoded_url = EncodeString(page_url);
    if (encoded_url.size() > kCaptureByteLimit - session.staged_bytes) {
      session.data_loss = true;
      return -1;
    }
    session.staged_bytes += encoded_url.size();
    auto runner =
        fml::MessageLoop::EnsureInitializedForCurrentThread().GetTaskRunner();
    it = session.live
             .emplace(runtime,
                      RuntimeRecord{shell::GenerateLynxEntityId(), runtime_id,
                                    std::move(encoded_url), std::move(runner),
                                    std::move(dump), std::move(read_page_url)})
             .first;
    ++session.runtime_count;
  }

  auto& record = it->second;
  if (script.gap) {
    record.AddGap(script.gap);
    return -1;
  }
  const std::string_view url(script.url);
  if (script.size > kSourceByteLimit || url.size() > kSourceByteLimit ||
      session.script_count == kScriptLimit ||
      script.size + url.size() > kCaptureByteLimit - session.staged_bytes) {
    record.AddGap("source_capture_limit_exceeded");
    return -1;
  }
  const auto id = shell::GenerateLynxEntityId();
  session.staged_bytes += script.size + url.size();
  ++session.script_count;
  record.scripts.push_back(
      {id, std::string(url), {script.source, script.size}});
  return id;
}

void BtsCoverageController::RuntimeDestroyed(uintptr_t runtime) {
  Finish(runtime, 0);
}

void BtsCoverageController::Finish(uintptr_t runtime, uint64_t generation) {
  std::unique_lock<std::mutex> lock(mutex_);
  if (!session_ || (generation && session_->generation != generation)) return;
  generation = session_->generation;
  auto entry = session_->live.extract(runtime);
  if (entry.empty()) return;  // Destruction and end may reach the same target.
  const size_t record_index = session_->saved.size();
  auto& record = session_->saved.emplace_back(std::move(entry.mapped()));
  auto dump = std::move(record.dump);
  auto read_page_url = std::move(record.read_page_url);
  record.runner = nullptr;
  const size_t script_count = record.scripts.size();

  // The shared runtime script can run before the page URL is set.
  if (record.page_url_json == "\"\"" && read_page_url) {
    lock.unlock();
    const auto page_url = read_page_url();
    lock.lock();
    if (!session_ || session_->generation != generation) return;
    auto& saved = session_->saved[record_index];
    if (page_url.size() > kSourceByteLimit) {
      saved.AddGap("page_url_capture_limit_exceeded");
    } else if (!page_url.empty()) {
      auto encoded_url = EncodeString(page_url);
      const size_t extra = encoded_url.size() - saved.page_url_json.size();
      if (extra > kCaptureByteLimit - session_->staged_bytes) {
        saved.AddGap("page_url_capture_limit_exceeded");
      } else {
        session_->staged_bytes += extra;
        saved.page_url_json = std::move(encoded_url);
      }
    }
  }

  for (size_t i = 0; i < script_count; ++i) {
    const size_t budget = kCaptureByteLimit - session_->staged_bytes;
    auto& saved = session_->saved[record_index];
    if (budget == 0) {
      saved.AddGap(kCaptureLimitExceeded);
      break;
    }
    // PrimJS runs outside the lock so a timeout can finish the session.
    // Copy the script ID and URL, then recheck the generation after the read.
    const auto id = saved.scripts[i].id;
    const auto url = saved.scripts[i].url;
    lock.unlock();
    std::vector<std::string> diagnostics;
    auto coverage =
        RuntimeRecord::ReadScriptCoverage(dump, id, url, budget, diagnostics);
    lock.lock();
    if (!session_ || session_->generation != generation) return;

    // Publish each completed read before starting the next one. The timeout
    // can export these results while a later dump is still running.
    auto& updated = session_->saved[record_index];
    for (const auto& diagnostic : diagnostics) {
      updated.AddGap(diagnostic.c_str());
    }
    if (coverage.size() <= kCaptureByteLimit - session_->staged_bytes) {
      session_->staged_bytes += coverage.size();
      updated.scripts[i].coverage_json = std::move(coverage);
    } else {
      updated.AddGap(kCaptureLimitExceeded);
    }
    ++updated.processed_scripts;
  }

  auto& session = *session_;
  auto& finished = session.saved[record_index];
  finished.finished = true;
  session.data_loss |= !finished.diagnostics.empty();
  ++session.finished_count;

  if (session.reply && session.finished_count == session.runtime_count) {
    session.runner->PostTask(
        [this, generation] { Complete(generation, false); });
  }
}

bool BtsCoverageController::End(const std::string& recording_id,
                                int64_t timeout_ms,
                                fml::RefPtr<fml::TaskRunner> runner,
                                std::function<void(const Result&)> callback,
                                std::string& error) {
  std::unique_lock<std::mutex> lock(mutex_);
  if (!runner || !callback || timeout_ms < 1 || timeout_ms > 60000) {
    error =
        "Coverage end requires a callback and timeoutMs between 1 and 60000";
    return false;
  }
  if (!session_) {
    if (last_result_ && recording_id == last_result_->recording_id) {
      const auto result = last_result_;
      lock.unlock();
      callback(*result);
      return true;
    }
    error = "No coverage recording is active";
    return false;
  }
  auto& session = *session_;
  if (session.reply || (!recording_id.empty() && recording_id != session.id)) {
    error = session.reply
                ? "Coverage recording is already stopping"
                : "Coverage recordingId does not match the active recording";
    return false;
  }

  session.runner = runner;
  session.reply = std::move(callback);
  // Keep destruction snapshots enabled until the last runtime or timeout.
  runtime::js::SetQuickjsBtsCoverageCallbacks(&kStoppingCallbacks);
  const auto generation = session.generation;
  if (session.finished_count == session.runtime_count) {
    runner->PostTask([this, generation] { Complete(generation, false); });
    return true;
  }
  for (const auto& target : session.live) {
    target.second.runner->PostTask(
        [this, generation, key = target.first] { Finish(key, generation); });
  }
  runner->PostDelayedTask([this, generation] { Complete(generation, true); },
                          fml::TimeDelta::FromMilliseconds(timeout_ms));
  return true;
}

std::shared_ptr<const BtsCoverageController::Result>
BtsCoverageController::GetResult(const std::string& recording_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  return last_result_ && last_result_->recording_id == recording_id
             ? last_result_
             : nullptr;
}

void BtsCoverageController::Complete(uint64_t generation, bool timeout) {
  std::unique_lock<std::mutex> lock(mutex_);
  if (!session_ || session_->generation != generation) return;
  auto& session = *session_;
  auto missing = session.runtime_count - session.finished_count;
  if (missing && !timeout) return;
  session.live.clear();

  JsonOutput output;
  rapidjson::Writer<JsonOutput> writer(output);
  writer.StartObject();
  writer.Key("format");
  writer.String("lynx-bts-coverage");
  writer.Key("version");
  writer.Int(1);
  writer.Key("recordingId");
  writer.String(session.id.c_str());
  writer.Key("thread");
  writer.String("background");
  writer.Key("runtime");
  writer.String("quickjs");
  writer.Key("offsetUnit");
  writer.String("utf8-byte");
  writer.Key("timestampUnit");
  writer.String("millisecond");
  writer.Key("startedAt");
  writer.Int64(session.started_at);
  writer.Key("endedAt");
  writer.Int64(base::CurrentSystemTimeMilliseconds());
  writer.Key("records");
  writer.StartArray();
  size_t remaining =
      kCaptureByteLimit - output.data.size() - kCaptureFooterBudget;
  bool truncated = false;
  std::vector<RuntimeRecord*> records;
  for (auto& record : session.saved) {
    if (!record.finished) {
      record.scripts.resize(record.processed_scripts);
      if (record.scripts.empty()) continue;
      record.AddGap("coverage_snapshot_incomplete");
    }
    JsonSize metadata;
    rapidjson::Writer<JsonSize> record_writer(metadata);
    record.Write(record_writer);
    const size_t size = metadata.bytes + 1;
    if (size > remaining) {
      if (record.finished) ++missing;
      truncated = true;
      record.scripts.clear();
      continue;
    }
    remaining -= size;
    records.push_back(&record);
  }
  // Charge each source and its matching coverage together. Keep measured
  // scripts ahead of sources without coverage when the export is full.
  for (const bool measured : {true, false}) {
    for (auto* record : records) {
      for (auto& script : record->scripts) {
        if ((!script.coverage_json.empty()) != measured) continue;
        const auto size = script.ExportSize();
        if (size > remaining) {
          truncated = true;
          continue;
        }
        remaining -= size;
        script.selected = true;
      }
    }
  }
  // Release entries that did not fit before allocating the final JSON.
  for (auto* record : records) {
    auto& scripts = record->scripts;
    scripts.erase(
        std::remove_if(scripts.begin(), scripts.end(),
                       [](const Script& script) { return !script.selected; }),
        scripts.end());
  }
  output.data.reserve(kCaptureByteLimit - remaining);
  for (auto* record : records) {
    record->Write(writer);
    record->scripts.clear();
  }
  writer.EndArray();
  writer.Key("missingRuntimeCount");
  writer.Uint64(missing);
  const bool data_loss = session.data_loss || truncated || missing != 0;
  writer.Key("dataLossOccurred");
  writer.Bool(data_loss);
  if (truncated) {
    writer.Key("diagnostics");
    writer.StartArray();
    writer.String(kCaptureLimitExceeded);
    writer.EndArray();
  }
  writer.EndObject();

  auto reply = std::move(session.reply);
  auto recording_id = std::move(session.id);
  runtime::js::SetQuickjsBtsCoverageCallbacks(nullptr);
  session_.reset();
  auto result = std::make_shared<Result>(
      Result{std::move(recording_id), std::move(output.data), data_loss});
  last_result_ = result;
  lock.unlock();
  reply(*result);
}
}  // namespace lynx::devtool
#endif  // ENABLE_INSPECTOR
