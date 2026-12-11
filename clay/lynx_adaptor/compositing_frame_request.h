// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_LYNX_ADAPTOR_COMPOSITING_FRAME_REQUEST_H_
#define CLAY_LYNX_ADAPTOR_COMPOSITING_FRAME_REQUEST_H_

#include <chrono>
#include <cstdint>
#include <future>
#include <optional>
#include <string>
#include <utility>

namespace lynx::tasm {

// Accessed only on the UI thread. The raster task owns the matching promise,
// so discarding the future neither waits for it nor affects a later request.
class CompositingFrameRequest {
 public:
  using Result = std::future<std::optional<std::string>>;

  template <typename Start>
  std::string Poll(int page_id, uint64_t generation, Start start) {
    if (!result_.valid() || page_id_ != page_id || generation_ != generation) {
      page_id_ = page_id;
      generation_ = generation;
      result_ = start();
    }
    if (result_.valid() && result_.wait_for(std::chrono::seconds(0)) ==
                               std::future_status::ready) {
      auto sample = result_.get();
      if (sample && !sample->empty()) return std::move(*sample);
    }
    return R"({"pending":true})";
  }

 private:
  int page_id_ = -1;
  uint64_t generation_ = 0;
  Result result_;
};

}  // namespace lynx::tasm

#endif  // CLAY_LYNX_ADAPTOR_COMPOSITING_FRAME_REQUEST_H_
