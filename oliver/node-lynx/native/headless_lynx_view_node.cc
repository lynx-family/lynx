// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "clay/lynx_adaptor/ui_delegate_clay.h"
#include "clay/net/url/url_helper.h"
#include "clay/ui/component/base_image_view.h"
#include "clay/ui/component/page_view.h"
#include "clay/ui/component/view_context.h"
#include "platform/embedder/lynx_devtool/devtool_env_embedder.h"
#include "platform/embedder/lynx_devtool/lynx_devtool_provider.h"
#include "platform/embedder/lynx_template_data_priv.h"
#include "platform/embedder/lynx_view_builder_priv.h"
#include "platform/embedder/lynx_view_priv.h"
#include "platform/embedder/public/capi/lynx_env_capi.h"
#include "platform/embedder/public/capi/lynx_log_capi.h"
#include "platform/embedder/public/capi/lynx_windowless_renderer_capi.h"
#include "platform/embedder/public/lynx_generic_resource_fetcher.h"
#include "platform/embedder/public/lynx_group.h"
#include "platform/embedder/public/lynx_load_meta.h"
#include "platform/embedder/public/lynx_template_data.h"
#include "platform/embedder/public/lynx_update_meta.h"
#include "platform/embedder/public/lynx_view.h"
#include "platform/embedder/public/lynx_view_client.h"
#include "platform/embedder/public/lynx_windowless_renderer.h"
#include "third_party/skia/include/core/SkColorType.h"

#undef NAPI_MODULE_INIT
#undef NAPI_MODULE
#undef NAPI_MODULE_X

#include <node_api.h>
#include <uv.h>

#include "base/include/debug/lynx_error.h"
#include "base/include/fml/message_loop.h"
#include "base/include/timer/time_utils.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/build/gen/lynx_sub_error_code.h"
#include "core/public/lynx_runtime_proxy.h"
#include "core/renderer/starlight/style/default_layout_style.h"
#include "core/renderer/ui_wrapper/layout/layout_context_data.h"
#include "core/runtime/lepus/json_parser.h"
#include "core/services/timing_handler/timing_constants.h"
#include "core/services/timing_handler/timing_constants_deprecated.h"
#include "oliver/node-lynx/native/headless_event_simulation_proxy.h"
#include "oliver/node-lynx/native/headless_native_module_bridge.h"
#include "oliver/node-lynx/native/host_module_view.h"
#include "oliver/node-lynx/native/node_lynx_host_script.h"
#include "oliver/node-lynx/native/node_trace.h"
#include "oliver/node-lynx/native/windowed_lynx_view_mac.h"
#include "third_party/debug_router/src/debug_router/native/core/debug_router_core.h"
#include "third_party/debug_router/src/debug_router/native/core/debug_router_message_handler.h"
#include "third_party/jsoncpp/include/json/json.h"

namespace lynx {
namespace node {

namespace {

constexpr int kLocalErrorCode = -1;
constexpr int kSilentLogLevel = LYNX_LOG_FATAL + 1;
constexpr uint64_t kExplicitDestroyGracePeriodMs = 1000;
constexpr double kDefaultScreenWidth = 390;
constexpr double kDefaultScreenHeight = 844;
constexpr int kMaxAutoSizePixels = 32 * 1024 * 1024;

const char* LogLevelName(lynx_log_level_e level) {
  switch (level) {
    case LYNX_LOG_VERBOSE:
      return "VERBOSE";
    case LYNX_LOG_DEBUG:
      return "DEBUG";
    case LYNX_LOG_INFO:
      return "INFO";
    case LYNX_LOG_WARNING:
      return "WARNING";
    case LYNX_LOG_ERROR:
      return "ERROR";
    case LYNX_LOG_FATAL:
      return "FATAL";
  }
  return "UNKNOWN";
}

void WriteNodeLynxLog(lynx_log_level_e level, const char* tag,
                      const char* message) {
  std::fprintf(stdout, "%s/%s %s", tag ? tag : "lynx", LogLevelName(level),
               message ? message : "");
}

void DiscardNodeLynxLog(lynx_log_level_e, const char*, const char*) {}

std::mutex& SharedGroupMutex() {
  static std::mutex mutex;
  return mutex;
}

std::unordered_map<std::string, std::weak_ptr<pub::LynxGroup>>& SharedGroups() {
  static std::unordered_map<std::string, std::weak_ptr<pub::LynxGroup>> groups;
  return groups;
}

std::shared_ptr<pub::LynxGroup> GetOrCreateSharedGroup(
    const std::string& name) {
  std::lock_guard<std::mutex> lock(SharedGroupMutex());
  auto& groups = SharedGroups();
  for (auto it = groups.begin(); it != groups.end();) {
    if (it->second.expired()) {
      it = groups.erase(it);
    } else {
      ++it;
    }
  }
  auto existing_it = groups.find(name);
  if (existing_it != groups.end()) {
    if (auto existing = existing_it->second.lock()) {
      return existing;
    }
  }
  auto group = std::make_shared<pub::LynxGroup>(name);
  // Keep the group's shared JS context on the process BTS runner when HSR is
  // installed, so its synchronous JSB hooks run on their owning thread.
  group->SetEnableJSGroupThread(!NodeHostScript::IsInstalled());
  groups[name] = group;
  return group;
}

enum class DestroyReason {
  kExplicit,
  kFinalizer,
};

std::vector<uint8_t> CopyNativeN32PixelsToRgba(const uint8_t* src,
                                               size_t row_bytes, int width,
                                               int height) {
  constexpr bool kNativePixelsAreBgra =
      kN32_SkColorType == kBGRA_8888_SkColorType;
  const size_t packed_row_bytes = static_cast<size_t>(width) * 4;
  std::vector<uint8_t> rgba(packed_row_bytes * static_cast<size_t>(height));

  for (int y = 0; y < height; ++y) {
    const uint8_t* row = src + static_cast<size_t>(y) * row_bytes;
    uint8_t* out = rgba.data() + static_cast<size_t>(y) * packed_row_bytes;
    if (kNativePixelsAreBgra) {
      for (int x = 0; x < width; ++x) {
        const size_t offset = static_cast<size_t>(x) * 4;
        out[offset] = row[offset + 2];
        out[offset + 1] = row[offset + 1];
        out[offset + 2] = row[offset];
        out[offset + 3] = row[offset + 3];
      }
    } else {
      std::memcpy(out, row, packed_row_bytes);
    }
  }

  return rgba;
}

napi_value GetUndefined(napi_env env) {
  napi_value value = nullptr;
  napi_get_undefined(env, &value);
  return value;
}

void ThrowError(napi_env env, const char* message) {
  napi_throw_error(env, nullptr, message);
}

napi_value CreateError(napi_env env, const std::string& message) {
  napi_value msg = nullptr;
  napi_value err = nullptr;
  napi_create_string_utf8(env, message.c_str(), message.size(), &msg);
  napi_create_error(env, nullptr, msg, &err);
  return err;
}

std::string GetString(napi_env env, napi_value value) {
  if (!value) {
    return "";
  }
  napi_valuetype type = napi_undefined;
  napi_typeof(env, value, &type);
  if (type == napi_undefined || type == napi_null) {
    return "";
  }
  size_t length = 0;
  napi_get_value_string_utf8(env, value, nullptr, 0, &length);
  std::vector<char> buffer(length + 1);
  napi_get_value_string_utf8(env, value, buffer.data(), buffer.size(), &length);
  return std::string(buffer.data(), length);
}

bool GetDouble(napi_env env, napi_value value, double* out) {
  return napi_get_value_double(env, value, out) == napi_ok;
}

bool GetDimension(napi_env env, napi_value value, std::optional<double>* out) {
  double number = 0;
  if (GetDouble(env, value, &number)) {
    *out = number;
    return std::isfinite(number) && number > 0;
  }
  *out = std::nullopt;
  return GetString(env, value) == "auto";
}

bool GetBool(napi_env env, napi_value value, bool default_value = false) {
  if (!value) {
    return default_value;
  }
  napi_valuetype type = napi_undefined;
  napi_typeof(env, value, &type);
  if (type != napi_boolean) {
    return default_value;
  }
  bool result = default_value;
  napi_get_value_bool(env, value, &result);
  return result;
}

bool IsFunction(napi_env env, napi_value value) {
  if (!value) {
    return false;
  }
  napi_valuetype type = napi_undefined;
  napi_typeof(env, value, &type);
  return type == napi_function;
}

bool IsString(napi_env env, napi_value value) {
  if (!value) {
    return false;
  }
  napi_valuetype type = napi_undefined;
  napi_typeof(env, value, &type);
  return type == napi_string;
}

bool IsNullOrUndefined(napi_env env, napi_value value) {
  if (!value) {
    return true;
  }
  napi_valuetype type = napi_undefined;
  napi_typeof(env, value, &type);
  return type == napi_null || type == napi_undefined;
}

bool IsSupportedWindowedKeyboardKey(const std::string& key) {
  return key == "Backspace" || key == "Delete" || key == "Enter" ||
         key == "ArrowLeft" || key == "ArrowRight" || key == "ArrowUp" ||
         key == "ArrowDown";
}

bool CopyBytesFromValue(napi_env env, napi_value value,
                        std::vector<uint8_t>* out) {
  void* data = nullptr;
  size_t length = 0;
  bool is_array_buffer = false;
  napi_is_arraybuffer(env, value, &is_array_buffer);
  if (is_array_buffer) {
    if (napi_get_arraybuffer_info(env, value, &data, &length) != napi_ok) {
      return false;
    }
  } else {
    bool is_typed_array = false;
    napi_is_typedarray(env, value, &is_typed_array);
    if (!is_typed_array) {
      return false;
    }
    napi_typedarray_type type;
    // Buffer is a Uint8Array. Node-API returns data at the start of the view,
    // including its byte offset into the backing ArrayBuffer.
    if (napi_get_typedarray_info(env, value, &type, &length, &data, nullptr,
                                 nullptr) != napi_ok ||
        type != napi_uint8_array) {
      return false;
    }
  }

  if (length == 0) {
    out->clear();
  } else if (!data) {
    return false;
  } else {
    const auto* begin = static_cast<const uint8_t*>(data);
    out->assign(begin, begin + length);
  }
  return true;
}

float LogicalSurfaceSize(int pixels, float dpr) {
  const float size = static_cast<float>(pixels) / dpr;
  // SetFrame truncates the scaled dimension. Recover an integer pixel lost
  // to floating-point roundoff in the conversion to logical units.
  return size * dpr < static_cast<float>(pixels)
             ? std::nextafter(size, std::numeric_limits<float>::infinity())
             : size;
}

bool HasUrlScheme(const std::string& url) {
  size_t colon = url.find(':');
  if (colon == std::string::npos) {
    return false;
  }
  size_t slash = url.find('/');
  size_t question = url.find('?');
  size_t hash = url.find('#');
  size_t first_separator =
      std::min(slash == std::string::npos ? url.size() : slash,
               std::min(question == std::string::npos ? url.size() : question,
                        hash == std::string::npos ? url.size() : hash));
  return colon < first_separator;
}

std::string NormalizeUrlPath(std::string url) {
  size_t scheme_end = url.find("://");
  if (scheme_end == std::string::npos) {
    return url;
  }
  size_t path_start = url.find('/', scheme_end + 3);
  if (path_start == std::string::npos) {
    return url;
  }

  size_t suffix_start = url.find_first_of("?#", path_start);
  std::string prefix = url.substr(0, path_start);
  std::string path = url.substr(path_start, suffix_start == std::string::npos
                                                ? std::string::npos
                                                : suffix_start - path_start);
  std::string suffix =
      suffix_start == std::string::npos ? "" : url.substr(suffix_start);

  std::vector<std::string> segments;
  size_t segment_start = 1;
  while (segment_start <= path.size()) {
    size_t segment_end = path.find('/', segment_start);
    std::string segment =
        path.substr(segment_start, segment_end == std::string::npos
                                       ? std::string::npos
                                       : segment_end - segment_start);
    if (segment == "..") {
      if (!segments.empty()) {
        segments.pop_back();
      }
    } else if (!segment.empty() && segment != ".") {
      segments.push_back(segment);
    }
    if (segment_end == std::string::npos) {
      break;
    }
    segment_start = segment_end + 1;
  }

  std::string normalized = prefix + "/";
  for (size_t i = 0; i < segments.size(); ++i) {
    if (i > 0) {
      normalized += "/";
    }
    normalized += segments[i];
  }
  return normalized + suffix;
}

std::string ResolveResourceUrl(const std::string& url,
                               const std::string& base_url) {
  if (url.empty() || HasUrlScheme(url)) {
    return url;
  }
  if (url.rfind("//", 0) == 0) {
    size_t scheme_end = base_url.find(':');
    std::string scheme = scheme_end == std::string::npos
                             ? "https"
                             : base_url.substr(0, scheme_end);
    return scheme + ":" + url;
  }
  if (base_url.empty() || !HasUrlScheme(base_url)) {
    return url;
  }

  size_t scheme_end = base_url.find("://");
  if (scheme_end == std::string::npos) {
    return url;
  }
  size_t origin_end = base_url.find('/', scheme_end + 3);
  std::string origin = origin_end == std::string::npos
                           ? base_url
                           : base_url.substr(0, origin_end);
  if (url[0] == '/') {
    return NormalizeUrlPath(origin + url);
  }

  size_t query_start = base_url.find_first_of("?#");
  std::string base_without_query = query_start == std::string::npos
                                       ? base_url
                                       : base_url.substr(0, query_start);
  size_t last_slash = base_without_query.find_last_of('/');
  std::string base_dir = last_slash == std::string::npos
                             ? base_without_query + "/"
                             : base_without_query.substr(0, last_slash + 1);
  return NormalizeUrlPath(base_dir + url);
}

void CompleteResponseWithError(
    std::shared_ptr<pub::resource::LynxResourceResponse> response,
    const std::string& message) {
  response->SetCode(kLocalErrorCode);
  response->SetErrorMessage(message.c_str());
  response->Complete();
}

void CompleteResponseWithData(
    std::shared_ptr<pub::resource::LynxResourceResponse> response,
    std::vector<uint8_t> data) {
  response->SetCode(0);
  if (data.empty()) {
    response->Complete();
    return;
  }

  auto* content = new uint8_t[data.size()];
  std::memcpy(content, data.data(), data.size());
  response->SetData(
      content, data.size(),
      [](uint8_t* buffer, size_t, void*) { delete[] buffer; }, nullptr);
  response->Complete();
}

std::vector<uint8_t> ReadFile(const std::string& path) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file.is_open()) {
    return {};
  }
  std::streamsize size = file.tellg();
  if (size <= 0) {
    return {};
  }
  std::vector<uint8_t> data(static_cast<size_t>(size));
  file.seekg(0, std::ios::beg);
  if (!file.read(reinterpret_cast<char*>(data.data()), size)) {
    return {};
  }
  return data;
}

std::string StripUrlSuffix(const std::string& value) {
  size_t suffix = value.find_first_of("?#");
  return suffix == std::string::npos ? value : value.substr(0, suffix);
}

int HexDigit(char value) {
  if (value >= '0' && value <= '9') {
    return value - '0';
  }
  if (value >= 'a' && value <= 'f') {
    return value - 'a' + 10;
  }
  if (value >= 'A' && value <= 'F') {
    return value - 'A' + 10;
  }
  return -1;
}

std::string DecodeUrlPath(const std::string& value) {
  std::string result;
  result.reserve(value.size());
  for (size_t index = 0; index < value.size(); ++index) {
    if (value[index] == '%' && index + 2 < value.size()) {
      int high = HexDigit(value[index + 1]);
      int low = HexDigit(value[index + 2]);
      if (high >= 0 && low >= 0) {
        result.push_back(static_cast<char>((high << 4) | low));
        index += 2;
        continue;
      }
    }
    result.push_back(value[index]);
  }
  return result;
}

bool IsSafeRelativeResourcePath(const std::filesystem::path& path) {
  if (path.empty() || path.is_absolute() || path.has_root_name() ||
      path.has_root_directory()) {
    return false;
  }
  for (const auto& component : path) {
    if (component == "..") {
      return false;
    }
  }
  return true;
}

bool IsPathDescendantOf(const std::filesystem::path& candidate,
                        const std::filesystem::path& root) {
  auto candidate_it = candidate.begin();
  for (auto root_it = root.begin(); root_it != root.end();
       ++root_it, ++candidate_it) {
    if (candidate_it == candidate.end() || *candidate_it != *root_it) {
      return false;
    }
  }
  return candidate_it != candidate.end();
}

std::vector<uint8_t> ReadFileWithinRoot(
    const std::string& root, const std::filesystem::path& relative_path) {
  if (!IsSafeRelativeResourcePath(relative_path)) {
    return {};
  }

  std::error_code error;
  auto canonical_root = std::filesystem::canonical(root, error);
  if (error || !std::filesystem::is_directory(canonical_root, error) || error) {
    return {};
  }

  auto canonical_candidate =
      std::filesystem::canonical(canonical_root / relative_path, error);
  if (error || !std::filesystem::is_regular_file(canonical_candidate, error) ||
      error || !IsPathDescendantOf(canonical_candidate, canonical_root)) {
    return {};
  }
  return ReadFile(canonical_candidate.string());
}

std::vector<uint8_t> ReadLocalResource(
    const std::string& original_url,
    const std::vector<std::string>& root_paths) {
  std::string relative_path = DecodeUrlPath(StripUrlSuffix(original_url));
  if (HasUrlScheme(relative_path) ||
      relative_path.find('\0') != std::string::npos) {
    return {};
  }
  while (!relative_path.empty() &&
         (relative_path[0] == '/' || relative_path[0] == '\\')) {
    relative_path.erase(relative_path.begin());
  }
  std::filesystem::path resource_path(relative_path);
  if (!IsSafeRelativeResourcePath(resource_path)) {
    return {};
  }

  for (const auto& root : root_paths) {
    auto data = ReadFileWithinRoot(root, resource_path);
    if (!data.empty()) {
      return data;
    }
  }
  return {};
}

std::shared_ptr<pub::LynxTemplateData> MakeTemplateData(
    const std::string& json, const std::string& processor = "",
    bool read_only = false) {
  if (json.empty()) {
    return nullptr;
  }
  auto data = std::make_shared<pub::LynxTemplateData>(json);
  if (!processor.empty()) {
    data->MarkState(processor);
  }
  if (read_only) {
    data->MarkReadOnly();
  }
  return data;
}

std::vector<std::string> GetStringArray(napi_env env, napi_value value) {
  std::vector<std::string> strings;
  bool is_array = false;
  if (!value || napi_is_array(env, value, &is_array) != napi_ok || !is_array) {
    return strings;
  }
  uint32_t length = 0;
  napi_get_array_length(env, value, &length);
  strings.reserve(length);
  for (uint32_t index = 0; index < length; ++index) {
    napi_value item = nullptr;
    napi_get_element(env, value, index, &item);
    strings.push_back(GetString(env, item));
  }
  return strings;
}

class JsDispatcher {
 public:
  static JsDispatcher* Create(napi_env env) {
    uv_loop_t* loop = nullptr;
    if (napi_get_uv_event_loop(env, &loop) != napi_ok || !loop) {
      return nullptr;
    }
    return new JsDispatcher(env, loop);
  }

