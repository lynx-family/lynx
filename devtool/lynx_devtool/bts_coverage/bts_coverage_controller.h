// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_LYNX_DEVTOOL_BTS_COVERAGE_BTS_COVERAGE_CONTROLLER_H_
#define DEVTOOL_LYNX_DEVTOOL_BTS_COVERAGE_BTS_COVERAGE_CONTROLLER_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "base/include/fml/task_runner.h"
#if ENABLE_INSPECTOR
#include "core/runtime/js/jsi/quickjs/quickjs_bts_coverage.h"
#endif  // ENABLE_INSPECTOR

namespace lynx::devtool {

class BtsCoverageController {
 public:
  struct Status {
    bool recording = false;
    bool stopping = false;
    bool ended = false;
    std::string recording_id;
    size_t runtime_count = 0;
  };

#if ENABLE_INSPECTOR
  struct Result {
    std::string recording_id;
    std::string json;
    bool data_loss = false;
  };

  static BtsCoverageController& GetInstance();
  using Dump = std::function<std::string(int32_t, size_t)>;
  using PageUrl = std::function<std::string()>;
  int32_t RecordScript(uintptr_t runtime, int64_t runtime_id,
                       const std::string& page_url,
                       const runtime::js::QuickjsBtsCoverageScript& script,
                       Dump dump, PageUrl read_page_url = {});
  void RuntimeDestroyed(uintptr_t runtime);

  bool Start(std::string& recording_id, std::string& error);
  Status GetStatus();
  bool End(const std::string& recording_id, int64_t timeout_ms,
           fml::RefPtr<fml::TaskRunner> runner,
           std::function<void(const Result&)> callback, std::string& error);
  std::shared_ptr<const Result> GetResult(const std::string& recording_id);

 private:
  struct Session;
  void Finish(uintptr_t runtime, uint64_t generation);
  void Complete(uint64_t generation, bool timeout);

  std::mutex mutex_;
  uint64_t generation_ = 0;
  std::shared_ptr<Session> session_;
  std::shared_ptr<const Result> last_result_;
#endif  // ENABLE_INSPECTOR
};

}  // namespace lynx::devtool

#endif  // DEVTOOL_LYNX_DEVTOOL_BTS_COVERAGE_BTS_COVERAGE_CONTROLLER_H_
