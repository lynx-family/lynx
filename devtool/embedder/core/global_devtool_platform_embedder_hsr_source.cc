// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "base/include/string/string_utils.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "devtool/embedder/core/global_devtool_platform_embedder_hsr.h"
#include "third_party/httplib/httplib.h"

namespace lynx {
namespace devtool {
namespace {

constexpr int kHttpConnectTimeoutSec = 10;
constexpr int kHttpReadTimeoutSec = 25;

int HexDigit(char ch) {
  if (ch >= '0' && ch <= '9') return ch - '0';
  if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
  if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
  return -1;
}

bool PercentDecodePath(std::string_view encoded, std::string& decoded) {
  decoded.clear();
  decoded.reserve(encoded.size());
  for (size_t i = 0; i < encoded.size(); ++i) {
    if (encoded[i] == '%') {
      if (i + 2 >= encoded.size()) return false;
      int hi = HexDigit(encoded[i + 1]);
      int lo = HexDigit(encoded[i + 2]);
      if (hi < 0 || lo < 0) return false;
      char byte = static_cast<char>((hi << 4) | lo);
      if (byte == '\0') return false;
      decoded.push_back(byte);
      i += 2;
      continue;
    }
    if (encoded[i] == '\0') return false;
    decoded.push_back(encoded[i]);
  }
  return true;
}

bool ParseFileUrl(const std::string& url, std::string& local_path,
                  std::string& error) {
  constexpr std::string_view kScheme = "file://";
  if (!base::BeginsWith(url, std::string(kScheme))) return false;
  std::string_view rest(url.data() + kScheme.size(),
                        url.size() - kScheme.size());
  size_t slash = rest.find('/');
  if (slash == std::string_view::npos) {
    error = "Failed to load HSR script: invalid file URL";
    return true;
  }
  std::string_view authority = rest.substr(0, slash);
  if (!authority.empty() && authority != "localhost") {
    error = "Failed to load HSR script: unsupported file URL authority";
    return true;
  }
  std::string_view raw_path = rest.substr(slash);
  std::string decoded;
  if (!PercentDecodePath(raw_path, decoded) || decoded.empty()) {
    error = "Failed to load HSR script: invalid file URL path";
    return true;
  }
#if defined(_WIN32)
  if (decoded.size() >= 3 && decoded[0] == '/' &&
      std::isalpha(static_cast<unsigned char>(decoded[1])) &&
      decoded[2] == ':') {
    decoded.erase(0, 1);
  }
#endif
  local_path = std::move(decoded);
  return true;
}

bool LoadFileSource(const std::string& path_utf8, size_t max_bytes,
                    std::string& source, std::string& error) {
#if defined(_WIN32)
  int wide_len =
      MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path_utf8.data(),
                          static_cast<int>(path_utf8.size()), nullptr, 0);
  if (wide_len <= 0) {
    error = "Failed to load HSR script: invalid UTF-8 file path";
    return false;
  }
  std::wstring wide_path(static_cast<size_t>(wide_len), L'\0');
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path_utf8.data(),
                          static_cast<int>(path_utf8.size()), wide_path.data(),
                          wide_len) != wide_len) {
    error = "Failed to load HSR script: invalid UTF-8 file path";
    return false;
  }
  HANDLE handle = CreateFileW(wide_path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    error = "Failed to load HSR script: file not found";
    return false;
  }
  struct CloseHandleGuard {
    HANDLE handle;
    ~CloseHandleGuard() { CloseHandle(handle); }
  } guard{handle};
  if (GetFileType(handle) != FILE_TYPE_DISK) {
    error = "Failed to load HSR script: file not found";
    return false;
  }
  LARGE_INTEGER file_size{};
  if (!GetFileSizeEx(handle, &file_size) || file_size.QuadPart < 0) {
    error = "Failed to load HSR script: file read failed";
    return false;
  }
  if (static_cast<uint64_t>(file_size.QuadPart) > max_bytes) {
    error = "INVALID_SCRIPT_SOURCE";
    return false;
  }
  source.resize(static_cast<size_t>(file_size.QuadPart));
  size_t offset = 0;
  while (offset < source.size()) {
    DWORD chunk = static_cast<DWORD>(source.size() - offset);
    DWORD read_bytes = 0;
    if (!ReadFile(handle, source.data() + offset, chunk, &read_bytes,
                  nullptr) ||
        read_bytes == 0) {
      source.clear();
      error = "Failed to load HSR script: file read failed";
      return false;
    }
    offset += static_cast<size_t>(read_bytes);
  }
  char extra = 0;
  DWORD extra_read = 0;
  if (!ReadFile(handle, &extra, 1, &extra_read, nullptr) || extra_read != 0) {
    source.clear();
    error = "Failed to load HSR script: file size changed during read";
    return false;
  }
  return true;
#else
  int fd = ::open(path_utf8.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    error = "Failed to load HSR script: file not found";
    return false;
  }
  struct CloseFd {
    int fd;
    ~CloseFd() { ::close(fd); }
  } guard{fd};
  struct stat st {};
  if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
    error = "Failed to load HSR script: file not found";
    return false;
  }
  if (static_cast<uint64_t>(st.st_size) > max_bytes) {
    error = "INVALID_SCRIPT_SOURCE";
    return false;
  }
  source.resize(static_cast<size_t>(st.st_size));
  size_t offset = 0;
  while (offset < source.size()) {
    ssize_t count = ::read(fd, source.data() + offset, source.size() - offset);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) {
      source.clear();
      error = "Failed to load HSR script: file read failed";
      return false;
    }
    offset += static_cast<size_t>(count);
  }
  char extra = 0;
  ssize_t count = 0;
  do {
    count = ::read(fd, &extra, 1);
  } while (count < 0 && errno == EINTR);
  if (count != 0) {
    source.clear();
    error = "Failed to load HSR script: file size changed during read";
    return false;
  }
  return true;