  uv_loop_t* Loop() const { return loop_; }

  bool RunsOnCurrentThread() const {
    return std::this_thread::get_id() == thread_id_;
  }

  void Post(std::function<void()> task) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (closed_ || !async_) {
      return;
    }
    tasks_.push(std::move(task));
    uv_async_send(async_);
  }

  void Ref() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (closed_ || !async_) {
      return;
    }
    if (++ref_count_ == 1) {
      uv_ref(reinterpret_cast<uv_handle_t*>(async_));
    }
  }

  void Unref() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (closed_ || !async_ || ref_count_ == 0) {
      return;
    }
    if (--ref_count_ == 0) {
      uv_unref(reinterpret_cast<uv_handle_t*>(async_));
    }
  }

  void Dispose() {
    uv_async_t* async = nullptr;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (closed_) {
        return;
      }
      closed_ = true;
      async = async_;
      async_ = nullptr;
      std::queue<std::function<void()>> empty;
      tasks_.swap(empty);
    }
    if (!async) {
      return;
    }
    uv_close(reinterpret_cast<uv_handle_t*>(async), [](uv_handle_t* handle) {
      auto* dispatcher = static_cast<JsDispatcher*>(handle->data);
      delete reinterpret_cast<uv_async_t*>(handle);
      delete dispatcher;
    });
  }

 private:
  JsDispatcher(napi_env env, uv_loop_t* loop)
      : loop_(loop),
        env_(env),
        thread_id_(std::this_thread::get_id()),
        async_(new uv_async_t) {
    uv_async_init(loop_, async_, [](uv_async_t* handle) {
      auto* dispatcher = static_cast<JsDispatcher*>(handle->data);
      dispatcher->Drain();
    });
    async_->data = this;
    uv_unref(reinterpret_cast<uv_handle_t*>(async_));
  }

  ~JsDispatcher() = default;

  void Drain() {
    std::queue<std::function<void()>> tasks;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      tasks.swap(tasks_);
    }
    while (!tasks.empty()) {
      napi_handle_scope scope = nullptr;
      napi_open_handle_scope(env_, &scope);
      tasks.front()();
      if (scope) {
        napi_close_handle_scope(env_, scope);
      }
      tasks.pop();
    }
  }

  uv_loop_t* loop_ = nullptr;
  napi_env env_ = nullptr;
  std::thread::id thread_id_;
  uv_async_t* async_ = nullptr;
  std::mutex mutex_;
  std::queue<std::function<void()>> tasks_;
  size_t ref_count_ = 0;
  bool closed_ = false;
};

struct TimerPayload {
  std::function<void()> task;
};

void PostDelayed(JsDispatcher* dispatcher, uint64_t delay_nanoseconds,
                 std::function<void()> task) {
  if (!dispatcher) {
    return;
  }
  dispatcher->Post([dispatcher, delay_nanoseconds, task = std::move(task)]() {
    uint64_t delay_ms = (delay_nanoseconds + 999999) / 1000000;
    if (delay_ms == 0) {
      task();
      return;
    }
    auto* timer = new uv_timer_t;
    auto* payload = new TimerPayload{std::move(task)};
    uv_timer_init(dispatcher->Loop(), timer);
    timer->data = payload;
    uv_unref(reinterpret_cast<uv_handle_t*>(timer));
    uv_timer_start(
        timer,
        [](uv_timer_t* handle) {
          std::unique_ptr<TimerPayload> payload(
              static_cast<TimerPayload*>(handle->data));
          payload->task();
          uv_timer_stop(handle);
          uv_close(reinterpret_cast<uv_handle_t*>(handle),
                   [](uv_handle_t* closed) {
                     delete reinterpret_cast<uv_timer_t*>(closed);
                   });
        },
        delay_ms, 0);
  });
}

struct DestroyKeepAliveTimer {
  uv_loop_t* loop = nullptr;
  uv_timer_t timer;
};

std::mutex& DestroyKeepAliveMutex() {
  static std::mutex mutex;
  return mutex;
}

std::unordered_map<uv_loop_t*, DestroyKeepAliveTimer*>&
DestroyKeepAliveTimers() {
  static std::unordered_map<uv_loop_t*, DestroyKeepAliveTimer*> timers;
  return timers;
}

void ScheduleExplicitDestroyGracePeriod(napi_env env) {
  uv_loop_t* loop = nullptr;
  if (napi_get_uv_event_loop(env, &loop) != napi_ok || !loop) {
    return;
  }

  std::lock_guard<std::mutex> lock(DestroyKeepAliveMutex());
  auto& timers = DestroyKeepAliveTimers();
  auto it = timers.find(loop);
  DestroyKeepAliveTimer* state = it == timers.end() ? nullptr : it->second;
  if (!state || uv_is_closing(reinterpret_cast<uv_handle_t*>(&state->timer))) {
    state = new DestroyKeepAliveTimer();
    state->loop = loop;
    uv_timer_init(loop, &state->timer);
    state->timer.data = state;
    timers[loop] = state;
  }

  // Keep Node alive briefly after explicit destroy so Lynx async teardown can
  // drain before natural process exit.
  uv_timer_start(
      &state->timer,
      [](uv_timer_t* handle) {
        auto* state = static_cast<DestroyKeepAliveTimer*>(handle->data);
        {
          std::lock_guard<std::mutex> lock(DestroyKeepAliveMutex());
          auto& timers = DestroyKeepAliveTimers();
          auto it = timers.find(state->loop);
          if (it != timers.end() && it->second == state) {
            timers.erase(it);
          }
        }
        uv_timer_stop(handle);
        uv_close(reinterpret_cast<uv_handle_t*>(handle),
                 [](uv_handle_t* closed) {
                   delete static_cast<DestroyKeepAliveTimer*>(closed->data);
                 });
      },
      kExplicitDestroyGracePeriodMs, 0);
}

class FmlMessageLoopPump {
 public:
  static void Init(napi_env env) {
    static std::once_flag once;
    std::call_once(once, [env]() {
      base::UIThread::Init();
      uv_loop_t* loop = nullptr;
      if (napi_get_uv_event_loop(env, &loop) != napi_ok || !loop) {
        return;
      }
      auto* timer = new uv_timer_t;
      uv_timer_init(loop, timer);
      uv_unref(reinterpret_cast<uv_handle_t*>(timer));
      uv_timer_start(
          timer,
          [](uv_timer_t*) {
            auto* message_loop =
                fml::MessageLoop::IsInitializedForCurrentThread();
            if (message_loop) {
              message_loop->RunExpiredTasksNow();
            }
          },
          0, 1);
    });
  }
};

using AppInfo = std::unordered_map<std::string, std::string>;

AppInfo ReadAppInfo(napi_env env, napi_value keys_arg, napi_value values_arg) {
  const auto keys = GetStringArray(env, keys_arg);
  const auto values = GetStringArray(env, values_arg);
  AppInfo info;
  for (size_t i = 0; i < keys.size() && i < values.size(); ++i) {
    info[keys[i]] = values[i];
  }
  return info;
}

// Node workers share a provider. Only explicit initialization or the first
// view may select the policy. Metadata alone must never start DebugRouter.
class NodeDevToolState {
 public:
  bool Initialize(bool enabled, const AppInfo& defaults = {}) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) {
      initialized_ = true;
      enabled_ = enabled && ENABLE_INSPECTOR;
      if (!enabled_) {
        embedder::RegisterBuiltinEmbedderDevToolProvider(nullptr);
      } else {
        pending_.insert(defaults.begin(), defaults.end());
        ApplyAppInfo(pending_);
      }
      pending_.clear();
    }
    return enabled_;
  }

  bool IsEnabled() {
    std::lock_guard<std::mutex> lock(mutex_);
    return enabled_;
  }

  void SetAppInfo(const AppInfo& info) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) {
      for (const auto& entry : info) {
        pending_[entry.first] = entry.second;
      }
    } else if (enabled_) {
      ApplyAppInfo(info);
    }
  }

 private:
  static void ApplyAppInfo(const AppInfo& info) {
    if constexpr (ENABLE_INSPECTOR) {
      embedder::DevToolEnvEmbedder::GetInstance().SetAppInfo(info);
    }
  }

  std::mutex mutex_;
  bool initialized_ = false;
  bool enabled_ = false;
  AppInfo pending_;
};

NodeDevToolState& GetNodeDevToolState() {
  static NodeDevToolState state;
  return state;
}

struct DebugRouterCallbackState {
  napi_env env = nullptr;
  JsDispatcher* dispatcher = nullptr;
  napi_ref open_card_ref = nullptr;
  napi_ref close_page_ref = nullptr;
  std::mutex mutex;
  bool cleanup_registered = false;
  bool app_handlers_registered = false;
};

DebugRouterCallbackState& GetDebugRouterCallbackState() {
  static DebugRouterCallbackState state;
  return state;
}

std::string MakeDebugRouterAppResponse(int code, const std::string& message) {
  Json::Value response(Json::objectValue);
  response["code"] = code;
  response["message"] = message;
  Json::FastWriter writer;
  return writer.write(response);
}

void CleanupDebugRouterCallbacks(void*) {
  auto& state = GetDebugRouterCallbackState();
  napi_env env = nullptr;
  napi_ref open_card_ref = nullptr;
  napi_ref close_page_ref = nullptr;
  JsDispatcher* dispatcher = nullptr;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    env = state.env;
    open_card_ref = state.open_card_ref;
    close_page_ref = state.close_page_ref;
    dispatcher = state.dispatcher;
    state.env = nullptr;
    state.open_card_ref = nullptr;
    state.close_page_ref = nullptr;
    state.dispatcher = nullptr;
    state.cleanup_registered = false;
  }
  lynx_env_set_open_card_callback(nullptr, nullptr);
  if (env && open_card_ref) {
    napi_delete_reference(env, open_card_ref);
  }
  if (env && close_page_ref) {
    napi_delete_reference(env, close_page_ref);
  }
  if (dispatcher) {
    dispatcher->Dispose();
  }
}

bool EnsureDebugRouterCallbackRuntime(napi_env env) {
  FmlMessageLoopPump::Init(env);
  auto& state = GetDebugRouterCallbackState();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.env = env;
  if (!state.dispatcher) {
    state.dispatcher = JsDispatcher::Create(env);
  }
  if (!state.dispatcher) {
    return false;
  }
  if (!state.cleanup_registered) {
    napi_add_env_cleanup_hook(env, CleanupDebugRouterCallbacks, nullptr);
    state.cleanup_registered = true;
  }
  return true;
}

bool DispatchOpenCardCallback(const std::string& url) {
  auto& state = GetDebugRouterCallbackState();
  JsDispatcher* dispatcher = nullptr;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.env || !state.dispatcher || !state.open_card_ref) {
      return false;
    }
    dispatcher = state.dispatcher;
  }
  dispatcher->Post([url]() {
    auto& state = GetDebugRouterCallbackState();
    napi_env env = nullptr;
    napi_ref callback_ref = nullptr;
    {
      std::lock_guard<std::mutex> lock(state.mutex);
      env = state.env;
      callback_ref = state.open_card_ref;
    }
    if (!env || !callback_ref) {
      return;
    }
    napi_value callback = nullptr;
    napi_get_reference_value(env, callback_ref, &callback);
    if (!callback) {
      return;
    }
    napi_value global = nullptr;
    napi_get_global(env, &global);
    napi_value arg = nullptr;
    napi_create_string_utf8(env, url.c_str(), url.size(), &arg);
    napi_value result = nullptr;
    napi_call_function(env, global, callback, 1, &arg, &result);
  });
  return true;
}

bool DispatchClosePageCallback() {
  auto& state = GetDebugRouterCallbackState();
  JsDispatcher* dispatcher = nullptr;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.env || !state.dispatcher || !state.close_page_ref) {
      return false;
    }
    dispatcher = state.dispatcher;
  }
  dispatcher->Post([]() {
    auto& state = GetDebugRouterCallbackState();
    napi_env env = nullptr;
    napi_ref callback_ref = nullptr;
    {
      std::lock_guard<std::mutex> lock(state.mutex);
      env = state.env;
      callback_ref = state.close_page_ref;
    }
    if (!env || !callback_ref) {
      return;
    }
    napi_value callback = nullptr;
    napi_get_reference_value(env, callback_ref, &callback);
    if (!callback) {
      return;
    }
    napi_value global = nullptr;
    napi_get_global(env, &global);
    napi_value result = nullptr;
    napi_call_function(env, global, callback, 0, nullptr, &result);
  });
  return true;
}

void HandleDebugRouterOpenCard(void*, const char* url) {
  DispatchOpenCardCallback(url ? url : "");
}

class NodeLynxDebugRouterMessageHandler final
    : public debugrouter::core::DebugRouterMessageHandler {
 public:
  explicit NodeLynxDebugRouterMessageHandler(std::string name)
      : name_(std::move(name)) {}

  std::string Handle(std::string params) override {
    if (name_ == "App.openPage") {
      Json::Value root;
      Json::Reader reader;
      if (!reader.parse(params, root, false) || !root.isObject() ||
          !root["url"].isString() || root["url"].asString().empty()) {
        return MakeDebugRouterAppResponse(-1, "App.openPage requires url");
      }
      if (!DispatchOpenCardCallback(root["url"].asString())) {
        return MakeDebugRouterAppResponse(-1, "OpenCard callback is not set");
      }
      return MakeDebugRouterAppResponse(0, "success");
    }
    if (name_ == "App.closePage") {
      if (!DispatchClosePageCallback()) {
        return MakeDebugRouterAppResponse(-1, "closePage callback is not set");
      }
      return MakeDebugRouterAppResponse(0, "success");
    }
    return MakeDebugRouterAppResponse(-2, "not implemented");
  }

  std::string GetName() const override { return name_; }

 private:
  std::string name_;
};

void EnsureDebugRouterAppHandlersRegistered() {
  auto& state = GetDebugRouterCallbackState();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (state.app_handlers_registered) {
    return;
  }
  debugrouter::core::DebugRouterCore::GetInstance().AddMessageHandler(
      new NodeLynxDebugRouterMessageHandler("App.openPage"));
  debugrouter::core::DebugRouterCore::GetInstance().AddMessageHandler(
      new NodeLynxDebugRouterMessageHandler("App.closePage"));
  state.app_handlers_registered = true;
}

class NodeLynxRenderer;

struct PendingLoadWaiter {
  uint64_t seq = 0;
  int64_t request_id = 0;
  napi_deferred deferred = nullptr;
};

struct LayoutSize {
  double width = 0;
  double height = 0;
};

struct ViewState {
  napi_env env = nullptr;
  JsDispatcher* dispatcher = nullptr;
  std::mutex mutex;
  bool destroyed = false;
  bool window_closed = false;
  bool has_frame = false;
  uint64_t frame_id = 0;
  uint64_t visual_id = 0;
  uint64_t presented_paint = 0;
  uint64_t load_generation = 0;
  uint64_t load_start_ms = 0;
  std::unordered_set<std::string> timing_flags;
  bool load_failed = false;
  napi_ref frame_listener = nullptr;
  bool notification_pending = false;
  int expected_frame_width = 0;
  int expected_frame_height = 0;
  LayoutSize target_layout;
  LayoutSize frame_layout;
  uint64_t requested_paint = 0;
  uint64_t raster_paint = 0;
  int frame_width = 0;
  int frame_height = 0;
  std::vector<uint8_t> rgba_frame;
  std::vector<napi_deferred> frame_waiters;
  uint64_t active_load_seq = 0;
  std::deque<PendingLoadWaiter> load_waiters;
  std::vector<napi_deferred> cdp_waiters;
  std::vector<napi_deferred> close_waiters;
  std::weak_ptr<NodeLynxRenderer> renderer;
  napi_ref resource_fetcher_ref = nullptr;
  napi_ref error_handler_ref = nullptr;
};

// Called with the view lock held. Coalesce raster and timing notifications
// without copying pixels or calling JavaScript on a renderer thread.
void NotifyFrameChange(const std::shared_ptr<ViewState>& state) {
  if (!state->frame_listener || !state->dispatcher ||
      state->notification_pending)
    return;
  state->notification_pending = true;
  state->dispatcher->Post([state]() {
    napi_value callback = nullptr;
    {
      std::lock_guard<std::mutex> lock(state->mutex);
      state->notification_pending = false;
      if (state->destroyed || !state->frame_listener) return;
      napi_get_reference_value(state->env, state->frame_listener, &callback);
    }
    napi_call_function(state->env, GetUndefined(state->env), callback, 0,
                       nullptr, nullptr);
  });
}

