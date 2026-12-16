// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef PLATFORM_EMBEDDER_CORE_LYNX_CANVAS_HOST_H_
#define PLATFORM_EMBEDDER_CORE_LYNX_CANVAS_HOST_H_

#include <memory>
#include <string>

namespace lynx {
namespace shell {
template <typename T>
class LynxActor;
class BTSRuntime;
}  // namespace shell

namespace embedder {

class CanvasHost {
 public:
  virtual void SetupCanvas(
      const std::shared_ptr<shell::LynxActor<shell::BTSRuntime>>& actor) = 0;
  virtual void OnTemplateLoad(const std::string& url) = 0;

 protected:
  ~CanvasHost() = default;
};

}  // namespace embedder
}  // namespace lynx

#endif  // PLATFORM_EMBEDDER_CORE_LYNX_CANVAS_HOST_H_
