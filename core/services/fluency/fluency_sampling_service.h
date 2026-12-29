// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SERVICES_FLUENCY_FLUENCY_SAMPLING_SERVICE_H_
#define CORE_SERVICES_FLUENCY_FLUENCY_SAMPLING_SERVICE_H_

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace lynx {
namespace tasm {

// A process-local policy for Android scroll monitoring. No network or disk I/O.
class FluencySamplingService {
 public:
  struct Decision {
    int64_t config_version;
    double sample_rate;
    bool collect;
  };

  static constexpr size_t kMaxConfigBytes = 16 * 1024 * 1024;
  static constexpr size_t kMaxPageIdBytes = 180;
  static FluencySamplingService& GetInstance();

  // Validate the entire replacement before publishing it. A higher version
  // with an empty rules array clears the overrides.
  bool Install(std::string_view config);
  std::optional<Decision> SamplePage(const std::string& page_id);

 private:
  std::mutex mutex_;
  int64_t config_version_ = 0;
  std::unordered_map<std::string, double> rates_;
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_SERVICES_FLUENCY_FLUENCY_SAMPLING_SERVICE_H_