JsDispatcher* GetDispatcher(const std::shared_ptr<ViewState>& state) {
  if (!state) {
    return nullptr;
  }
  std::lock_guard<std::mutex> lock(state->mutex);
  if (state->destroyed) {
    return nullptr;
  }
  return state->dispatcher;
}

void ResolveWaiters(napi_env env, std::vector<napi_deferred> waiters) {
  napi_value undefined = GetUndefined(env);
  for (auto deferred : waiters) {
    napi_resolve_deferred(env, deferred, undefined);
  }
}

void RejectWaiters(napi_env env, std::vector<napi_deferred> waiters,
                   const std::string& message) {
  napi_value error = CreateError(env, message);
  for (auto deferred : waiters) {
    napi_reject_deferred(env, deferred, error);
  }
}

class NodeLynxRenderer final : public pub::LynxWindowlessRenderer {
 public:
  using AcceleratedPresenter =
      std::function<bool(const lynx_accelerated_paint_info_t&)>;
  using SoftwarePresenter =
      std::function<bool(const uint8_t* rgba, int width, int height)>;
  using TextInputVisibilityCallback = std::function<void(bool show)>;
  using TextInputRectCallback =
      std::function<void(float x, float y, float width, float height)>;

  NodeLynxRenderer(
      std::weak_ptr<ViewState> state,
      lynx_windowless_renderer_type_e renderer_type,
      AcceleratedPresenter accelerated_presenter = {},
      SoftwarePresenter software_presenter = {},
      TextInputVisibilityCallback text_input_visibility_callback = {},
      TextInputRectCallback caret_rect_callback = {},
      TextInputRectCallback marked_text_rect_callback = {})
      : pub::LynxWindowlessRenderer(renderer_type),
        state_(std::move(state)),
        accelerated_presenter_(std::move(accelerated_presenter)),
        software_presenter_(std::move(software_presenter)),
        text_input_visibility_callback_(
            std::move(text_input_visibility_callback)),
        caret_rect_callback_(std::move(caret_rect_callback)),
        marked_text_rect_callback_(std::move(marked_text_rect_callback)) {}

  bool OnSoftwarePresent(const void* allocation, size_t row_bytes,
                         size_t height) override {
    if (!allocation || row_bytes == 0 || height == 0) {
      return false;
    }
    auto state = state_.lock();
    if (!state) {
      return false;
    }
    // The software backing store uses tightly packed N32 pixels.
    const int width = static_cast<int>(row_bytes / 4);
    const int frame_height = static_cast<int>(height);
    if (width <= 0) {
      return false;
    }
    const auto* src = reinterpret_cast<const uint8_t*>(allocation);
    std::vector<uint8_t> rgba =
        CopyNativeN32PixelsToRgba(src, row_bytes, width, frame_height);

    std::vector<napi_deferred> frame_waiters;
    JsDispatcher* dispatcher = nullptr;
    {
      std::lock_guard<std::mutex> lock(state->mutex);
      if (state->destroyed) {
        return false;
      }
      if (state->load_waiters.size() > 1) {
        // Ignore frames produced by a superseded template load while a newer
        // load is still pending in the renderer queue.
        return true;
      }
      if (state->raster_paint != state->requested_paint) return true;
      if (state->expected_frame_width > 0 && state->expected_frame_height > 0 &&
          (width != state->expected_frame_width ||
           frame_height != state->expected_frame_height)) {
        // A frame from the old surface may arrive while resize is in flight.
        return true;
      }
      state->expected_frame_width = 0;
      state->expected_frame_height = 0;
      if (software_presenter_) {
        software_presenter_(rgba.data(), width, frame_height);
      }
      // Compare the existing software buffers only while a caller is waiting.
      if (state->frame_listener &&
          (width != state->frame_width || frame_height != state->frame_height ||
           rgba != state->rgba_frame)) {
        ++state->visual_id;
      }
      state->frame_layout = state->target_layout;
      state->frame_width = width;
      state->frame_height = frame_height;
      state->rgba_frame = std::move(rgba);
      state->has_frame = true;
      state->presented_paint = state->raster_paint;
      ++state->frame_id;
      NotifyFrameChange(state);
      frame_waiters.swap(state->frame_waiters);
      dispatcher = state->dispatcher;
    }

    if (!frame_waiters.empty() && dispatcher) {
      dispatcher->Post([env = state->env,
                        frame_waiters = std::move(frame_waiters)]() mutable {
        ResolveWaiters(env, std::move(frame_waiters));
      });
    }
    return true;
  }

  bool OnAcceleratedPresent() override {
    lynx_accelerated_paint_info_t paint_info{};
    if (!GetAcceleratedPaintInfo(&paint_info) || paint_info.width == 0 ||
        paint_info.height == 0) {
      return false;
    }
    if (accelerated_presenter_ && !accelerated_presenter_(paint_info)) {
      return false;
    }
    auto state = state_.lock();
    if (!state) {
      return false;
    }
    std::vector<napi_deferred> frame_waiters;
    JsDispatcher* dispatcher = nullptr;
    {
      std::lock_guard<std::mutex> lock(state->mutex);
      if (state->destroyed) {
        return false;
      }
      if (state->load_waiters.size() > 1) {
        return true;
      }
      state->frame_width = static_cast<int>(paint_info.width);
      state->frame_height = static_cast<int>(paint_info.height);
      state->rgba_frame.clear();
      state->has_frame = true;
      frame_waiters.swap(state->frame_waiters);
      dispatcher = state->dispatcher;
    }
    if (!frame_waiters.empty() && dispatcher) {
      dispatcher->Post([env = state->env,
                        frame_waiters = std::move(frame_waiters)]() mutable {
        ResolveWaiters(env, std::move(frame_waiters));
      });
    }
    return true;
  }

  void ShowTextInput(bool show) override {
    if (text_input_visibility_callback_) {
      text_input_visibility_callback_(show);
    }
  }

  void UpdateCaretPosition(float x, float y, float width,
                           float height) override {
    if (caret_rect_callback_) {
      caret_rect_callback_(x, y, width, height);
    }
  }

  void SetMarkedTextRect(float x, float y, float width, float height) override {
    if (marked_text_rect_callback_) {
      marked_text_rect_callback_(x, y, width, height);
    }
  }

  void OnPostTask(lynx_task_t task, uint64_t interval_nanoseconds) override {
    auto state = state_.lock();
    JsDispatcher* dispatcher = nullptr;
    std::weak_ptr<NodeLynxRenderer> renderer;
    {
      if (!state) {
        return;
      }
      std::lock_guard<std::mutex> lock(state->mutex);
      if (state->destroyed || !state->dispatcher) {
        return;
      }
      dispatcher = state->dispatcher;
      renderer = state->renderer;
    }
    PostDelayed(dispatcher, interval_nanoseconds, [renderer, task]() {
      if (auto locked = renderer.lock()) {
        locked->RunTask(task);
      }
    });
  }

 private:
  std::weak_ptr<ViewState> state_;
  AcceleratedPresenter accelerated_presenter_;
  SoftwarePresenter software_presenter_;
  TextInputVisibilityCallback text_input_visibility_callback_;
  TextInputRectCallback caret_rect_callback_;
  TextInputRectCallback marked_text_rect_callback_;
};

class HeadlessClient final : public pub::LynxViewClient {
 public:
  explicit HeadlessClient(std::weak_ptr<ViewState> state)
      : state_(std::move(state)) {}

  void OnLoadSuccess() override {
    // Per-request load promises are settled in HeadlessTemplateClient::OnLoaded
    // before LynxViewClients forwards OnLoadSuccess.
  }

  void OnReceivedError(int error_code, const char* message) override {
    // Per-request load errors and frame waiter rejection are settled in
    // HeadlessTemplateClient::OnErrorOccurred before LynxViewClients forwards
    // OnReceivedError.
    (void)error_code;
    (void)message;
  }

 private:
  std::weak_ptr<ViewState> state_;
};

class HeadlessTemplateClient final : public embedder::TemplateRendererClient {
 public:
  HeadlessTemplateClient(std::weak_ptr<ViewState> state,
                         base::LynxEntityId view_id,
                         std::function<void()> on_reload,
                         std::function<void()> on_session_refresh)
      : state_(std::move(state)),
        view_id_(view_id),
        on_reload_(std::move(on_reload)),
        on_session_refresh_(std::move(on_session_refresh)) {}

  std::function<void()> observe_images;

  void OnReloadTemplate(const std::string&, const std::vector<uint8_t>&,
                        const std::shared_ptr<tasm::TemplateData>&) override {
    on_reload_();
  }

  void OnLoadTemplate(const std::string& url, const std::vector<uint8_t>&,
                      const std::shared_ptr<tasm::TemplateData>&) override {
    if (on_session_refresh_) {
      on_session_refresh_();
    }
    if (NodeHostScript::IsInstalled()) {
      NodeHostScript::UpdateViewUrl(view_id_, url);
    }
  }

  void OnLoaded(const std::string& url) override {
    if (observe_images) observe_images();
    if (on_session_refresh_) {
      on_session_refresh_();
    }
    if (NodeHostScript::IsInstalled()) {
      NodeHostScript::UpdateViewUrl(view_id_, url);
      NodeHostScript::NotifyViewLifecycle(view_id_, "loadSuccess");
    }
    auto state = state_.lock();
    if (!state) {
      return;
    }
    std::vector<napi_deferred> resolved;
    JsDispatcher* dispatcher = nullptr;
    {
      std::lock_guard<std::mutex> lock(state->mutex);
      if (state->destroyed) {
        return;
      }
      if (!state->load_waiters.empty()) {
        auto waiter = std::move(state->load_waiters.front());
        state->load_waiters.pop_front();
        if (waiter.deferred) {
          resolved.push_back(waiter.deferred);
        }
      }
      NotifyFrameChange(state);
      dispatcher = state->dispatcher;
    }
    if (!resolved.empty() && dispatcher) {
      dispatcher->Post(
          [env = state->env, resolved = std::move(resolved)]() mutable {
            ResolveWaiters(env, std::move(resolved));
          });
    }
  }

  void OnPerformanceEntry(const lepus::Value& entry) override {
    const auto flag = entry.GetProperty(tasm::timing::kIdentifier);
    if (!flag.IsString() || flag.String().empty() ||
        !entry.GetProperty(tasm::timing::kPaintEnd).IsNumber())
      return;
    const auto start = entry.GetProperty(tasm::timing::kPipelineStart);
    if (auto state = state_.lock()) {
      std::lock_guard<std::mutex> lock(state->mutex);
      // An update from the previous template can arrive after a reload.
      if (start.IsNumber() && start.Number() < state->load_start_ms) return;
      if (state->timing_flags.insert(flag.StdString()).second)
        NotifyFrameChange(state);
    }
  }

  void OnPageChanged(bool is_first_screen) override {
    if (NodeHostScript::IsInstalled()) {
      NodeHostScript::NotifyViewLifecycle(
          view_id_, is_first_screen ? "firstScreen" : "pageUpdate");
    }
  }

  void OnDataUpdated() override {
    if (NodeHostScript::IsInstalled()) {
      NodeHostScript::NotifyViewLifecycle(view_id_, "dataUpdated");
    }
  }

  void OnErrorOccurred(
      int level, int32_t error_code, const std::string& message,
      const std::string& fix_suggestion,
      const std::unordered_map<std::string, std::string>& custom_info,
      bool is_logbox_only, const std::string& root_cause) override {
    ReportError(level, error_code, message, fix_suggestion, custom_info,
                is_logbox_only, root_cause, true);
  }

  void ReportError(
      int level, int32_t error_code, const std::string& message,
      const std::string& fix_suggestion,
      const std::unordered_map<std::string, std::string>& custom_info,
      bool is_logbox_only, const std::string&, bool reject_submitted_waiters) {
    if (NodeHostScript::IsInstalled()) {
      NodeHostScript::NotifyViewLifecycle(view_id_, "error", error_code,
                                          message);
    }
    auto state = state_.lock();
    JsDispatcher* dispatcher = nullptr;
    std::vector<napi_deferred> load_waiters;
    std::vector<napi_deferred> frame_waiters;
    bool has_error_handler = false;
    {
      if (!state) {
        return;
      }
      std::lock_guard<std::mutex> lock(state->mutex);
      if (state->destroyed || !state->dispatcher) {
        return;
      }
      if (reject_submitted_waiters &&
          IsLoadTemplateError(error_code, is_logbox_only)) {
        if (!state->load_waiters.empty()) {
          auto waiter = std::move(state->load_waiters.front());
          state->load_waiters.pop_front();
          if (waiter.deferred) {
            load_waiters.push_back(waiter.deferred);
          }
        }
        if (state->load_waiters.empty()) {
          state->load_failed = true;
          NotifyFrameChange(state);
          frame_waiters.swap(state->frame_waiters);
        }
      }
      has_error_handler = state->error_handler_ref != nullptr;
      dispatcher = state->dispatcher;
    }
    if (!dispatcher) {
      return;
    }
    std::string level_string = base::LynxError::GetLevelString(level);
    std::string load_error =
        "Lynx render error " + std::to_string(error_code) + ": " + message;
    dispatcher->Post([state, level_string = std::move(level_string), error_code,
                      message, fix_suggestion, custom_info, is_logbox_only,
                      load_error = std::move(load_error),
                      load_waiters = std::move(load_waiters),
                      frame_waiters = std::move(frame_waiters),
                      has_error_handler]() mutable {
      napi_env env = state->env;
      RejectWaiters(env, std::move(load_waiters), load_error);
      RejectWaiters(env, std::move(frame_waiters), load_error);
      if (!has_error_handler) {
        return;
      }
      napi_value handler = nullptr;
      if (napi_get_reference_value(env, state->error_handler_ref, &handler) !=
              napi_ok ||
          !handler) {
        return;
      }

      napi_value global = nullptr;
      napi_get_global(env, &global);
      napi_value args[6] = {nullptr, nullptr, nullptr,
                            nullptr, nullptr, nullptr};
      napi_create_string_utf8(env, level_string.c_str(), level_string.size(),
                              &args[0]);
      napi_create_int32(env, error_code, &args[1]);
      napi_create_string_utf8(env, message.c_str(), message.size(), &args[2]);
      napi_create_string_utf8(env, fix_suggestion.c_str(),
                              fix_suggestion.size(), &args[3]);
      napi_create_object(env, &args[4]);
      for (const auto& item : custom_info) {
        napi_value value = nullptr;
        napi_create_string_utf8(env, item.second.c_str(), item.second.size(),
                                &value);
        napi_set_named_property(env, args[4], item.first.c_str(), value);
      }
      napi_get_boolean(env, is_logbox_only, &args[5]);
      napi_value result = nullptr;
      napi_call_function(env, global, handler, 6, args, &result);
    });
  }

 private:
  static bool IsLoadTemplateError(int32_t error_code, bool is_logbox_only) {
    return !is_logbox_only &&
           (error_code == error::E_APP_BUNDLE_LOAD_RENDER_FAILED ||
            error_code == error::E_APP_BUNDLE_LOAD_PARSE_FAILED ||
            error_code == error::E_APP_BUNDLE_VERIFY_INVALID_SIGNATURE);
  }

  std::weak_ptr<ViewState> state_;
  base::LynxEntityId view_id_ = base::kUnavailableLynxEntityId;
  std::function<void()> on_reload_;
  std::function<void()> on_session_refresh_;
};

struct ResourceCallbackData {
  std::shared_ptr<pub::resource::LynxResourceResponse> response;
  std::atomic_bool completed{false};
};

bool CompleteResourceCallbackWithError(ResourceCallbackData* callback_data,
                                       const std::string& message) {
  if (!callback_data || !callback_data->response ||
      callback_data->completed.exchange(true)) {
    return false;
  }
  auto response = callback_data->response;
  CompleteResponseWithError(response, message);
  callback_data->response.reset();
  return true;
}

bool CompleteResourceCallbackWithData(ResourceCallbackData* callback_data,
                                      std::vector<uint8_t> bytes) {
  if (!callback_data || !callback_data->response ||
      callback_data->completed.exchange(true)) {
    return false;
  }
  auto response = callback_data->response;
  CompleteResponseWithData(response, std::move(bytes));
  callback_data->response.reset();
  return true;
}

void ResourceCallbackFinalize(napi_env, void* finalize_data, void*) {
  auto* callback_data = static_cast<ResourceCallbackData*>(finalize_data);
  CompleteResourceCallbackWithError(callback_data,
                                    "resource fetch callback was released");
  delete callback_data;
}

napi_value ResourceFetchCallback(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value args[2] = {nullptr, nullptr};
  void* data = nullptr;
  napi_get_cb_info(env, info, &argc, args, nullptr, &data);
  auto* callback_data = static_cast<ResourceCallbackData*>(data);
  if (!callback_data || !callback_data->response ||
      callback_data->completed.load()) {
    return GetUndefined(env);
  }

  napi_valuetype error_type = napi_undefined;
  if (argc > 0 && args[0]) {
    napi_typeof(env, args[0], &error_type);
  }
  if (error_type != napi_undefined && error_type != napi_null) {
    std::string message = "resource fetch failed";
    napi_value message_value = nullptr;
    if (napi_get_named_property(env, args[0], "message", &message_value) ==
        napi_ok) {
      std::string error_message = GetString(env, message_value);
      if (!error_message.empty()) {
        message = error_message;
      }
    }
    CompleteResourceCallbackWithError(callback_data, message);
    return GetUndefined(env);
  }

  if (argc < 2 || !args[1]) {
    CompleteResourceCallbackWithError(callback_data,
                                      "resource fetch returned empty data");
    return GetUndefined(env);
  }

  std::vector<uint8_t> bytes;
  if (!CopyBytesFromValue(env, args[1], &bytes)) {
    CompleteResourceCallbackWithError(
        callback_data, "resource fetch returned non-binary data");
    return GetUndefined(env);
  }
  CompleteResourceCallbackWithData(callback_data, std::move(bytes));
  return GetUndefined(env);
}

