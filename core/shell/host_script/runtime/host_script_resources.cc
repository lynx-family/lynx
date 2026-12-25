// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/shell/host_script/runtime/host_script_resources.h"

#include <cerrno>
#include <cstdint>
#include <utility>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "base/include/string/string_utils.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/utils/devtool_lifecycle.h"
#include "core/shell/host_script/runtime/host_script_constants.h"

namespace lynx::shell {
namespace {

// Max size per local resource file read via resources.readText / readBytes.
constexpr size_t kMaxResourceBytes = 128 * 1024 * 1024;

bool ValidPath(const std::string& path) {
  if (path.empty() || path.find_first_of("\\:") != std::string::npos ||
      path.find('\0') != std::string::npos) {
    return false;
  }
  size_t start = 0;
  do {
    auto end = path.find('/', start);
    auto part = path.substr(start, end - start);
    if (part.empty() || part == "." || part == "..") return false;
    if (end == std::string::npos) return true;
    start = end + 1;
  } while (start <= path.size());
  return false;
}

// Open each component relative to an already-open directory. Reject symlinks
// rather than checking a canonical path and then reopening a different file.
std::string ReadFile(const std::string& root, const std::string& path,
                     std::string& bytes) {
#if defined(_WIN32)
  return kHostScriptErrResourcePlatformUnsupported;
#else
  if (root.empty()) return kHostScriptErrResourceRootUnavailable;
  int fd = open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) return kHostScriptErrResourceRootUnavailable;
  size_t start = 0;
  while (true) {
    auto end = path.find('/', start);
    auto part = path.substr(start, end - start);
    int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
    if (end != std::string::npos) flags |= O_DIRECTORY;
    int next = openat(fd, part.c_str(), flags);
    int error = errno;
    close(fd);
    if (next < 0) {
      return error == ENOENT ? kHostScriptErrResourceNotFound
                             : kHostScriptErrResourceReadFailed;
    }
    fd = next;
    if (end == std::string::npos) break;
    start = end + 1;
  }
  struct CloseFile {
    int fd;
    ~CloseFile() { close(fd); }
  } file{fd};
  struct stat status {};
  if (fstat(fd, &status) != 0 || !S_ISREG(status.st_mode) ||
      status.st_size < 0) {
    return kHostScriptErrResourceReadFailed;
  }
  if (static_cast<uint64_t>(status.st_size) > kMaxResourceBytes) {
    return kHostScriptErrResourceTooLarge;
  }
  bytes.resize(static_cast<size_t>(status.st_size));
  size_t offset = 0;
  while (offset < bytes.size()) {
    auto count = read(fd, bytes.data() + offset, bytes.size() - offset);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) return kHostScriptErrResourceReadFailed;
    offset += static_cast<size_t>(count);
  }
  // Also reject files that grew while being read.
  char extra;
  ssize_t count;
  do {
    count = read(fd, &extra, 1);
  } while (count < 0 && errno == EINTR);
  return count == 0 ? "" : kHostScriptErrResourceReadFailed;
#endif
}

}  // namespace

HostScriptBridge::ResourceReader CreateHostScriptResourceReader(
    std::string root) {
  return CreateHostScriptResourceReader(std::move(root), {});
}

HostScriptBridge::ResourceReader CreateHostScriptResourceReader(
    std::string root, HostScriptBridge::Guard resource_access) {
  return [root = std::move(root), resource_access = std::move(resource_access)](
             std::string path, bool as_text,
             HostScriptBridge::ResourceReadCompletion completion) {
    if (!ValidPath(path)) {
      completion(kHostScriptErrInvalidArgument, {});
      return;
    }
    const bool enabled =
        resource_access ? resource_access()
                        : tasm::DevToolLifecycle::GetInstance().IsEnabled();
    if (!enabled) {
      completion(kHostScriptErrInvalidState, {});
      return;
    }
    base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
        [root, path = std::move(path), as_text,
         completion = std::move(completion)]() mutable {
          std::string bytes;
          auto error = ReadFile(root, path, bytes);
          if (error.empty() && as_text &&
              !base::IsValidUtf8(reinterpret_cast<const uint8_t*>(bytes.data()),
                                 bytes.size())) {
            error = kHostScriptErrInvalidUtf8;
          }
          if (!error.empty()) bytes.clear();
          completion(std::move(error), std::move(bytes));
        },
        base::ConcurrentTaskType::NORMAL_PRIORITY);
  };
}

}  // namespace lynx::shell
