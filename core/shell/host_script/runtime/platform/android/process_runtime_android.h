// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_SHELL_HOST_SCRIPT_RUNTIME_PLATFORM_ANDROID_PROCESS_RUNTIME_ANDROID_H_
#define CORE_SHELL_HOST_SCRIPT_RUNTIME_PLATFORM_ANDROID_PROCESS_RUNTIME_ANDROID_H_

#include <jni.h>

#include <string>

#include "base/include/closure.h"
#include "core/shell/host_script/runtime/process_runtime_standalone.h"

namespace Json {
class Value;
}
namespace lynx {
namespace devtool {
struct HSRScriptRequest;
}
namespace shell {

struct HostScriptTransport {
  using Callback = base::MoveOnlyClosure<void, Json::Value, const std::string&>;
  using Fetcher = void (*)(const std::string&, uint64_t);
  void (*handle)(devtool::HSRScriptRequest, Callback,
                 fml::RefPtr<fml::TaskRunner>, Fetcher);
  void (*fetched)(JNIEnv*, jlong, jbyteArray, jbyteArray,
                  fml::RefPtr<fml::TaskRunner>);
};

const HostScriptTransport* GetStandaloneHostScriptTransport();

}  // namespace shell
}  // namespace lynx

#endif  // CORE_SHELL_HOST_SCRIPT_RUNTIME_PLATFORM_ANDROID_PROCESS_RUNTIME_ANDROID_H_