class HeadlessResourceFetcher final : public pub::LynxGenericResourceFetcher {
 public:
  HeadlessResourceFetcher(std::weak_ptr<ViewState> state,
                          std::string resources_path,
                          std::vector<std::string> resource_root_paths)
      : state_(std::move(state)),
        resources_path_(std::move(resources_path)),
        resource_root_paths_(std::move(resource_root_paths)) {}

  void SetBaseUrl(std::string base_url) {
    std::lock_guard<std::mutex> lock(base_url_mutex_);
    base_url_ = std::move(base_url);
  }

  std::string InterceptUrl(const std::string& origin_url,
                           bool should_decode) override {
    (void)should_decode;
    std::string base_url;
    {
      std::lock_guard<std::mutex> lock(base_url_mutex_);
      base_url = base_url_;
    }
    return ResolveResourceUrl(origin_url, base_url);
  }

  void FetchResource(
      std::shared_ptr<pub::resource::LynxResourceRequest> request,
      std::shared_ptr<pub::resource::LynxResourceResponse> response) override {
    std::string url = request->GetUrl() ? request->GetUrl() : "";
    const std::string original_url = url;
    lynx_resource_type_e type = request->GetType();
    if (type == kLynxResourceTypeLynxCoreJS ||
        url.find("lynx_core.js") != std::string::npos) {
      auto data = ReadFile(resources_path_ + "/lynx_core.js");
      if (data.empty()) {
        CompleteResponseWithError(response,
                                  "failed to read resources/lynx_core.js");
      } else {
        CompleteResponseWithData(response, std::move(data));
      }
      return;
    }

    {
      std::lock_guard<std::mutex> lock(base_url_mutex_);
      url = ResolveResourceUrl(url, base_url_);
    }

    auto local_data = ReadLocalResource(original_url, resource_root_paths_);
    if (!local_data.empty()) {
      CompleteResponseWithData(response, std::move(local_data));
      return;
    }

    auto state = state_.lock();
    JsDispatcher* dispatcher = nullptr;
    {
      if (!state) {
        CompleteResponseWithError(response, "resource fetcher is unavailable");
        return;
      }
      std::lock_guard<std::mutex> lock(state->mutex);
      if (state->destroyed || !state->dispatcher ||
          !state->resource_fetcher_ref) {
        CompleteResponseWithError(response, "resource fetcher is unavailable");
        return;
      }
      dispatcher = state->dispatcher;
    }

    dispatcher->Post([state, response, url = std::move(url), type]() mutable {
      napi_env env = state->env;
      napi_value fetcher = nullptr;
      if (napi_get_reference_value(env, state->resource_fetcher_ref,
                                   &fetcher) != napi_ok ||
          !fetcher) {
        CompleteResponseWithError(response,
                                  "resource fetcher reference is invalid");
        return;
      }

      napi_value global = nullptr;
      napi_get_global(env, &global);
      napi_value args[3] = {nullptr, nullptr, nullptr};
      napi_create_string_utf8(env, url.c_str(), url.size(), &args[0]);
      napi_create_int32(env, static_cast<int32_t>(type), &args[1]);
      auto* callback_data = new ResourceCallbackData{response};
      napi_status callback_status =
          napi_create_function(env, "resourceCallback", NAPI_AUTO_LENGTH,
                               ResourceFetchCallback, callback_data, &args[2]);
      if (callback_status != napi_ok ||
          napi_add_finalizer(env, args[2], callback_data,
                             ResourceCallbackFinalize, nullptr,
                             nullptr) != napi_ok) {
        CompleteResourceCallbackWithError(
            callback_data, "failed to create resource fetch callback");
        delete callback_data;
        return;
      }

      napi_value result = nullptr;
      napi_status status =
          napi_call_function(env, global, fetcher, 3, args, &result);
      if (status != napi_ok) {
        bool exception_pending = false;
        napi_is_exception_pending(env, &exception_pending);
        if (exception_pending) {
          napi_value ignored = nullptr;
          napi_get_and_clear_last_exception(env, &ignored);
        }
        CompleteResourceCallbackWithError(callback_data,
                                          "resource fetcher call failed");
      }
    });
  }

  void FetchResourcePath(
      std::shared_ptr<pub::resource::LynxResourceRequest> request,
      std::shared_ptr<pub::resource::LynxResourceResponse> response) override {
    FetchResource(std::move(request), std::move(response));
  }

 private:
  std::weak_ptr<ViewState> state_;
  std::string resources_path_;
  std::vector<std::string> resource_root_paths_;
  std::mutex base_url_mutex_;
  std::string base_url_;
};

class HeadlessLynxViewNode final : public clay::FrameObserver,
                                   public clay::BaseImageView::Listener {
 public:
  HeadlessLynxViewNode(napi_env env, std::string resources_path,
                       std::optional<double> width,
                       std::optional<double> height, double device_pixel_ratio,
                       napi_value resource_fetcher,
                       std::vector<std::string> resource_root_paths,
                       std::string group_name = "", bool windowed = false,
                       WindowedLynxViewOptions window_options = {},
                       bool enable_js_runtime = true)
      : env_(env),
        resources_path_(std::move(resources_path)),
        resource_root_paths_(std::move(resource_root_paths)),
        group_name_(std::move(group_name)),
        enable_js_runtime_(enable_js_runtime),
        width_(width.value_or(kDefaultScreenWidth)),
        height_(height.value_or(kDefaultScreenHeight)),
        device_pixel_ratio_(device_pixel_ratio),
        auto_width_(!width),
        auto_height_(!height),
        windowed_(windowed),
        window_options_(std::move(window_options)) {
    GetNodeDevToolState().Initialize(false);
    if (window_options_.width <= 0) {
      window_options_.width = width_;
    }
    if (window_options_.height <= 0) {
      window_options_.height = height_;
    }
    if (window_options_.device_pixel_ratio <= 0) {
      window_options_.device_pixel_ratio = device_pixel_ratio_;
    }
    dispatcher_ = JsDispatcher::Create(env);
    state_ = std::make_shared<ViewState>();
    state_->env = env;
    state_->dispatcher = dispatcher_;
    if (IsFunction(env, resource_fetcher)) {
      napi_create_reference(env, resource_fetcher, 1,
                            &state_->resource_fetcher_ref);
    }
  }

  ~HeadlessLynxViewNode() { Destroy(DestroyReason::kFinalizer); }

  static napi_value Init(napi_env env, napi_value exports) {
    FmlMessageLoopPump::Init(env);

    napi_property_descriptor properties[] = {
        {"_loadTemplate", nullptr, LoadTemplate, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_cancelTemplateFetch", nullptr, CancelTemplateFetch, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"_updateData", nullptr, UpdateData, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_updateGlobalProps", nullptr, UpdateGlobalProps, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"_invokeCDPFromSDK", nullptr, InvokeCDPFromSDK, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"_evaluateScript", nullptr, EvaluateScript, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_sendGlobalEvent", nullptr, SendGlobalEvent, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"_sendTouchEvent", nullptr, SendTouchEvent, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_setErrorHandler", nullptr, SetErrorHandler, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"_setFrameListener", nullptr, SetFrameListener, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"_frameStatus", nullptr, FrameStatus, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_getAllTimingInfo", nullptr, GetAllTimingInfo, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"_waitForFrame", nullptr, WaitForFrame, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_forceFrame", nullptr, ForceFrame, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_captureFrame", nullptr, CaptureFrame, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_getViewId", nullptr, GetViewId, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_destroy", nullptr, DestroyMethod, nullptr, nullptr, nullptr,
         napi_default, nullptr},
    };

    napi_value cons = nullptr;
    napi_define_class(env, "HeadlessLynxViewNative", NAPI_AUTO_LENGTH, New,
                      nullptr, sizeof(properties) / sizeof(properties[0]),
                      properties, &cons);
    napi_set_named_property(env, exports, "HeadlessLynxViewNative", cons);

    napi_property_descriptor windowed_properties[] = {
        {"_loadTemplate", nullptr, LoadTemplate, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_cancelTemplateFetch", nullptr, CancelTemplateFetch, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"_updateData", nullptr, UpdateData, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_updateGlobalProps", nullptr, UpdateGlobalProps, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"_invokeCDPFromSDK", nullptr, InvokeCDPFromSDK, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"_setErrorHandler", nullptr, SetErrorHandler, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"_waitForFrame", nullptr, WaitForFrame, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_forceFrame", nullptr, ForceFrame, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_captureFrame", nullptr, CaptureFrame, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_show", nullptr, ShowWindow, nullptr, nullptr, nullptr, napi_default,
         nullptr},
        {"_close", nullptr, CloseWindow, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_waitUntilClosed", nullptr, WaitUntilClosed, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"_click", nullptr, ClickWindow, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_typeText", nullptr, TypeTextWindow, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_pressKey", nullptr, PressKeyWindow, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_getViewId", nullptr, GetViewId, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"_destroy", nullptr, DestroyMethod, nullptr, nullptr, nullptr,
         napi_default, nullptr},
    };

    napi_value windowed_cons = nullptr;
    napi_define_class(
        env, "WindowedLynxViewNative", NAPI_AUTO_LENGTH, NewWindowed, nullptr,
        sizeof(windowed_properties) / sizeof(windowed_properties[0]),
        windowed_properties, &windowed_cons);
    napi_set_named_property(env, exports, "WindowedLynxViewNative",
                            windowed_cons);
    return exports;
  }

 private:
  static HeadlessLynxViewNode* Unwrap(napi_env env, napi_value js_this) {
    HeadlessLynxViewNode* obj = nullptr;
    napi_unwrap(env, js_this, reinterpret_cast<void**>(&obj));
    return obj;
  }

  static napi_value New(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 13;
    napi_value args[13] = {};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

    if (argc < 5) {
      ThrowError(env, "HeadlessLynxViewNative requires constructor arguments");
      return nullptr;
    }

    std::optional<double> width;
    std::optional<double> height;
    double dpr = 0;
    if (!GetDimension(env, args[1], &width) ||
        !GetDimension(env, args[2], &height) ||
        !GetDouble(env, args[3], &dpr) || !std::isfinite(dpr) || dpr <= 0) {
      ThrowError(env, "invalid viewport options");
      return nullptr;
    }

    auto* obj = new HeadlessLynxViewNode(
        env, GetString(env, args[0]), width, height, dpr, args[4],
        argc > 5 ? GetStringArray(env, args[5]) : std::vector<std::string>{},
        argc > 6 ? GetString(env, args[6]) : "", false, {},
        argc > 7 ? GetBool(env, args[7], true) : true);
    if (argc > 11) GetDouble(env, args[11], &obj->max_width_);
    if (argc > 12) GetDouble(env, args[12], &obj->max_height_);
    obj->RegisterNativeModules(args[8], args[9],
                               argc > 10 ? args[10] : args[9]);
    obj->BuildView();
    napi_wrap(
        env, js_this, obj,
        [](napi_env, void* data, void*) {
          delete static_cast<HeadlessLynxViewNode*>(data);
        },
        nullptr, nullptr);
    return js_this;
  }

  static napi_value NewWindowed(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 8;
    napi_value args[8] = {nullptr, nullptr, nullptr, nullptr,
                          nullptr, nullptr, nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);

    if (argc < 5) {
      ThrowError(env, "WindowedLynxViewNative requires constructor arguments");
      return nullptr;
    }

    double width = 0;
    double height = 0;
    double dpr = 0;
    if (!GetDouble(env, args[1], &width) || !GetDouble(env, args[2], &height) ||
        !GetDouble(env, args[3], &dpr)) {
      ThrowError(env, "invalid viewport options");
      return nullptr;
    }

    WindowedLynxViewOptions window_options;
    window_options.width = width;
    window_options.height = height;
    window_options.device_pixel_ratio = dpr;
    window_options.title = argc > 5 ? GetString(env, args[5]) : "";
    window_options.resizable = argc > 6 ? GetBool(env, args[6], true) : true;
    window_options.visible = argc > 7 ? GetBool(env, args[7], true) : true;

    auto* obj = new HeadlessLynxViewNode(env, GetString(env, args[0]), width,
                                         height, dpr, args[4], {}, "", true,
                                         std::move(window_options));
    obj->BuildView();
    if (!obj->window_host_) {
      delete obj;
      ThrowError(env, "WindowedLynxView is only supported on macOS");
      return nullptr;
    }
    napi_wrap(
        env, js_this, obj,
        [](napi_env, void* data, void*) {
          delete static_cast<HeadlessLynxViewNode*>(data);
        },
        nullptr, nullptr);
    return js_this;
  }

  static napi_value LoadTemplate(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 8;
    napi_value args[8] = {};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      napi_value promise = nullptr;
      napi_deferred deferred = nullptr;
      napi_create_promise(env, &deferred, &promise);
      napi_reject_deferred(env, deferred,
                           CreateError(env, "view is destroyed"));
      return promise;
    }

    std::vector<uint8_t> bytes;
    if (argc < 2 || !CopyBytesFromValue(env, args[1], &bytes)) {
      napi_value promise = nullptr;
      napi_deferred deferred = nullptr;
      napi_create_promise(env, &deferred, &promise);
      napi_reject_deferred(env, deferred,
                           CreateError(env, "template must be binary data"));
      return promise;
    }
    napi_value promise = nullptr;
    napi_deferred deferred = nullptr;
    napi_create_promise(env, &deferred, &promise);
    TemplateLoadRequest request;
    request.url = GetString(env, args[0]);
    request.initial_data = GetString(env, args[2]);
    request.global_props = GetString(env, args[3]);
    request.processor = GetString(env, args[4]);
    request.read_only = GetBool(env, args[5]);
    request.enable_recycle_template_bundle = GetBool(env, args[6]);
    request.deferred = deferred;
    if (argc < 8 ||
        napi_get_value_int64(env, args[7], &request.id) != napi_ok ||
        request.id <= 0) {
      request.id = --obj->next_untracked_template_load_id_;
    }
    obj->PerformLoadTemplate(std::move(request), std::move(bytes), false);
    return promise;
  }

  static napi_value CancelTemplateFetch(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 2;
    napi_value args[2] = {};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    int64_t id = 0;
    if (obj && !obj->destroyed_ && argc == 2 &&
        napi_get_value_int64(env, args[0], &id) == napi_ok) {
      if (auto deferred = obj->TakeTemplateFetchWaiter(id)) {
        napi_reject_deferred(env, deferred, args[1]);
      } else if (auto deferred = obj->CancelSubmittedLoadWaiter(id)) {
        napi_reject_deferred(env, deferred, args[1]);
      }
    }
    return GetUndefined(env);
  }

  static napi_value UpdateData(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 4;
    napi_value args[4] = {nullptr, nullptr, nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    std::string data = argc > 0 ? GetString(env, args[0]) : "";
    if (data.empty()) {
      ThrowError(env, "update data must not be empty");
      return nullptr;
    }
    std::string global_props = argc > 1 ? GetString(env, args[1]) : "";
    std::string processor = argc > 2 ? GetString(env, args[2]) : "";
    bool read_only = argc > 3 ? GetBool(env, args[3]) : false;
    obj->PerformUpdateData(std::move(data), std::move(global_props),
                           std::move(processor), read_only, false);
    return GetUndefined(env);
  }

  static HeadlessLynxViewNode* LiveView(napi_env env, napi_callback_info info,
                                        napi_value* arg = nullptr) {
    napi_value self;
    size_t argc = arg ? 1 : 0;
    napi_get_cb_info(env, info, &argc, arg, &self, nullptr);
    auto* view = Unwrap(env, self);
    if (view && !view->destroyed_ && view->NativeView()) return view;
    ThrowError(env, "view is destroyed");
    return nullptr;
  }

  static napi_value GetAllTimingInfo(napi_env env, napi_callback_info info) {
    auto* view = LiveView(env, info);
    if (!view) return nullptr;
    const auto json = lepus::lepusValueToString(
        view->TemplateRenderer()->GetAllTimingInfo(), false, true);
    napi_value result;
    napi_create_string_utf8(env, json.c_str(), json.size(), &result);
    return result;
  }

  static napi_value GetViewId(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_ || !obj->NativeView()) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    std::string id = std::to_string(obj->TemplateRenderer()->GetViewId());
    napi_value result = nullptr;
    napi_create_string_utf8(env, id.c_str(), id.size(), &result);
    return result;
  }

  static napi_value UpdateGlobalProps(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 1;
    napi_value args[1] = {nullptr};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    std::string global_props = argc > 0 ? GetString(env, args[0]) : "";
    if (global_props.empty()) {
      ThrowError(env, "global props must not be empty");
      return nullptr;
    }
    obj->PerformUpdateData("", std::move(global_props), "", false, false);
    return GetUndefined(env);
  }

  static napi_value InvokeCDPFromSDK(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 1;
    napi_value args[1] = {nullptr};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    napi_value promise = nullptr;
    napi_deferred deferred = nullptr;
    napi_create_promise(env, &deferred, &promise);
    if (!obj || obj->destroyed_) {
      napi_reject_deferred(env, deferred,
                           CreateError(env, "view is destroyed"));
      return promise;
    }
#if ENABLE_INSPECTOR
    if (!GetNodeDevToolState().IsEnabled()) {
      napi_reject_deferred(env, deferred,
                           CreateError(env, "DevTools are disabled"));
      return promise;
    }
    std::string cdp_msg = argc > 0 ? GetString(env, args[0]) : "";
    if (!GetDispatcher(obj->state_)) {
      napi_reject_deferred(env, deferred,
                           CreateError(env, "JS dispatcher is unavailable"));
      return promise;
    }
    {
      std::lock_guard<std::mutex> lock(obj->state_->mutex);
      obj->state_->cdp_waiters.push_back(deferred);
    }
    std::weak_ptr<ViewState> weak_state = obj->state_;
    obj->TemplateRenderer()->InvokeCDPFromSDK(
        cdp_msg, [weak_state, deferred](const std::string& response) {
          auto state = weak_state.lock();
          if (!state) {
            return;
          }
          JsDispatcher* dispatcher = nullptr;
          {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->destroyed) {
              return;
            }
            dispatcher = state->dispatcher;
          }
          if (!dispatcher) {
            return;
          }
          dispatcher->Post([state, deferred, response]() {
            {
              std::lock_guard<std::mutex> lock(state->mutex);
              auto it = std::find(state->cdp_waiters.begin(),
                                  state->cdp_waiters.end(), deferred);
              if (it == state->cdp_waiters.end()) {
                return;
              }
              state->cdp_waiters.erase(it);
            }
            napi_env env = state->env;
            napi_value result = nullptr;
            napi_create_string_utf8(env, response.c_str(), response.size(),
                                    &result);
            napi_resolve_deferred(env, deferred, result);
          });
        });
