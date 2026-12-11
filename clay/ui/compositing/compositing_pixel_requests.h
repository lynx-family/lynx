// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_COMPOSITING_COMPOSITING_PIXEL_REQUESTS_H_
#define CLAY_UI_COMPOSITING_COMPOSITING_PIXEL_REQUESTS_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace clay {

// Owned by one PageView, accessed only on its UI thread. Both outstanding
// work and unclaimed PNGs count towards the limit. Layer IDs are positive;
// key zero is a separate, reserved slot for the whole scene.
class CompositingPixelRequests {
 public:
  using Result = std::future<std::optional<std::string>>;

  template <typename Start>
  std::string Poll(uint64_t key, Start start) {
    auto it = requests_.find(key);
    if (it == requests_.end()) {
      if (key != 0 &&
          requests_.size() - requests_.count(0) >= kMaxLayerReplays) {
        return R"({"error":"Layer replay limit reached; collect an outstanding replay before retrying."})";
      }
      auto result = start();
      if (!result.valid()) return R"({"error":"Raster service unavailable."})";
      it = requests_.emplace(key, std::move(result)).first;
    }
    if (it->second.wait_for(std::chrono::seconds(0)) !=
        std::future_status::ready)
      return R"({"pending":true})";
    auto pixels = it->second.get();
    requests_.erase(it);
    if (pixels && !pixels->empty()) return std::move(*pixels);
    return R"({"error":"Page detached."})";
  }

 private:
  static constexpr std::size_t kMaxLayerReplays = 4;
  std::unordered_map<uint64_t, Result> requests_;
};

}  // namespace clay

#endif  // CLAY_UI_COMPOSITING_COMPOSITING_PIXEL_REQUESTS_H_