#endif
}

bool LoadHttpSource(const std::string& url, size_t max_bytes,
                    std::string& source, std::string& error) {
  size_t scheme_end = url.find("://");
  if (scheme_end == std::string::npos) {
    error = "Failed to load HSR script: invalid HTTP URL";
    return false;
  }
  size_t authority_start = scheme_end + 3;
  size_t path_start = url.find('/', authority_start);
  std::string origin =
      path_start == std::string::npos ? url : url.substr(0, path_start);
  std::string target = path_start == std::string::npos ? std::string("/")
                                                       : url.substr(path_start);
  if (origin.size() <= authority_start) {
    error = "Failed to load HSR script: empty HTTP host";
    return false;
  }

  httplib::Client client(origin);
  if (!client.is_valid()) {
    error = "Failed to load HSR script: unsupported HTTP client URL";
    return false;
  }
  client.set_connection_timeout(kHttpConnectTimeoutSec);
  client.set_read_timeout(kHttpReadTimeoutSec);
  client.set_follow_location(true);

  bool too_large = false;
  std::string buffer;
  auto res = client.Get(
      target,
      [&](const httplib::Response& response) {
        if (response.status != 200) {
          return true;
        }
        if (response.has_header("Content-Length")) {
          auto len_str = response.get_header_value("Content-Length");
          char* end = nullptr;
          unsigned long long declared =
              std::strtoull(len_str.c_str(), &end, 10);
          if (end && *end == '\0' && declared > max_bytes) {
            too_large = true;
            return false;
          }
        }
        return true;
      },
      [&](const char* data, size_t data_length) {
        if (buffer.size() + data_length > max_bytes) {
          too_large = true;
          buffer.clear();
          return false;
        }
        buffer.append(data, data_length);
        return true;
      });
  if (too_large) {
    error = "INVALID_SCRIPT_SOURCE";
    return false;
  }
  if (!res) {
    error = "Failed to load HSR script: HTTP request failed";
    return false;
  }
  if (res->status != 200) {
    error = "Failed to load HSR script: HTTP " + std::to_string(res->status);
    return false;
  }
  source = std::move(buffer);
  return true;
}

}  // namespace

bool LoadEmbedderHSRScriptSourceSync(const std::string& url, size_t max_bytes,
                                     std::string& source, std::string& error) {
  source.clear();
  error.clear();
  std::string local_path;
  if (ParseFileUrl(url, local_path, error)) {
    if (!error.empty()) return false;
    return LoadFileSource(local_path, max_bytes, source, error);
  }
  if (base::BeginsWith(url, "http://") || base::BeginsWith(url, "https://")) {
    return LoadHttpSource(url, max_bytes, source, error);
  }
  error = "Failed to load HSR script: unsupported URL scheme";
  return false;
}

void FetchEmbedderHSRScriptSource(const std::string& url, size_t max_bytes,
                                  EmbedderHSRSourceCallback completion) {
  if (!completion) return;
  base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
      [url, max_bytes, completion = std::move(completion)]() mutable {
        std::string source;
        std::string error;
        LoadEmbedderHSRScriptSourceSync(url, max_bytes, source, error);
        std::move(completion)(std::move(source), std::move(error));
      },
      base::ConcurrentTaskType::NORMAL_PRIORITY);
}

}  // namespace devtool
}  // namespace lynx