#else
    napi_reject_deferred(env, deferred,
                         CreateError(env, "inspector is not enabled"));
#endif
    return promise;
  }

  static napi_value EvaluateScript(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 2;
    napi_value args[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    std::string url = argc > 0 ? GetString(env, args[0]) : "";
    std::string script = argc > 1 ? GetString(env, args[1]) : "";
    if (url.empty() || script.empty()) {
      ThrowError(env, "evaluateScript requires a URL and script");
      return nullptr;
    }
    auto runtime_proxy = obj->TemplateRenderer()->GetRuntimeProxy();
    if (!runtime_proxy) {
      ThrowError(env, "Lynx runtime is unavailable");
      return nullptr;
    }
    runtime_proxy->EvaluateScript(url, std::move(script), -1);
    return GetUndefined(env);
  }

  static napi_value SendGlobalEvent(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 2;
    napi_value args[2] = {};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    std::string name = argc > 0 ? GetString(env, args[0]) : "";
    if (name.empty()) {
      ThrowError(env, "sendGlobalEvent requires an event name");
      return nullptr;
    }
    std::string params = argc > 1 ? GetString(env, args[1]) : "";
    lynx_view_send_global_event(obj->NativeView(), name.c_str(),
                                params.empty() ? "[]" : params.c_str());
    return GetUndefined(env);
  }

  static napi_value SendTouchEvent(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 2;
    napi_value args[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    std::string name = argc > 0 ? GetString(env, args[0]) : "";
    double tag = 0;
    if (argc > 1) {
      GetDouble(env, args[1], &tag);
    }
    lynx_view_send_touch_event(obj->NativeView(), name.c_str(),
                               static_cast<int32_t>(tag), 0, 0, 0, 0, 0, 0);
    return GetUndefined(env);
  }

  static napi_value SetErrorHandler(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 1;
    napi_value args[1] = {nullptr};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    if (obj->state_->error_handler_ref) {
      napi_delete_reference(env, obj->state_->error_handler_ref);
      obj->state_->error_handler_ref = nullptr;
    }
    if (argc > 0 && IsFunction(env, args[0])) {
      napi_create_reference(env, args[0], 1, &obj->state_->error_handler_ref);
    }
    return GetUndefined(env);
  }

  static napi_value SetFrameListener(napi_env env, napi_callback_info info) {
    napi_value listener = nullptr;
    auto* obj = LiveView(env, info, &listener);
    if (!obj) return nullptr;
    const bool watching = IsFunction(env, listener);
    {
      std::lock_guard<std::mutex> lock(obj->state_->mutex);
      auto& ref = obj->state_->frame_listener;
      if (ref) napi_delete_reference(env, ref);
      ref = nullptr;
      if (watching) napi_create_reference(env, listener, 1, &ref);
    }
    // Keep the observer until teardown to drain queued paints.
    auto* page = watching ? obj->GetPageView() : nullptr;
    if (page && !obj->AutoSizeEnabled())
      page->GetViewContext()->SetFrameObserver(obj);
    return GetUndefined(env);
  }

  struct WatchedImage {
    fml::WeakPtr<clay::BaseView> view;
    std::string failed_source;
  };
  std::unordered_map<clay::BaseImageView*, WatchedImage> images_;

  void OnImageLoadSuccess(clay::BaseImageView* image, int, int) override {
    images_.at(image).failed_source.clear();
  }

  void OnImageDecodedSuccess(clay::BaseImageView*) override {}

  void OnImageLoadError(clay::BaseImageView* image,
                        const std::string&) override {
    images_.at(image).failed_source = image->GetSource();
    // A failed download may never schedule a paint.
    std::lock_guard<std::mutex> lock(state_->mutex);
    NotifyFrameChange(state_);
  }

  void BeginFrameLoad() {
    ClearImageListeners();
    fixed_needs_paint_ = false;
    std::lock_guard<std::mutex> lock(state_->mutex);
    ++state_->load_generation;
    state_->load_start_ms = base::CurrentSystemTimeMilliseconds();
    state_->timing_flags.clear();
    state_->load_failed = false;
    NotifyFrameChange(state_);
  }

  void ClearImageListeners() {
    for (auto& [image, watch] : images_) {
      if (watch.view) image->SetImageLoadListener(nullptr);
    }
    images_.clear();
  }

  void CollectImages(clay::PageView* page, Json::Value* result) {
    for (auto it = images_.begin(); it != images_.end();) {
      it = it->second.view ? std::next(it) : images_.erase(it);
    }
    const clay::FloatRect viewport(0, 0, page->Width(), page->Height());
    std::vector<clay::BaseView*> views(page->GetChildren());
    while (!views.empty()) {
      auto* view = views.back();
      views.pop_back();
      if (!view || !view->attach_to_tree() || !view->Visible() ||
          view->Opacity() <= 0)
        continue;
      const auto& children = view->GetChildren();
      views.insert(views.end(), children.begin(), children.end());
      if (!view->Is<clay::BaseImageView>()) continue;
      auto* image = static_cast<clay::BaseImageView*>(view);
      // Internal children such as video posters have their own listener.
      if (image->IsSVG() || image->GetName() != "image" ||
          page->GetViewContext()->FindViewByViewId(image->id()) != image)
        continue;
      auto& watch = images_[image];
      if (!watch.view) {
        watch.view = image->GetWeakPtr();
        image->SetImageLoadListener(this);
      }
      if (!result) continue;
      const auto source = image->GetSource();
      if (source.empty() ||
          (view->Width() > 0 && view->Height() > 0 &&
           !viewport.Intersects(view->BoundsRelativeTo(nullptr))))
        continue;
      // HasContent can include a placeholder or a retained previous source.
      auto* render = static_cast<clay::RenderImage*>(image->render_object());
      auto* resource = render->GetImage();
      if (resource && render->HasContent() && resource->GetImage() &&
          clay::url::TrimUrl(source) ==
              clay::url::TrimUrl(resource->GetImage()->GetUrl()))
        continue;
      (*result)[watch.failed_source == source ? "failed" : "pending"].append(
          "image#" + std::to_string(view->id()));
    }
  }

  static napi_value FrameStatus(napi_env env, napi_callback_info info) {
    napi_value flag = nullptr;
    auto* obj = LiveView(env, info, &flag);
    if (!obj) return nullptr;
    const auto timing_flag = GetString(env, flag);
    if (const char* error = obj->SyncFrameSize(true)) {
      ThrowError(env, error);
      return nullptr;
    }
    // Fence early updates once the initial raster has presented.
    if (obj->fixed_needs_paint_) obj->RequestTrackedPaint();
    Json::Value result(Json::objectValue);
    auto* page = obj->GetPageView();
    if (!page || !page->HasMeaningfulLayout()) {
      result["pending"].append("layout");
    } else {
      if (page->HasPendingFrameChanges()) result["pending"].append("paint");
      obj->CollectImages(page, &result);
    }
    {
      const auto& state = obj->state_;
      std::lock_guard<std::mutex> lock(state->mutex);
      result["generation"] = static_cast<double>(state->load_generation);
      result["frameId"] = static_cast<double>(state->frame_id);
      result["visualId"] = static_cast<double>(state->visual_id);
      const auto& flags = state->timing_flags;
      result["actualFmpObserved"] =
          flags.count(tasm::timing::kLynxTimingActualFMPFlag) != 0;
      result["timingFlagObserved"] = flags.count(timing_flag) != 0;
      result["loadFailed"] = state->load_failed;
      if (obj->fixed_needs_paint_ || !state->load_waiters.empty() ||
          !state->has_frame ||
          state->presented_paint != state->requested_paint) {
        result["pending"].append("present");
      }
    }
    const auto json = Json::FastWriter().write(result);
    napi_value value;
    napi_create_string_utf8(env, json.c_str(), json.size(), &value);
    return value;
  }

  static napi_value WaitForFrame(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    napi_value promise = nullptr;
    napi_deferred deferred = nullptr;
    napi_create_promise(env, &deferred, &promise);
    if (!obj || obj->destroyed_) {
      napi_reject_deferred(env, deferred,
                           CreateError(env, "view is destroyed"));
      return promise;
    }

    if (const char* error = obj->SyncFrameSize(/*wait_for_paint=*/true)) {
      napi_reject_deferred(env, deferred, CreateError(env, error));
      return promise;
    }
    bool has_frame = false;
    {
      std::lock_guard<std::mutex> lock(obj->state_->mutex);
      has_frame = obj->state_->has_frame;
      if (!has_frame) {
        obj->state_->frame_waiters.push_back(deferred);
      }
    }
    if (has_frame) {
      napi_resolve_deferred(env, deferred, GetUndefined(env));
    }
    return promise;
  }

  static napi_value ForceFrame(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    obj->ForceRenderFrame();
    return GetUndefined(env);
  }

  static napi_value CaptureFrame(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 2;
    napi_value args[2] = {};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    double generation = 0;
    const bool tracked = argc > 1 && GetDouble(env, args[1], &generation);
    uint64_t frame_id = 0;
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }

    if (const char* error = obj->SyncFrameSize()) {
      ThrowError(env, error);
      return nullptr;
    }
    int width = 0;
    int height = 0;
    LayoutSize layout;
    std::vector<uint8_t> frame;
    {
      std::lock_guard<std::mutex> lock(obj->state_->mutex);
      if (tracked && (!obj->state_->has_frame ||
                      generation != obj->state_->load_generation)) {
        return GetUndefined(env);
      }
      frame_id = obj->state_->frame_id;
      if (!obj->state_->has_frame || obj->state_->rgba_frame.empty()) {
        ThrowError(env, "no frame has been rendered");
        return nullptr;
      }
      width = obj->state_->frame_width;
      height = obj->state_->frame_height;
      layout = obj->state_->frame_layout;
      frame = obj->state_->rgba_frame;
    }

    napi_value result = nullptr;
    napi_create_object(env, &result);
    napi_value width_value = nullptr;
    napi_value height_value = nullptr;
    napi_value data_value = nullptr;
    napi_create_int32(env, width, &width_value);
    napi_create_int32(env, height, &height_value);
    napi_create_buffer_copy(env, frame.size(), frame.data(), nullptr,
                            &data_value);
    napi_set_named_property(env, result, "width", width_value);
    napi_set_named_property(env, result, "height", height_value);
    napi_set_named_property(env, result, "data", data_value);
    if (tracked) {
      napi_value id;
      napi_create_double(env, frame_id, &id);
      napi_set_named_property(env, result, "frameId", id);
    }
    if (argc && GetBool(env, args[0])) {
      napi_value size = nullptr;
      napi_create_object(env, &size);
      napi_create_double(env, layout.width, &width_value);
      napi_create_double(env, layout.height, &height_value);
      napi_set_named_property(env, size, "width", width_value);
      napi_set_named_property(env, size, "height", height_value);
      napi_set_named_property(env, result, "layoutSize", size);
    }
    return result;
  }

  static napi_value ShowWindow(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    if (!obj->windowed_ || !obj->window_host_) {
      ThrowError(env, "WindowedLynxView is only supported on macOS");
      return nullptr;
    }
    if (!obj->window_host_->Show()) {
      ThrowError(env, "failed to show WindowedLynxView");
      return nullptr;
    }
    return GetUndefined(env);
  }

  static napi_value CloseWindow(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    if (obj->window_host_) {
      obj->window_host_->Close();
      obj->NotifyWindowClosedFromHost();
    }
    return GetUndefined(env);
  }

  static napi_value WaitUntilClosed(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    napi_value promise = nullptr;
    napi_deferred deferred = nullptr;
    napi_create_promise(env, &deferred, &promise);
    if (!obj || obj->destroyed_) {
      napi_reject_deferred(env, deferred,
                           CreateError(env, "view is destroyed"));
      return promise;
    }
    if (!obj->windowed_ || !obj->window_host_) {
      napi_reject_deferred(
          env, deferred,
          CreateError(env, "WindowedLynxView is only supported on macOS"));
      return promise;
    }

    bool closed = false;
    {
      std::lock_guard<std::mutex> lock(obj->state_->mutex);
      closed = obj->state_->window_closed ||
               (obj->window_host_ && obj->window_host_->IsClosed());
      if (!closed) {
        obj->state_->close_waiters.push_back(deferred);
      }
    }
    if (closed) {
      napi_resolve_deferred(env, deferred, GetUndefined(env));
    }
    return promise;
  }

  static napi_value ClickWindow(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 2;
    napi_value args[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    if (!obj->windowed_ || !obj->window_host_) {
      ThrowError(env, "WindowedLynxView is only supported on macOS");
      return nullptr;
    }
    double x = 0;
    double y = 0;
    if (argc < 2 || !GetDouble(env, args[0], &x) ||
        !GetDouble(env, args[1], &y)) {
      ThrowError(env, "click requires x and y");
      return nullptr;
    }
    obj->window_host_->Click(x, y);
    return GetUndefined(env);
  }

  static napi_value TypeTextWindow(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 1;
    napi_value args[1] = {nullptr};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    if (!obj->windowed_ || !obj->window_host_) {
      ThrowError(env, "WindowedLynxView is only supported on macOS");
      return nullptr;
    }
    if (argc < 1 || !IsString(env, args[0])) {
      ThrowError(env, "typeText requires text");
      return nullptr;
    }
    std::string text = GetString(env, args[0]);
    obj->window_host_->TypeText(text);
    return GetUndefined(env);
  }

  static napi_value PressKeyWindow(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    size_t argc = 1;
    napi_value args[1] = {nullptr};
    napi_get_cb_info(env, info, &argc, args, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (!obj || obj->destroyed_) {
      ThrowError(env, "view is destroyed");
      return nullptr;
    }
    if (!obj->windowed_ || !obj->window_host_) {
      ThrowError(env, "WindowedLynxView is only supported on macOS");
      return nullptr;
    }
    std::string key = argc > 0 ? GetString(env, args[0]) : "";
    if (!IsSupportedWindowedKeyboardKey(key)) {
      ThrowError(env, "pressKey received an unsupported key");
      return nullptr;
    }
    obj->window_host_->PressKey(key);
    return GetUndefined(env);
  }

  static napi_value DestroyMethod(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
    auto* obj = Unwrap(env, js_this);
    if (obj && IsInvokingMtsModule(obj->native_module_bridge_)) {
      // A host method may destroy its own view. Keep the wrapper alive until
      // the current render stack has unwound, and discard any further calls.
      napi_ref keep_alive = nullptr;
      if (napi_create_reference(env, js_this, 1, &keep_alive) != napi_ok) {
        ThrowError(env, "Cannot defer view destruction");
        return nullptr;
      }
      ResetNativeModuleBridge(obj->native_module_bridge_);
      obj->dispatcher_->Post([obj, env, keep_alive] {
        obj->Destroy(DestroyReason::kExplicit);
        napi_delete_reference(env, keep_alive);
      });
    } else if (obj) {
      obj->Destroy(DestroyReason::kExplicit);
    }
    return GetUndefined(env);
  }

  void SendPointerEventFromHost(const lynx_pointer_event_t& event) {
    if (!dispatcher_) {
      return;
    }
    dispatcher_->Post([this, event]() mutable {
      if (destroyed_ || !renderer_) {
        return;
      }
      lynx_pointer_event_t event_copy = event;
      renderer_->SendPointerEvent(&event_copy);
    });
  }

  void SendKeyEventFromHost(const WindowedKeyEvent& event) {
    if (!dispatcher_) {
      return;
    }
    dispatcher_->Post([this, event]() mutable {
      if (destroyed_ || !renderer_) {
        return;
      }
      lynx_key_event_t event_copy = event.event;
      event_copy.character =
          event.character.empty() ? nullptr : event.character.c_str();
      renderer_->SendKeyEvent(&event_copy);
    });
  }

  void UpdateWindowMetricsFromHost(double width, double height,
                                   double device_pixel_ratio) {
    if (!dispatcher_) {
      return;
    }
    dispatcher_->Post([this, width, height, device_pixel_ratio]() {
      if (destroyed_ || !view_) {
        return;
      }
      width_ = width;
      height_ = height;
      device_pixel_ratio_ = device_pixel_ratio;
      InvalidateFrame();
      view_->UpdateScreenMetrics(static_cast<float>(width_),
                                 static_cast<float>(height_),
                                 static_cast<float>(device_pixel_ratio_));
      view_->SetFrame(0, 0, static_cast<float>(width_),
                      static_cast<float>(height_));
    });
  }

  void NotifyWindowClosedFromHost() {
    if (!state_) {
      return;
    }
    std::vector<napi_deferred> close_waiters;
    JsDispatcher* dispatcher = nullptr;
    {
      std::lock_guard<std::mutex> lock(state_->mutex);
      if (state_->window_closed) {
        return;
      }
      state_->window_closed = true;
      dispatcher = state_->dispatcher;
      close_waiters.swap(state_->close_waiters);
    }
    if (!dispatcher || close_waiters.empty()) {
      return;
    }
    dispatcher->Post(
        [env = env_, close_waiters = std::move(close_waiters)]() mutable {
          ResolveWaiters(env, std::move(close_waiters));
        });
  }

  void RegisterNativeModules(napi_value modules, napi_value bts_methods,
                             napi_value mts_methods) {
    if (!dispatcher_) return;
    native_module_bridge_ = CreateNativeModuleBridge(
        env_, modules, bts_methods, mts_methods,
        [dispatcher = dispatcher_]() {
          return dispatcher->RunsOnCurrentThread();
        },
        [dispatcher = dispatcher_](std::function<void()> task) {
          dispatcher->Post(std::move(task));
        });
  }

  void BuildView() {
    lynx_windowless_renderer_type_e renderer_type = kRendererTypeSoftware;
    if (windowed_) {
      window_host_ = NodeLynxWindowHost::Create(
          dispatcher_ ? dispatcher_->Loop() : nullptr, window_options_,
          [this](const lynx_pointer_event_t& event) {
            SendPointerEventFromHost(event);
          },
          [this](const WindowedKeyEvent& event) {
            SendKeyEventFromHost(event);
          },
          [this](double width, double height, double device_pixel_ratio) {
            UpdateWindowMetricsFromHost(width, height, device_pixel_ratio);
          },
          [this]() { NotifyWindowClosedFromHost(); });
      // Keep the visible AppKit host backed by Metal, but use the software
      // windowless renderer as the frame source. The current accelerated Metal
      // CAPI path does not consistently call OnAcceleratedPresent, which leaves
      // waitForFrame and screenshot automation without a frame to observe.
      renderer_ = std::make_shared<NodeLynxRenderer>(
          state_, renderer_type,
          [this](const lynx_accelerated_paint_info_t& paint_info) {
            return window_host_ && window_host_->PresentFrame(paint_info);
          },
          [this](const uint8_t* rgba, int width, int height) {
            return window_host_ &&
                   window_host_->PresentPixels(rgba, width, height);
          },
          [this](bool show) {
            if (window_host_) {
              window_host_->SetTextInputActive(show);
            }
          },
          [this](float x, float y, float width, float height) {
            if (window_host_) {
              window_host_->UpdateCaretPosition(x, y, width, height);
            }
          },
          [this](float x, float y, float width, float height) {
            if (window_host_) {
              window_host_->SetMarkedTextRect(x, y, width, height);
            }
          });
    } else {
      renderer_ = std::make_shared<NodeLynxRenderer>(state_, renderer_type);
    }
    state_->renderer = renderer_;
    client_ = std::make_shared<HeadlessClient>(state_);
    fetcher_ = std::make_shared<HeadlessResourceFetcher>(
        state_, resources_path_, resource_root_paths_);

    pub::LynxView::Builder builder;
    builder.SetEnableJSRuntime(enable_js_runtime_);
    builder.SetScreenSize(static_cast<float>(width_),
                          static_cast<float>(height_),
                          static_cast<float>(device_pixel_ratio_));
    // Cap the initial surface without changing the reference screen used
    // for layout. Even a subpixel limit needs one physical pixel.
    const auto initial_size = [this](double size, double limit) {
      if (limit <= 0) return size;
      return std::min(size, std::max(limit, 1.0 / device_pixel_ratio_));
    };
    const LayoutSize frame{initial_size(width_, max_width_),
                           initial_size(height_, max_height_)};
    state_->target_layout = frame;
    builder.SetFrame(0, 0, static_cast<float>(frame.width),
                     static_cast<float>(frame.height));
    builder.SetWindowlessRenderer(renderer_);
    builder.SetGenericResourceFetcher(fetcher_);
    if (!group_name_.empty()) {
      group_ = GetOrCreateSharedGroup(group_name_);
      builder.SetLynxGroup(group_);
    }
    if (native_module_bridge_) {
      module_view_ = std::make_unique<HostModuleView>(builder.Impl(),
                                                      native_module_bridge_);
    } else {
      view_ = builder.Build();
    }
    auto* view = NativeView();
    if (!view || !view->lynx_template_renderer) {
      Destroy(DestroyReason::kFinalizer);
      ThrowError(env_, "failed to create LynxView");
      return;
    }
    auto proxy = std::make_unique<HeadlessEventSimulationProxy>(
        [this]() { return device_pixel_ratio_; },
        [this](const lynx_pointer_event_t& event) {
          SendPointerEventFromHost(event);
        });
    if (view_) {
      view_->SetEventSimulationProxy(std::move(proxy));
    } else {
      TemplateRenderer()->SetTemplateRendererEventSimulationProxy(
          std::move(proxy));
    }
    auto* page = GetPageView();
    if (page) {
      // The Skia headless path does not resolve lazy texture-backed images, so
      // software windowless rendering must use raster image resources.
      page->SetUseTextureBackend(renderer_type != kRendererTypeSoftware);
    }
    if (AutoSizeEnabled()) {
      if (!page || !page->GetViewContext()) {
        Destroy(DestroyReason::kFinalizer);
        ThrowError(env_, "automatic sizing requires a page view");
        return;
      }
      // Keep the reference screen independent of the layout constraints.
      const auto mode = [](bool fit, double limit) {
        if (!fit) return tasm::layout::Definite;
        return limit > 0 ? tasm::layout::AtMost : tasm::layout::Indefinite;
      };
      TemplateRenderer()->UpdateViewport(
          max_width_ > 0 ? max_width_ : width_, mode(auto_width_, max_width_),
          max_height_ > 0 ? max_height_ : height_,
          mode(auto_height_, max_height_), false);
      page->GetViewContext()->SetFrameObserver(this);
    }
    lynx_view_add_client(view, client_->Impl());
    const base::LynxEntityId view_id = TemplateRenderer()->GetViewId();
    if (NodeHostScript::IsInstalled()) {
      host_script_target_ =
          std::make_shared<ViewHostScriptTarget>(this, view_id);
      RefreshHostScriptSessionId();
    }
    std::weak_ptr<ViewHostScriptTarget> weak_target = host_script_target_;
    template_client_ = std::make_unique<HeadlessTemplateClient>(
        state_, view_id,
        [this]() { ResetNativeModuleBridge(native_module_bridge_); },
        [weak_target]() {
          if (auto target = weak_target.lock()) {
            target->RefreshSessionId();
          }
        });
    if (!windowed_ && page) {
      // Observe image failures even when waiting starts after load.
      template_client_->observe_images = [this]() {
        if (auto* page = GetPageView()) CollectImages(page, nullptr);
      };
    }
    // Register before LynxViewClients so reload cancels in-flight bridge waits
    // before LynxViewClients::OnReloadTemplate calls Reset(true).
    auto* view_clients = view->lynx_view_clients.get();
    if (view_clients) {
      TemplateRenderer()->RemoveClient(view_clients);
    }
    TemplateRenderer()->AddClient(template_client_.get());
    if (view_clients) {
      TemplateRenderer()->AddClient(view_clients);
    }
    lynx_view_enter_foreground(view);
    if (NodeHostScript::IsInstalled()) {
      NodeHostScript::RegisterView(host_script_target_);
    }
  }

  struct TemplateLoadRequest {
    std::string url;
    std::string initial_data;
    std::string global_props;
    std::string processor;
    bool read_only = false;
    bool enable_recycle_template_bundle = false;
    napi_deferred deferred = nullptr;
    int64_t id = 0;
    uint64_t seq = 0;
  };

  class ViewHostScriptTarget final : public NodeHostScriptViewTarget {
   public:
    ViewHostScriptTarget(HeadlessLynxViewNode* node, base::LynxEntityId view_id)
        : node_(node), view_id_(view_id) {}

    void Invalidate() { node_ = nullptr; }

    void RefreshSessionId() {
      if (!node_ || node_->destroyed_ || !node_->NativeView()) {
        return;
      }
      debug_router_session_id_.store(
          node_->TemplateRenderer()->GetDevtoolSessionId(),
          std::memory_order_release);
    }

    base::LynxEntityId GetViewId() const override { return view_id_; }

    int32_t GetDebugRouterSessionId() const override {
      return debug_router_session_id_.load(std::memory_order_acquire);
    }

    void LoadTemplateFromHostScript(std::string url, std::vector<uint8_t> bytes,
                                    std::string initial_data,
                                    std::string global_props,
                                    std::string processor,
                                    bool read_only) override {
      if (!node_ || node_->destroyed_ || !node_->NativeView()) {
        return;
      }
      node_->PerformLoadTemplate(
          {std::move(url), std::move(initial_data), std::move(global_props),
           std::move(processor), read_only},
          std::move(bytes), true);
    }

    void LoadUrlFromHostScript(std::string url, std::string initial_data,
                               std::string global_props) override {
      if (!node_ || node_->destroyed_ || !node_->NativeView()) {
        return;
      }
      node_->PerformLoadTemplate({std::move(url), std::move(initial_data),
                                  std::move(global_props), ""},
                                 {}, true, true);
    }

    HeadlessLynxViewNode* GetLiveView() const {
      return node_ && !node_->destroyed_ && node_->NativeView() ? node_
                                                                : nullptr;
    }

    void UpdateMetaDataFromHostScript(std::string update_data,
                                      std::string global_props) override {
      if (!node_ || node_->destroyed_ || !node_->NativeView()) {
        return;
      }
      node_->PerformUpdateData(std::move(update_data), std::move(global_props),
                               "", false, true);
    }

    void ReloadTemplateFromHostScript(std::string data,
                                      std::string global_props) override {
      if (!node_ || node_->destroyed_ || !node_->NativeView()) {
        return;
      }
      auto template_data = MakeTemplateData(data);
      if (!global_props.empty()) {
        node_->global_props_ = MakeTemplateData(global_props);
      }
      node_->BeginFrameLoad();
      node_->InvalidateFrame();
      node_->RequestTrackedPaint();
      node_->TemplateRenderer()->ReloadTemplate(
          template_data ? template_data->Impl()->template_data : nullptr,
          nullptr,
          node_->global_props_
              ? node_->global_props_->Impl()->template_data->GetValue()
              : lepus::Value());
    }

    void SendGlobalEventFromHostScript(std::string name,
                                       std::string params_json) override {
      if (!node_ || node_->destroyed_ || !node_->NativeView()) {
        return;
      }
      auto params = lepus::jsonValueTolepusValue(params_json.c_str());
      node_->TemplateRenderer()->SendGlobalEvent(name, params);
    }

    void UpdateViewportFromHostScript(int32_t width_spec, int32_t height_spec,
                                      bool need_layout) override {
      if (!node_ || node_->destroyed_ || !node_->NativeView()) {
        return;
      }
      NodeHostScript::BeforeUpdateViewport(view_id_, width_spec, height_spec);
      const int width_mode = (static_cast<uint32_t>(width_spec) >> 30) & 0x3;
      const int height_mode = (static_cast<uint32_t>(height_spec) >> 30) & 0x3;
      const float dpr = node_->device_pixel_ratio_ > 0
                            ? static_cast<float>(node_->device_pixel_ratio_)
                            : 1.0f;
      const int width_pixels = static_cast<uint32_t>(width_spec) & 0x3fffffff;
      const int height_pixels = static_cast<uint32_t>(height_spec) & 0x3fffffff;
      const float width = static_cast<float>(width_pixels) / dpr;
      const float height = static_cast<float>(height_pixels) / dpr;
      const bool exact_width = width_mode == 1 && width_pixels > 0;
      const bool exact_height = height_mode == 1 && height_pixels > 0;
      const float current_width = static_cast<float>(node_->width_);
      const float current_height = static_cast<float>(node_->height_);
      const float surface_width =
          exact_width ? LogicalSurfaceSize(width_pixels, dpr) : current_width;
      const float surface_height = exact_height
                                       ? LogicalSurfaceSize(height_pixels, dpr)
                                       : current_height;
      if (current_width != surface_width || current_height != surface_height) {
        const int frame_width =
            exact_width ? width_pixels : static_cast<int>(current_width * dpr);
        const int frame_height = exact_height
                                     ? height_pixels
                                     : static_cast<int>(current_height * dpr);
        node_->width_ = surface_width;
        node_->height_ = surface_height;
        node_->InvalidateFrame(frame_width, frame_height);
        if (auto* native_view = node_->NativeView();
            native_view && native_view->lynx_ui_renderer) {
          native_view->lynx_ui_renderer->SetFrame(0.f, 0.f, surface_width,
                                                  surface_height);
        }
      }
      node_->TemplateRenderer()->UpdateViewport(width, width_mode, height,
                                                height_mode, need_layout);
    }

   private:
    HeadlessLynxViewNode* node_ = nullptr;
    base::LynxEntityId view_id_ = base::kUnavailableLynxEntityId;
    std::atomic<int32_t> debug_router_session_id_{0};
  };

  void RefreshHostScriptSessionId() {
    if (host_script_target_) {
      host_script_target_->RefreshSessionId();
    }
  }

  void InvalidateFrame(int expected_width = 0, int expected_height = 0) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->target_layout = {width_, height_};
    state_->expected_frame_width = expected_width;
    state_->expected_frame_height = expected_height;
    state_->has_frame = false;
    state_->rgba_frame.clear();
  }

  void PerformLoadTemplate(TemplateLoadRequest request,
                           std::vector<uint8_t> bytes, bool from_script,
                           bool from_url = false) {
    request.seq = ++latest_template_load_seq_;
    BeginFrameLoad();
    if (host_script_target_) {
      const auto outcome = NodeHostScript::BeforeLoadTemplate(
          TemplateRenderer()->GetViewId(), request.url, bytes,
          request.initial_data, request.global_props, from_script);
      if (outcome.fetch_url || (from_url && bytes.empty())) {
        FetchTemplate(std::move(request));
        return;
      }
    }
    SubmitTemplate(std::move(request), std::move(bytes));
  }

  void SubmitTemplate(TemplateLoadRequest request, std::vector<uint8_t> bytes) {
    if (request.seq != latest_template_load_seq_) {
      if (request.deferred) {
        napi_reject_deferred(
            env_, request.deferred,
            CreateError(env_, "Template load was superseded by a newer load"));
      }
      return;
    }
    {
      std::lock_guard<std::mutex> lock(state_->mutex);
      state_->active_load_seq = request.seq;
      state_->load_waiters.push_back(
          PendingLoadWaiter{request.seq, request.id, request.deferred});
      state_->has_frame = false;
      state_->rgba_frame.clear();
    }
    if (NodeHostScript::IsInstalled()) {
      NodeHostScript::UpdateViewUrl(TemplateRenderer()->GetViewId(),
                                    request.url);
    }
    if (fetcher_) {
      fetcher_->SetBaseUrl(request.url);
    }
    auto initial_template_data = MakeTemplateData(
        request.initial_data, request.processor, request.read_only);
    if (!request.global_props.empty()) {
      global_props_ = MakeTemplateData(request.global_props);
      TemplateRenderer()->UpdateGlobalProps(
          global_props_->Impl()->template_data->GetValue());
    }
    if (AutoSizeEnabled()) RequestTrackedPaint();
    TemplateRenderer()->LoadTemplate(
        request.url, std::move(bytes), nullptr,
        initial_template_data ? initial_template_data->Impl()->template_data
                              : nullptr,
        request.enable_recycle_template_bundle);
    RefreshHostScriptSessionId();
  }

  void PerformUpdateData(std::string data, std::string global_props,
                         std::string processor, bool read_only,
                         bool from_script) {
    if (NodeHostScript::IsInstalled()) {
      NodeHostScript::BeforeUpdateMetaData(TemplateRenderer()->GetViewId(),
                                           data, global_props, from_script);
    }
    if (!global_props.empty()) {
      global_props_ = MakeTemplateData(global_props);
    }
    if (!data.empty()) {
      auto update_data = MakeTemplateData(data, processor, read_only);
      TemplateRenderer()->UpdateMetaData(
          update_data->Impl()->template_data,
          global_props_ ? global_props_->Impl()->template_data->GetValue()
                        : lepus::Value());
    } else if (!global_props.empty() && global_props_) {
      TemplateRenderer()->UpdateGlobalProps(
          global_props_->Impl()->template_data->GetValue());
    }
    RequestTrackedPaint();
  }

  struct LoadUrlFetchData {
    std::weak_ptr<ViewHostScriptTarget> target;
    TemplateLoadRequest request;
    bool completed = false;
  };

  napi_deferred TakeTemplateFetchWaiter(int64_t id) {
    auto entry = template_fetch_waiters_.extract(id);
    return entry.empty() ? nullptr : entry.mapped();
  }

  napi_deferred CancelSubmittedLoadWaiter(int64_t id) {
    if (!state_) {
      return nullptr;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    for (auto& waiter : state_->load_waiters) {
      if (waiter.request_id == id && waiter.deferred) {
        return std::exchange(waiter.deferred, nullptr);
      }
    }
    return nullptr;
  }

  void FailTemplateFetch(const TemplateLoadRequest& request,
                         const std::string& reason) {
    std::string message =
        "Failed to fetch template " + request.url + ": " + reason;
    if (request.deferred) {
      napi_reject_deferred(env_, request.deferred, CreateError(env_, message));
    }
    template_client_->ReportError(static_cast<int>(base::LynxErrorLevel::Error),
                                  error::E_APP_BUNDLE_LOAD_BAD_RESPONSE,
                                  message, "", {}, false, "", false);
  }

  static void CompleteTemplateFetch(LoadUrlFetchData& fetch,
                                    std::vector<uint8_t> bytes,
                                    const std::string& error_message) {
    if (std::exchange(fetch.completed, true)) {
      return;
    }
    auto target = fetch.target.lock();
    auto* view = target ? target->GetLiveView() : nullptr;
    if (!view) {
      return;
    }
    if (fetch.request.deferred &&
        !view->TakeTemplateFetchWaiter(fetch.request.id)) {
      return;
    }
    if (!error_message.empty()) {
      view->FailTemplateFetch(fetch.request, error_message);
      return;
    }
    if (fetch.request.seq != view->latest_template_load_seq_) {
      if (fetch.request.deferred) {
        napi_reject_deferred(
            view->env_, fetch.request.deferred,
            CreateError(view->env_,
                        "Template load was superseded by a newer load"));
      }
      return;
    }
    view->SubmitTemplate(std::move(fetch.request), std::move(bytes));
  }

  static napi_value HostScriptLoadUrlCallback(napi_env env,
                                              napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] = {nullptr, nullptr};
    void* data = nullptr;
    napi_get_cb_info(env, info, &argc, args, nullptr, &data);
    auto* fetch = static_cast<LoadUrlFetchData*>(data);
    if (!fetch || fetch->completed) {
      return GetUndefined(env);
    }
    if (argc > 0 && !IsNullOrUndefined(env, args[0])) {
      napi_value message = nullptr;
      std::string reason = GetString(env, args[0]);
      const auto status =
          napi_get_named_property(env, args[0], "message", &message);
      if (status == napi_ok) {
        std::string error_message = GetString(env, message);
        if (!error_message.empty()) {
          reason = std::move(error_message);
        }
      } else if (status == napi_pending_exception) {
        napi_value ignored = nullptr;
        napi_get_and_clear_last_exception(env, &ignored);
      }
      CompleteTemplateFetch(*fetch, {},
                            reason.empty() ? "download failed" : reason);
      return GetUndefined(env);
    }
    std::vector<uint8_t> bytes;
    if (argc < 2 || !args[1] || !CopyBytesFromValue(env, args[1], &bytes) ||
        bytes.empty()) {
      CompleteTemplateFetch(*fetch, {}, "empty or invalid template response");
      return GetUndefined(env);
    }
    CompleteTemplateFetch(*fetch, std::move(bytes), "");
    return GetUndefined(env);
  }

  void FetchTemplate(TemplateLoadRequest request) {
    if (request.deferred) {
      template_fetch_waiters_.emplace(request.id, request.deferred);
    }

    // Host Script UI commands can run from the libuv timer without a Node-API
    // handle scope. The dispatcher opens one before invoking the fetcher.
    std::weak_ptr<ViewHostScriptTarget> target = host_script_target_;
    dispatcher_->Post(
        [target = std::move(target), request = std::move(request)]() mutable {
          auto live_target = target.lock();
          if (auto* view = live_target ? live_target->GetLiveView() : nullptr) {
            view->StartTemplateFetch(std::move(target), std::move(request));
          }
        });
  }

  void StartTemplateFetch(std::weak_ptr<ViewHostScriptTarget> target,
                          TemplateLoadRequest request) {
    if (request.deferred && !template_fetch_waiters_.count(request.id)) {
      return;
    }
    if (request.seq != latest_template_load_seq_) {
      if (request.deferred && TakeTemplateFetchWaiter(request.id)) {
        napi_reject_deferred(
            env_, request.deferred,
            CreateError(env_, "Template load was superseded by a newer load"));
      }
      return;
    }
    auto fetch = std::make_unique<LoadUrlFetchData>(
        LoadUrlFetchData{std::move(target), std::move(request)});
    if (fetch->request.url.empty()) {
      CompleteTemplateFetch(*fetch, {}, "template URL is empty");
      return;
    }
    napi_env env = env_;
    napi_value fetcher = nullptr;
    if (!state_->resource_fetcher_ref ||
        napi_get_reference_value(env, state_->resource_fetcher_ref, &fetcher) !=
            napi_ok ||
        !fetcher) {
      CompleteTemplateFetch(*fetch, {}, "template fetcher is unavailable");
      return;
    }
    napi_value cb = nullptr;
    if (napi_create_function(env, "hsrLoadUrlCallback", NAPI_AUTO_LENGTH,
                             HostScriptLoadUrlCallback, fetch.get(),
                             &cb) != napi_ok ||
        napi_add_finalizer(
            env, cb, fetch.get(),
            [](napi_env, void* ptr, void*) {
              delete static_cast<LoadUrlFetchData*>(ptr);
            },
            nullptr, nullptr) != napi_ok) {
      CompleteTemplateFetch(*fetch, {},
                            "failed to create template fetch callback");
      return;
    }
    auto* fetch_data = fetch.release();
    napi_value global = nullptr;
    napi_get_global(env, &global);
    napi_value args[3] = {nullptr, nullptr, cb};
    const auto& url = fetch_data->request.url;
    napi_create_string_utf8(env, url.c_str(), url.size(), &args[0]);
    napi_create_int32(env, static_cast<int32_t>(kLynxResourceTypeTemplate),
                      &args[1]);
    napi_value ignored = nullptr;
    if (napi_call_function(env, global, fetcher, 3, args, &ignored) !=
        napi_ok) {
      bool pending = false;
      napi_is_exception_pending(env, &pending);
      if (pending) {
        napi_value err = nullptr;
        napi_get_and_clear_last_exception(env, &err);
      }
      CompleteTemplateFetch(*fetch_data, {},
                            "template fetcher threw an exception");
    }
  }

  clay::PageView* GetPageView() {
    auto* view = NativeView();
    if (!view || !view->lynx_ui_renderer) {
      return nullptr;
    }
    auto* ui_delegate = view->lynx_ui_renderer->GetUIDelegate();
    auto* clay_delegate = static_cast<tasm::UIDelegateClay*>(ui_delegate);
    auto* context = clay_delegate ? clay_delegate->GetViewContext() : nullptr;
    return context ? context->GetPageView() : nullptr;
  }

  bool AutoSizeEnabled() const { return auto_width_ || auto_height_; }

  void RequestTrackedPaint() {
    if (auto* page = GetPageView()) {
      {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (!AutoSizeEnabled() &&
            (!state_->frame_listener || !state_->has_frame)) {
          fixed_needs_paint_ = true;
          return;
        }
        fixed_needs_paint_ = false;
        ++state_->requested_paint;
        if (AutoSizeEnabled()) state_->has_frame = false;
      }
      // Changes can affect the pixels without changing the layout.
      page->RequestPaintBase();
      page->RequestPaint();
    }
  }

  void OnBeginFrame() override {
    if (const char* error = SyncFrameSize(/*wait_for_paint=*/true)) {
      client_->OnReceivedError(kLocalErrorCode, error);
      return;
    }
    auto* page = GetPageView();
    if (!page || !page->HasMeaningfulLayout()) return;
    uint64_t paint;
    {
      std::lock_guard<std::mutex> lock(state_->mutex);
      if (!AutoSizeEnabled() && state_->frame_listener &&
          page->HasPendingFrameChanges()) {
        ++state_->requested_paint;
      }
      paint = state_->requested_paint;
    }
    // Place a marker ahead of this frame on the raster queue so an older
    // present cannot satisfy an update with the same dimensions.
    if (paint != queued_paint_) {
      queued_paint_ = paint;
      page->GetTaskRunners().GetRasterTaskRunner()->PostTask(
          [state = state_, paint]() {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->raster_paint = paint;
          });
    }
  }

  const char* SyncFrameSize(bool wait_for_paint = false) {
    auto* page = AutoSizeEnabled() ? GetPageView() : nullptr;
    if (!page || !page->HasMeaningfulLayout()) {
      return nullptr;
    }
    constexpr auto kUnboundedSize =
        starlight::DefaultLayoutStyle::kDefaultMaxSize;
    if (auto_width_ && page->Width() >= kUnboundedSize) {
      return "layout has no intrinsic width; set a numeric width";
    }
    if (auto_height_ && page->Height() >= kUnboundedSize) {
      return "layout has no intrinsic height; set a numeric height";
    }
    const auto& metrics = page->GetViewportMetrics();
    const auto pixels = [&metrics](double logical) {
      const double value = std::round(logical * metrics.device_pixel_ratio);
      return std::isfinite(value) ? std::max(1.0, value) : 0.0;
    };
    const auto bounded = [](double measured, double limit) {
      return limit > 0 ? std::min(measured, limit) : measured;
    };
    const LayoutSize layout{
        auto_width_ ? bounded(page->Width(), max_width_) : width_,
        auto_height_ ? bounded(page->Height(), max_height_) : height_};
    const double width =
        auto_width_ ? pixels(layout.width) : metrics.physical_width;
    const double height =
        auto_height_ ? pixels(layout.height) : metrics.physical_height;
    if (width <= 0 || height <= 0 || width * height > kMaxAutoSizePixels) {
      return "auto-sized frames must fit within 33,554,432 physical pixels";
    }
    const bool resize =
        metrics.physical_width != width || metrics.physical_height != height;
    // A style change can leave both axes pinned at their limits. Wait for
    // its paint even when the previous frame already has the target size.
    const bool pending = wait_for_paint && page->HasPendingFrameChanges();
    {
      std::lock_guard<std::mutex> lock(state_->mutex);
      state_->target_layout = layout;
      state_->expected_frame_width = static_cast<int>(width);
      state_->expected_frame_height = static_cast<int>(height);
      if (resize || (pending && state_->has_frame)) {
        ++state_->requested_paint;
        state_->has_frame = false;
      }
      if (resize) {
        std::vector<uint8_t>().swap(state_->rgba_frame);
      }
    }
    if (!resize) {
      if (auto_width_ && page->Width() <= 0) {
        page->SetWidth(1 / metrics.device_pixel_ratio);
      }
      if (auto_height_ && page->Height() <= 0) {
        page->SetHeight(1 / metrics.device_pixel_ratio);
      }
      return nullptr;
    }
    auto resized = metrics;
    resized.physical_width = width;
    resized.physical_height = height;
    page->SetViewportMetrics(resized);
    return nullptr;
  }

  void ForceRenderFrame() {
    auto* page_view = GetPageView();
    if (page_view) {
      page_view->RequestPaint();
    }
  }

  void Destroy(DestroyReason reason) {
    if (destroyed_) {
      return;
    }
    destroyed_ = true;
    if (reason == DestroyReason::kExplicit) {
      ScheduleExplicitDestroyGracePeriod(env_);
    }
    if (state_) {
      std::vector<napi_deferred> load_waiters;
      std::vector<napi_deferred> frame_waiters;
      std::vector<napi_deferred> cdp_waiters;
      std::vector<napi_deferred> close_waiters;
      {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->destroyed = true;
        if (auto ref = std::exchange(state_->frame_listener, nullptr))
          napi_delete_reference(env_, ref);
        state_->dispatcher = nullptr;
        for (auto& waiter : state_->load_waiters) {
          if (waiter.deferred) {
            load_waiters.push_back(waiter.deferred);
          }
        }
        state_->load_waiters.clear();
        frame_waiters.swap(state_->frame_waiters);
        cdp_waiters.swap(state_->cdp_waiters);
        close_waiters.swap(state_->close_waiters);
      }
      RejectWaiters(env_, std::move(load_waiters), "view is destroyed");
      RejectWaiters(env_, std::move(frame_waiters), "view is destroyed");
      RejectWaiters(env_, std::move(cdp_waiters), "view is destroyed");
      RejectWaiters(env_, std::move(close_waiters), "view is destroyed");
    }
    if (!template_fetch_waiters_.empty()) {
      napi_value error = CreateError(env_, "view is destroyed");
      for (const auto& entry : template_fetch_waiters_) {
        napi_reject_deferred(env_, entry.second, error);
      }
      template_fetch_waiters_.clear();
    }

    ClearImageListeners();
    DestroyNativeModuleBridge(native_module_bridge_);
    native_module_bridge_.reset();
    if (host_script_target_) {
      const base::LynxEntityId view_id = host_script_target_->GetViewId();
      host_script_target_->Invalidate();
      host_script_target_.reset();
      if (NodeHostScript::IsInstalled()) {
        NodeHostScript::UnregisterView(view_id);
      }
    }
    if (window_host_) {
      window_host_->Close();
    }
    if (NativeView() && template_client_) {
      TemplateRenderer()->RemoveClient(template_client_.get());
    }
    {
      auto* page = GetPageView();
      if (page && page->GetViewContext() &&
          page->GetViewContext()->GetFrameObserver() == this) {
        page->GetViewContext()->SetFrameObserver(nullptr);
      }
    }
    module_view_.reset();
    view_.reset();
    client_.reset();
    template_client_.reset();
    fetcher_.reset();
    renderer_.reset();
    // Releasing the view stops the raster thread and drains its pending frame
    // callbacks. Keep their window host alive until that shutdown completes.
    window_host_.reset();

    if (state_ && state_->resource_fetcher_ref) {
      napi_delete_reference(env_, state_->resource_fetcher_ref);
      state_->resource_fetcher_ref = nullptr;
    }
    if (state_ && state_->error_handler_ref) {
      napi_delete_reference(env_, state_->error_handler_ref);
      state_->error_handler_ref = nullptr;
    }
    if (dispatcher_) {
      dispatcher_->Dispose();
      dispatcher_ = nullptr;
    }
  }

  lynx_view_t* NativeView() {
    if (module_view_) return &module_view_->view;
    return view_ ? view_->Impl() : nullptr;
  }

  embedder::LynxTemplateRenderer* TemplateRenderer() {
    return NativeView()->lynx_template_renderer.get();
  }

  napi_env env_ = nullptr;
  std::string resources_path_;
  std::vector<std::string> resource_root_paths_;
  std::string group_name_;
  bool enable_js_runtime_;
  double width_ = 0;
  double height_ = 0;
  double device_pixel_ratio_ = 1;
  bool auto_width_ = false;
  bool auto_height_ = false;
  double max_width_ = 0;
  double max_height_ = 0;
  bool fixed_needs_paint_ = false;
  uint64_t queued_paint_ = 0;
  bool windowed_ = false;
  WindowedLynxViewOptions window_options_;
  bool destroyed_ = false;
  // Redirects and their JavaScript timeout callbacks run on the Node thread.
  std::unordered_map<int64_t, napi_deferred> template_fetch_waiters_;
  int64_t next_untracked_template_load_id_ = 0;
  uint64_t latest_template_load_seq_ = 0;
  JsDispatcher* dispatcher_ = nullptr;
  std::shared_ptr<ViewState> state_;
  std::shared_ptr<NativeModuleBridgeState> native_module_bridge_;
  std::shared_ptr<NodeLynxRenderer> renderer_;
  std::shared_ptr<HeadlessClient> client_;
  std::unique_ptr<HeadlessTemplateClient> template_client_;
  std::shared_ptr<HeadlessResourceFetcher> fetcher_;
  std::unique_ptr<NodeLynxWindowHost> window_host_;
  std::unique_ptr<pub::LynxView> view_;
  std::unique_ptr<HostModuleView> module_view_;
  std::shared_ptr<pub::LynxGroup> group_;
  std::shared_ptr<pub::LynxTemplateData> global_props_;
  std::shared_ptr<ViewHostScriptTarget> host_script_target_;
};

class LynxEnvNode {
 public:
  static napi_value Init(napi_env env, napi_value exports) {
    napi_property_descriptor properties[] = {
        {"startTrace", nullptr, StartTrace, nullptr, nullptr, nullptr,
         napi_static, nullptr},
        {"stopTrace", nullptr, StopTrace, nullptr, nullptr, nullptr,
         napi_static, nullptr},
        {"setDevtoolSwitch", nullptr, SetDevtoolSwitch, nullptr, nullptr,
         nullptr, napi_static, nullptr},
        {"setLogLevel", nullptr, SetLogLevel, nullptr, nullptr, nullptr,
         napi_static, nullptr},
        {"setAppInfo", nullptr, SetAppInfo, nullptr, nullptr, nullptr,
         napi_static, nullptr},
        {"connectDevtools", nullptr, ConnectDevtools, nullptr, nullptr, nullptr,
         napi_static, nullptr},
        {"setOpenCardCallback", nullptr, SetOpenCardCallback, nullptr, nullptr,
         nullptr, napi_static, nullptr},
        {"setClosePageCallback", nullptr, SetClosePageCallback, nullptr,
         nullptr, nullptr, napi_static, nullptr},
    };
    napi_value cons = nullptr;
    napi_define_class(env, "LynxEnv", NAPI_AUTO_LENGTH, Constructor, nullptr,
                      sizeof(properties) / sizeof(properties[0]), properties,
                      &cons);
    napi_set_named_property(env, exports, "LynxEnv", cons);
    napi_value init_global_env = nullptr;
    napi_add_env_cleanup_hook(env, CleanupNodeTrace, env);
    napi_create_function(env, "initGlobalEnv", NAPI_AUTO_LENGTH, InitGlobalEnv,
                         nullptr, &init_global_env);
    napi_set_named_property(env, exports, "initGlobalEnv", init_global_env);
    return exports;
  }

 private:
  static napi_value Constructor(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
    return js_this;
  }

  static napi_value InitGlobalEnv(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] = {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    const bool enabled = GetBool(env, args[0]);
    if (GetNodeDevToolState().Initialize(
            enabled, ReadAppInfo(env, args[1], args[2])) != enabled) {
      ThrowError(env, "Set enableDevtool before the first Lynx initialization");
      return nullptr;
    }
    FmlMessageLoopPump::Init(env);
    return GetUndefined(env);
  }

  static napi_value StartTrace(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value arg = nullptr;
    napi_get_cb_info(env, info, &argc, &arg, nullptr, nullptr);
    return StartNodeTrace(env, GetString(env, arg));
  }

  static napi_value StopTrace(napi_env env, napi_callback_info) {
    return StopNodeTrace(env);
  }

  static napi_value SetDevtoolSwitch(napi_env env, napi_callback_info info) {
#if ENABLE_INSPECTOR
    size_t argc = 2;
    napi_value args[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string key = argc > 0 ? GetString(env, args[0]) : "";
    bool value = argc > 1 ? GetBool(env, args[1]) : false;
    embedder::DevToolEnvEmbedder::GetInstance().SetDevToolSwitch(key, value);
#endif
    return GetUndefined(env);
  }

  static napi_value SetLogLevel(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    double level = -1;
    if (argc == 0 || !GetDouble(env, args[0], &level) ||
        level < LYNX_LOG_VERBOSE || level > kSilentLogLevel ||
        level != static_cast<int>(level)) {
      ThrowError(env, "setLogLevel expects an integer between 0 and 6");
      return GetUndefined(env);
    }
    if (level == kSilentLogLevel) {
      lynx_log_set_minimum_level(LYNX_LOG_FATAL);
      lynx_log_init(DiscardNodeLynxLog);
    } else {
      lynx_log_set_minimum_level(static_cast<lynx_log_level_e>(level));
      lynx_log_init(WriteNodeLynxLog);
    }
    return GetUndefined(env);
  }

  static napi_value SetAppInfo(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] = {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    GetNodeDevToolState().SetAppInfo(ReadAppInfo(env, args[0], args[1]));
    return GetUndefined(env);
  }

  static napi_value ConnectDevtools(napi_env env, napi_callback_info info) {
    if (!GetNodeDevToolState().IsEnabled()) {
      napi_value disabled = nullptr;
      napi_get_boolean(env, false, &disabled);
      return disabled;
    }
    size_t argc = 1;
    napi_value args[1] = {nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string schema = argc > 0 ? GetString(env, args[0]) : "";
    EnsureDebugRouterAppHandlersRegistered();
    napi_value result = nullptr;
    napi_get_boolean(env, lynx_env_connect_devtool(schema.c_str()) != 0,
                     &result);
    return result;
  }

  static napi_value SetOpenCardCallback(napi_env env, napi_callback_info info) {
    if (!GetNodeDevToolState().IsEnabled()) {
      return GetUndefined(env);
    }
    size_t argc = 1;
    napi_value args[1] = {nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (argc == 0 || IsNullOrUndefined(env, args[0])) {
      auto& state = GetDebugRouterCallbackState();
      napi_ref old_ref = nullptr;
      {
        std::lock_guard<std::mutex> lock(state.mutex);
        old_ref = state.open_card_ref;
        state.open_card_ref = nullptr;
      }
      lynx_env_set_open_card_callback(nullptr, nullptr);
      if (old_ref) {
        napi_delete_reference(env, old_ref);
      }
      return GetUndefined(env);
    }
    if (!IsFunction(env, args[0])) {
      ThrowError(env, "setOpenCardCallback expects a function");
      return GetUndefined(env);
    }
    if (!EnsureDebugRouterCallbackRuntime(env)) {
      ThrowError(env, "failed to initialize debug-router callback runtime");
      return GetUndefined(env);
    }
    EnsureDebugRouterAppHandlersRegistered();
    napi_ref new_ref = nullptr;
    if (napi_create_reference(env, args[0], 1, &new_ref) != napi_ok) {
      ThrowError(env, "failed to create open-card callback reference");
      return GetUndefined(env);
    }
    auto& state = GetDebugRouterCallbackState();
    napi_ref old_ref = nullptr;
    {
      std::lock_guard<std::mutex> lock(state.mutex);
      old_ref = state.open_card_ref;
      state.open_card_ref = new_ref;
    }
    lynx_env_set_open_card_callback(HandleDebugRouterOpenCard, nullptr);
    if (old_ref) {
      napi_delete_reference(env, old_ref);
    }
    return GetUndefined(env);
  }

  static napi_value SetClosePageCallback(napi_env env,
                                         napi_callback_info info) {
    if (!GetNodeDevToolState().IsEnabled()) {
      return GetUndefined(env);
    }
    size_t argc = 1;
    napi_value args[1] = {nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (argc == 0 || IsNullOrUndefined(env, args[0])) {
      auto& state = GetDebugRouterCallbackState();
      napi_ref old_ref = nullptr;
      {
        std::lock_guard<std::mutex> lock(state.mutex);
        old_ref = state.close_page_ref;
        state.close_page_ref = nullptr;
      }
      if (old_ref) {
        napi_delete_reference(env, old_ref);
      }
      return GetUndefined(env);
    }
    if (!IsFunction(env, args[0])) {
      ThrowError(env, "setClosePageCallback expects a function");
      return GetUndefined(env);
    }
    if (!EnsureDebugRouterCallbackRuntime(env)) {
      ThrowError(env, "failed to initialize debug-router callback runtime");
      return GetUndefined(env);
    }
    EnsureDebugRouterAppHandlersRegistered();
    napi_ref new_ref = nullptr;
    if (napi_create_reference(env, args[0], 1, &new_ref) != napi_ok) {
      ThrowError(env, "failed to create close-page callback reference");
      return GetUndefined(env);
    }
    auto& state = GetDebugRouterCallbackState();
    napi_ref old_ref = nullptr;
    {
      std::lock_guard<std::mutex> lock(state.mutex);
      old_ref = state.close_page_ref;
      state.close_page_ref = new_ref;
    }
    if (old_ref) {
      napi_delete_reference(env, old_ref);
    }
    return GetUndefined(env);
  }
};

struct HostScriptNodeState {
  napi_env env = nullptr;
  JsDispatcher* dispatcher = nullptr;
  bool cleanup_registered = false;
  std::mutex mutex;
};

HostScriptNodeState& GetHostScriptNodeState() {
  // ProcessRuntime's background threads can finish callbacks during exit.
  static auto* state = new HostScriptNodeState();
  return *state;
}

void CleanupHostScriptNode(void*) {
  auto& state = GetHostScriptNodeState();
  JsDispatcher* dispatcher = nullptr;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    dispatcher = state.dispatcher;
    state.env = nullptr;
    state.dispatcher = nullptr;
    state.cleanup_registered = false;
  }
  if (dispatcher) {
    dispatcher->Dispose();
  }
}

bool EnsureHostScriptNodeRuntime(napi_env env) {
  uv_loop_t* loop = nullptr;
  if (napi_get_uv_event_loop(env, &loop) != napi_ok ||
      loop != uv_default_loop())
    return false;
  FmlMessageLoopPump::Init(env);
  auto& state = GetHostScriptNodeState();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (state.env && state.env != env) return false;
  state.env = env;
  if (!state.dispatcher) {
    state.dispatcher = JsDispatcher::Create(env);
  }
  if (!state.dispatcher) {
    return false;
  }
  if (!state.cleanup_registered) {
    napi_add_env_cleanup_hook(env, CleanupHostScriptNode, nullptr);
    state.cleanup_registered = true;
  }
  return true;
}

class LynxHostScriptNode {
 public:
  static napi_value Init(napi_env env, napi_value exports) {
    napi_property_descriptor properties[] = {
        {"install", nullptr, Install, nullptr, nullptr, nullptr, napi_static,
         nullptr},
        {"isInstalled", nullptr, IsInstalled, nullptr, nullptr, nullptr,
         napi_static, nullptr},
        {"loadScript", nullptr, LoadScript, nullptr, nullptr, nullptr,
         napi_static, nullptr},
        {"evaluate", nullptr, Evaluate, nullptr, nullptr, nullptr, napi_static,
         nullptr},
    };
    napi_value cons = nullptr;
    napi_define_class(env, "LynxHostScript", NAPI_AUTO_LENGTH, Constructor,
                      nullptr, sizeof(properties) / sizeof(properties[0]),
                      properties, &cons);
    napi_set_named_property(env, exports, "LynxHostScript", cons);
    return exports;
  }

 private:
  static napi_value Constructor(napi_env env, napi_callback_info info) {
    napi_value js_this = nullptr;
    napi_get_cb_info(env, info, nullptr, nullptr, &js_this, nullptr);
    return js_this;
  }

  static napi_value Install(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] = {nullptr, nullptr};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (!EnsureHostScriptNodeRuntime(env)) {
      ThrowError(env, "failed to initialize Host Script runtime dispatcher");
      return GetUndefined(env);
    }
    std::string resource_root = argc > 0 ? GetString(env, args[0]) : "";
    NodeHostScript::Install(std::move(resource_root));
    return GetUndefined(env);
  }

  static napi_value IsInstalled(napi_env env, napi_callback_info) {
    napi_value result = nullptr;
    napi_get_boolean(env, NodeHostScript::IsInstalled(), &result);
    return result;
  }

  struct PendingHostScriptCall {
    napi_env env = nullptr;
    JsDispatcher* dispatcher = nullptr;
    napi_deferred deferred = nullptr;
    std::shared_ptr<HostScriptLoadRequest> request;
    std::atomic<bool> settled{false};
    bool is_load = false;
  };

  static bool AttachCancelMethod(napi_env env, napi_value promise,
                                 std::shared_ptr<PendingHostScriptCall> call) {
    using CallHandle = std::shared_ptr<PendingHostScriptCall>;
    auto handle = std::make_unique<CallHandle>(std::move(call));
    napi_value cancel = nullptr;
    if (napi_create_function(env, "cancel", NAPI_AUTO_LENGTH,
                             CancelHostScriptCall, handle.get(),
                             &cancel) != napi_ok ||
        napi_add_finalizer(
            env, cancel, handle.get(),
            [](napi_env, void* data, void*) {
              delete static_cast<CallHandle*>(data);
            },
            nullptr, nullptr) != napi_ok) {
      return false;
    }
    handle.release();
    return napi_set_named_property(env, promise, "cancel", cancel) == napi_ok;
  }

  static napi_value CancelHostScriptCall(napi_env env,
                                         napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {nullptr};
    void* data = nullptr;
    napi_get_cb_info(env, info, &argc, args, nullptr, &data);
    auto* handle = static_cast<std::shared_ptr<PendingHostScriptCall>*>(data);
    const auto& call = *handle;
    bool cancelled = true;
    if (call->is_load) {
      cancelled = call->request->Cancel();
    } else {
      call->request->Cancel();
    }
    if (cancelled && !call->settled.exchange(true)) {
      call->dispatcher->Unref();
      napi_value reason = argc > 0 && !IsNullOrUndefined(env, args[0])
                              ? args[0]
                              : CreateError(env, "RUNTIME_LOAD_CANCELLED");
      napi_reject_deferred(call->env, call->deferred, reason);
    } else if (!call->is_load) {
      cancelled = false;
    }
    napi_value result = nullptr;
    napi_get_boolean(env, cancelled, &result);
    return result;
  }

  static napi_value LoadScript(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value args[4] = {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    napi_value promise = nullptr;
    napi_deferred deferred = nullptr;
    napi_create_promise(env, &deferred, &promise);

    if (!EnsureHostScriptNodeRuntime(env)) {
      napi_reject_deferred(
          env, deferred,
          CreateError(env, "failed to initialize Host Script dispatcher"));
      return promise;
    }
    std::string source = argc > 0 ? GetString(env, args[0]) : "";
    std::string url = argc > 1 ? GetString(env, args[1]) : "";
    double thread_num = 0;
    if (argc > 2 && !IsNullOrUndefined(env, args[2]) &&
        !GetDouble(env, args[2], &thread_num)) {
      napi_reject_deferred(env, deferred, CreateError(env, "INVALID_DOMAIN"));
      return promise;
    }
    const auto thread =
        static_cast<HostScriptThread>(static_cast<int32_t>(thread_num));
    double timeout_ms = 30000;
    if (argc > 3 && (!GetDouble(env, args[3], &timeout_ms) ||
                     !std::isfinite(timeout_ms) || timeout_ms <= 0)) {
      napi_reject_deferred(
          env, deferred,
          CreateError(env, "timeoutMs must be a positive number"));
      return promise;
    }

    JsDispatcher* dispatcher = nullptr;
    {
      auto& state = GetHostScriptNodeState();
      std::lock_guard<std::mutex> lock(state.mutex);
      dispatcher = state.dispatcher;
    }
    if (!dispatcher) {
      napi_reject_deferred(env, deferred,
                           CreateError(env, "HSR runtime is not connected"));
      return promise;
    }
    auto request = std::make_shared<HostScriptLoadRequest>(timeout_ms);
    auto call = std::make_shared<PendingHostScriptCall>();
    call->env = env;
    call->dispatcher = dispatcher;
    call->deferred = deferred;
    call->request = request;
    call->is_load = true;
    if (!AttachCancelMethod(env, promise, call)) {
      napi_reject_deferred(
          env, deferred,
          CreateError(env, "failed to attach Host Script load state"));
      return promise;
    }
    dispatcher->Ref();
    NodeHostScript::LoadScript(
        std::move(source), std::move(url), thread, std::move(request),
        [call = std::move(call)](std::string error) mutable {
          auto& state = GetHostScriptNodeState();
          std::lock_guard<std::mutex> lock(state.mutex);
          auto* target_dispatcher = state.dispatcher;
          auto target_env = state.env;
          if (!target_dispatcher || !target_env) {
            return;
          }
          target_dispatcher->Post([target_dispatcher, target_env,
                                   call = std::move(call),
                                   error = std::move(error)]() {
            if (call->settled.exchange(true)) {
              return;
            }
            target_dispatcher->Unref();
            if (!error.empty()) {
              napi_reject_deferred(target_env, call->deferred,
                                   CreateError(target_env, error));
            } else {
              napi_resolve_deferred(target_env, call->deferred,
                                    GetUndefined(target_env));
            }
          });
        });
    return promise;
  }

  static napi_value Evaluate(napi_env env, napi_callback_info info) {
    size_t argc = 5;
    napi_value args[5] = {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    napi_value promise = nullptr;
    napi_deferred deferred = nullptr;
    napi_create_promise(env, &deferred, &promise);

    if (!EnsureHostScriptNodeRuntime(env)) {
      napi_reject_deferred(
          env, deferred,
          CreateError(env, "failed to initialize Host Script dispatcher"));
      return promise;
    }
    std::string expression = argc > 0 ? GetString(env, args[0]) : "";
    std::string url = argc > 1 ? GetString(env, args[1]) : "";
    double thread_num = 0;
    if (argc > 2 && !IsNullOrUndefined(env, args[2]) &&
        !GetDouble(env, args[2], &thread_num)) {
      napi_reject_deferred(env, deferred, CreateError(env, "INVALID_DOMAIN"));
      return promise;
    }
    const auto thread =
        static_cast<HostScriptThread>(static_cast<int32_t>(thread_num));
    const bool debug = argc > 3 ? GetBool(env, args[3], false) : false;
    double timeout_ms = 30000;
    if (argc > 4 && !IsNullOrUndefined(env, args[4]) &&
        (!GetDouble(env, args[4], &timeout_ms) || !std::isfinite(timeout_ms) ||
         timeout_ms <= 0)) {
      napi_reject_deferred(
          env, deferred,
          CreateError(env, "timeoutMs must be a positive number"));
      return promise;
    }

    JsDispatcher* dispatcher = nullptr;
    {
      auto& state = GetHostScriptNodeState();
      std::lock_guard<std::mutex> lock(state.mutex);
      dispatcher = state.dispatcher;
    }
    if (!dispatcher) {
      napi_reject_deferred(env, deferred,
                           CreateError(env, "HSR runtime is not connected"));
      return promise;
    }
    auto request = std::make_shared<HostScriptLoadRequest>(timeout_ms);
    auto call = std::make_shared<PendingHostScriptCall>();
    call->env = env;
    call->dispatcher = dispatcher;
    call->deferred = deferred;
    call->request = request;
    call->is_load = false;
    if (!AttachCancelMethod(env, promise, call)) {
      napi_reject_deferred(
          env, deferred,
          CreateError(env, "failed to attach Host Script evaluate state"));
      return promise;
    }
    dispatcher->Ref();
    NodeHostScript::Evaluate(
        std::move(expression), std::move(url), thread, debug,
        std::move(request),
        [call = std::move(call)](HostScriptEvalResult eval_result) mutable {
          auto& state = GetHostScriptNodeState();
          std::lock_guard<std::mutex> lock(state.mutex);
          auto* target_dispatcher = state.dispatcher;
          auto target_env = state.env;
          if (!target_dispatcher || !target_env) {
            return;
          }
          target_dispatcher->Post([target_dispatcher, target_env,
                                   call = std::move(call),
                                   eval_result = std::move(eval_result)]() {
            if (call->settled.exchange(true)) {
              return;
            }
            target_dispatcher->Unref();
            if (!eval_result.success) {
              std::string msg = eval_result.error.empty()
                                    ? "Host Script evaluation failed"
                                    : eval_result.error;
              napi_reject_deferred(target_env, call->deferred,
                                   CreateError(target_env, msg));
              return;
            }
            napi_value obj = nullptr;
            napi_create_object(target_env, &obj);
            napi_value has_value = nullptr;
            napi_get_boolean(target_env, eval_result.has_value, &has_value);
            napi_set_named_property(target_env, obj, "hasValue", has_value);
            if (eval_result.has_value) {
              napi_value json_val = nullptr;
              napi_create_string_utf8(target_env,
                                      eval_result.value_json.c_str(),
                                      eval_result.value_json.size(), &json_val);
              napi_set_named_property(target_env, obj, "valueJson", json_val);
            }
            napi_resolve_deferred(target_env, call->deferred, obj);
          });
        });
    return promise;
  }
};

std::string ResolveAddonICUDataPath() {
  Dl_info info{};
  if (dladdr(reinterpret_cast<const void*>(&ResolveAddonICUDataPath), &info) !=
          0 &&
      info.dli_fname && info.dli_fname[0] != '\0') {
    std::error_code error;
    auto addon_path = std::filesystem::canonical(info.dli_fname, error);
    if (error || addon_path.empty()) {
      addon_path = std::filesystem::path(info.dli_fname);
    }
    return (addon_path.parent_path() / "icudtl.dat").string();
  }
  return "";
}

EXTERN_C_START static napi_value Init(napi_env env, napi_value exports) {
  const std::string icu_data_path = ResolveAddonICUDataPath();
  if (!icu_data_path.empty()) {
    lynx_env_set_icu_data_path(icu_data_path.c_str());
  }
  HeadlessLynxViewNode::Init(env, exports);
  LynxEnvNode::Init(env, exports);
  LynxHostScriptNode::Init(env, exports);
  return exports;
}
EXTERN_C_END

static napi_module node_lynx_module = {
    .nm_version = 1,
    .nm_flags = 0,
    .nm_filename = nullptr,
    .nm_register_func = Init,
    .nm_modname = "node_lynx",
    .nm_priv = nullptr,
    .reserved = {nullptr},
};

extern "C" __attribute__((constructor)) void RegisterNodeLynxModule(void) {
  napi_module_register(&node_lynx_module);
}

}  // namespace
}  // namespace node
}  // namespace lynx
