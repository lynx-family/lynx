// Copyright 2020 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "devtool/lynx_devtool/base/file_stream.h"

#if defined(_WIN32)
#include "base/include/string/string_conversion_win.h"
#endif

namespace lynx {
namespace devtool {

std::map<int, std::unique_ptr<std::fstream>> FileStream::streams_;

int FileStream::Open(const std::string& file, std::ios::openmode mode) {
  static int next_handle = 1;
#if defined(_WIN32)
  auto file_stream_ptr =
      std::make_unique<std::fstream>(base::Utf16FromUtf8(file).c_str(), mode);
#else
  auto file_stream_ptr = std::make_unique<std::fstream>(file, mode);
#endif
  if (!file_stream_ptr->is_open()) {
    return -1;
  }
  streams_[next_handle] = std::move(file_stream_ptr);
  return next_handle++;
}

void FileStream::Close(int handle) { streams_.erase(handle); }

int64_t FileStream::Size(int handle) {
  auto it = streams_.find(handle);
  if (it == streams_.end()) return -1;
  auto* buf = it->second->rdbuf();
  auto pos = buf->pubseekoff(0, std::ios::cur, std::ios::in);
  if (pos < 0) return -1;
  auto end = buf->pubseekoff(0, std::ios::end, std::ios::in);
  return buf->pubseekpos(pos, std::ios::in) < 0 ? -1
                                                : static_cast<int64_t>(end);
}

int FileStream::Read(int handle, char* buf, size_t size) {
  auto item = streams_.find(handle);
  if (item == streams_.end()) {
    return -1;
  }
  return static_cast<int>(item->second->read(buf, size).gcount());
}

int FileStream::Read(int handle, std::ostream& oss, size_t size) {
  // TODO: make this more efficient
  std::unique_ptr<char[]> buf = std::make_unique<char[]>(size);
  int count = Read(handle, buf.get(), size);
  if (count < 0) {
    return count;
  }
  oss.write(buf.get(), count);
  return count;
}

}  // namespace devtool
}  // namespace lynx
