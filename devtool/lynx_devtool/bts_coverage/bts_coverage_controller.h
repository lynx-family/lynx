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

#include "devtool/lynx_devtool/bts_coverage/bts_coverage.h"
#if ENABLE_INSPECTOR
#include "core/runtime/js/jsi/quickjs/quickjs_bts_coverage.h"
#endif  // ENABLE_INSPECTOR

namespace lynx::runtime::js {
struct QuickjsBtsCoverageScript;
}  // namespace lynx::runtime::js

namespace lynx::devtool {

class BtsCoverageController final : public BtsCoverage {
 public:
  static BtsCoverage* GetIfSupported() {
#if ENABLE_INSPECTOR
    if (runtime::js::IsQuickjsBtsCoverageSupported()) return &GetInstance();
#endif  // ENABLE_INSPECTOR
    return nullptr;
  }

  static BtsCoverageController& GetInstance();
  using Dump = std::function<std::string(int32_t, size_t)>;
  using PageUrl = std::function<std::string()>;
  int32_t RecordScript(uintptr_t runtime, int64_t runtime_id,
                       const std::string& page_url,
                       const runtime::js::QuickjsBtsCoverageScript& script,
                       Dump dump, PageUrl read_page_url = {});
  void RuntimeDestroyed(uintptr_t runtime);

  bool Start(std::string& recording_id, std::string& error) override;
  Status GetStatus() override;
  bool End(const std::string& recording_id, int64_t timeout_ms,
           fml::RefPtr<fml::TaskRunner> runner,
           std::function<void(const Result&)> callback,
           std::string& error) override;
  std::shared_ptr<const Result> GetResult(
      const std::string& recording_id) override;

 private:
  struct Session;
  void Finish(uintptr_t runtime, uint64_t generation);
  void Complete(uint64_t generation, bool timeout);

  std::mutex mutex_;
  uint64_t generation_ = 0;
  std::shared_ptr<Session> session_;
  std::shared_ptr<const Result> last_result_;
};

}  // namespace lynx::devtool

#endif  // DEVTOOL_LYNX_DEVTOOL_BTS_COVERAGE_BTS_COVERAGE_CONTROLLER_H_
