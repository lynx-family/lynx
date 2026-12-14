// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RUNTIME_LEPUS_BINARY_INPUT_STREAM_H_
#define CORE_RUNTIME_LEPUS_BINARY_INPUT_STREAM_H_

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/include/cast_util.h"
#include "base/include/value/base_string.h"

namespace lynx {
namespace lepus {

class InputStream {
 public:
  InputStream() = default;
  virtual ~InputStream() = default;

  inline const uint8_t* begin() const { return begin_; }
  inline const uint8_t* end() const { return end_; }
  inline size_t size() const { return size_; }
  inline const uint8_t* cursor() const {
    return offset_ == 0 ? begin() : begin() + offset_;
  }
  inline size_t offset() const { return offset_; }

  inline bool CheckSize(size_t len) const {
    return size_ != 0 && offset_ <= size_ && len <= size_ - offset_;
  }

  size_t Seek(size_t offset) {
    if (size() == 0) {
      offset_ = 0;
    } else if (offset >= size()) {
      offset_ = size() - 1;
    } else {
      offset_ = offset;
    }
    return offset_;
  }

  template <typename T>
  inline bool ReadUx(T* out_value) {
    if (!CheckSize(sizeof(T))) {
      return false;
    }
    if (out_value) {
      memcpy(out_value, cursor(), sizeof(T));
    }
    offset_ += sizeof(T);
    return true;
  }

  // `dst` may be null to validate and advance past the bytes without copying
  // them.
  bool ReadData(uint8_t* dst, size_t len) {
    if (!CheckSize(len)) {
      return false;
    }
    if (dst) {
      memcpy(dst, cursor(), len);
    }
    offset_ += len;
    return true;
  }

  bool ReadString(std::string& str, size_t len) {
    if (!CheckSize(len)) {
      return false;
    }

    str = std::string(reinterpret_cast<const char*>(cursor()), len);
    offset_ += len;
    return true;
  }

  bool ReadString(base::String& str, size_t len) {
    if (!CheckSize(len)) {
      return false;
    }

    str = base::String(reinterpret_cast<const char*>(cursor()), len);
    offset_ += len;
    return true;
  }

  // Returns the length of the leb128.
  size_t ReadCompactU32(uint32_t* out_value);
  size_t ReadCompactS32(int32_t* out_value);
  size_t ReadCompactU64(uint64_t* out_value);

  virtual std::unique_ptr<InputStream> DeriveInputStream() = 0;

  // Returns the immutable bytes backing this stream when they can be shared
  // without copying, so callers can reference a slice in place.
  virtual std::shared_ptr<const std::vector<uint8_t>> SharedBytes() const {
    return nullptr;
  }

 protected:
  size_t offset_{0};
  size_t size_{0};
  const uint8_t* begin_{nullptr};
  const uint8_t* end_{nullptr};
};

struct InputBuffer {
  using Data = std::shared_ptr<const std::vector<uint8_t>>;

  InputBuffer() : data(std::make_shared<const std::vector<uint8_t>>()) {}
  explicit InputBuffer(std::vector<uint8_t> value)
      : data(std::make_shared<const std::vector<uint8_t>>(std::move(value))) {}
  explicit InputBuffer(Data value)
      : data(value == nullptr ? std::make_shared<const std::vector<uint8_t>>()
                              : std::move(value)) {}

  size_t size() const { return data->size(); }

  const Data data;
};

class ByteArrayInputStream : public InputStream {
 public:
  ByteArrayInputStream(const uint8_t* data, size_t len) {
    std::vector<uint8_t> bytes;
    if (len != 0) {
      bytes.assign(data, data + len);
    }
    buf_ = std::make_shared<InputBuffer>(std::move(bytes));
    Initialize();
  }

  ByteArrayInputStream(std::vector<uint8_t> data)
      : buf_(std::make_shared<InputBuffer>(std::move(data))) {
    Initialize();
  }

  ByteArrayInputStream(InputBuffer::Data data)
      : buf_(std::make_shared<InputBuffer>(std::move(data))) {
    Initialize();
  }

  ByteArrayInputStream(const std::shared_ptr<InputBuffer>& buf) : buf_(buf) {
    Initialize();
  }

  ByteArrayInputStream(const ByteArrayInputStream& rhs) = delete;
  ByteArrayInputStream& operator=(const ByteArrayInputStream& rhs) = delete;
  ByteArrayInputStream(const ByteArrayInputStream&& rhs) = delete;
  ByteArrayInputStream& operator=(const ByteArrayInputStream&& rhs) = delete;

  bool ReadFromFile(const char* filename);
  inline const std::vector<uint8_t>& byte_array() { return *buf_->data; }

  std::unique_ptr<InputStream> DeriveInputStream() override {
    return std::make_unique<ByteArrayInputStream>(buf_);
  }

  std::shared_ptr<const std::vector<uint8_t>> SharedBytes() const override {
    return buf_ ? buf_->data : nullptr;
  }

 private:
  void Initialize() {
    size_ = buf_->size();
    begin_ = buf_->data->data();
    end_ = size_ == 0 ? begin_ : begin_ + size_;
  }

  std::shared_ptr<InputBuffer> buf_;
};

}  // namespace lepus
}  // namespace lynx

#endif  // CORE_RUNTIME_LEPUS_BINARY_INPUT_STREAM_H_
