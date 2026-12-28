// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef DEVTOOL_LYNX_DEVTOOL_BTS_COVERAGE_BTS_COVERAGE_H_
#define DEVTOOL_LYNX_DEVTOOL_BTS_COVERAGE_BTS_COVERAGE_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "base/include/fml/task_runner.h"

namespace lynx::devtool {

// The engine bridge owns the recorder for the lifetime of the process.
class BtsCoverage {
 public:
  virtual ~BtsCoverage() = default;

  struct Status {
    bool recording = false;
    bool stopping = false;
    bool ended = false;
    std::string recording_id;
    size_t runtime_count = 0;
  };

  struct Result {
    std::string recording_id;
    std::string json;
    bool data_loss = false;
  };

  virtual bool Start(std::string& recording_id, std::string& error) = 0;
  virtual Status GetStatus() = 0;
  virtual bool End(const std::string& recording_id, int64_t timeout_ms,
                   fml::RefPtr<fml::TaskRunner> runner,
                   std::function<void(const Result&)> callback,
                   std::string& error) = 0;
  virtual std::shared_ptr<const Result> GetResult(
      const std::string& recording_id) = 0;
};

}  // namespace lynx::devtool

#endif  // DEVTOOL_LYNX_DEVTOOL_BTS_COVERAGE_BTS_COVERAGE_H_
