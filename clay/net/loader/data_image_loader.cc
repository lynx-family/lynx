// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/net/loader/data_image_loader.h"

#include <cstring>
#include <memory>
#include <string_view>
#include <utility>

#include "base/include/string/string_utils.h"
#include "clay/fml/base64.h"
#include "clay/fml/logging.h"

namespace {
static constexpr char kDataURISuffixBase64[] = ";base64,";
static constexpr char kDataURIPrefixImage[] = "data:image/";
static constexpr char kDataURIPrefixOctetStream[] =
    "data:application/octet-stream";
static constexpr char kDataURIPrefixSvg[] = "data:image/svg+xml";
static constexpr size_t kDataURIPrefixSvgLen = sizeof(kDataURIPrefixSvg) - 1;

static int HexDigitValue(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return 10 + (c - 'a');
  }
  if (c >= 'A' && c <= 'F') {
    return 10 + (c - 'A');
  }
  return -1;
}

// Checks if the URI starts with "data:image/" or
// "data:application/octet-stream" and has ";base64," before the payload
// (e.g. "data:image/png;base64," or "data:application/octet-stream;base64,").
static bool IsBase64Uri(const std::string& uri) {
  size_t comma = uri.find(',');
  if (comma == std::string::npos) {
    return false;
  }
  std::string header =
      lynx::base::StringToLowerASCII(std::string_view(uri).substr(0, comma + 1));
  if (!lynx::base::BeginsWith(header, kDataURIPrefixImage) &&
      !lynx::base::BeginsWith(header, kDataURIPrefixOctetStream)) {
    return false;
  }
  return lynx::base::EndsWith(header, kDataURISuffixBase64);
}

// Checks if the URI is a non-base64 "data:image/svg+xml" data URI
// (e.g. "data:image/svg+xml,<svg...>" or "data:image/svg+xml;charset=utf-8,%3Csvg...").
static bool IsNonBase64SvgDataUri(const std::string& uri) {
  size_t comma = uri.find(',');
  if (comma == std::string::npos || comma < kDataURIPrefixSvgLen) {
    return false;
  }
  std::string header =
      lynx::base::StringToLowerASCII(std::string_view(uri).substr(0, comma));
  if (!lynx::base::BeginsWith(header, kDataURIPrefixSvg)) {
    return false;
  }
  if (header.size() > kDataURIPrefixSvgLen &&
      header[kDataURIPrefixSvgLen] != ';') {
    return false;
  }
  return !lynx::base::EndsWith(header, ";base64");
}

}  // namespace

namespace clay {

// Copy from skia SkResources.cpp
static RawResource DecodeBase64Image(const std::string& uri) {
  size_t comma = uri.find(',');
  if (comma == std::string::npos) {
    return {0, nullptr};
  }
  const char* base64_data = uri.c_str() + comma + 1;
  size_t base64_data_len = uri.size() - comma - 1;
  size_t data_length;
  if (fml::Base64::Decode(base64_data, base64_data_len, nullptr,
                          &data_length) != fml::Base64::kNoError) {
    return {0, nullptr};
  }

  auto encode_data = std::shared_ptr<uint8_t>(new uint8_t[data_length],
                                              std::default_delete<uint8_t[]>());

  if (fml::Base64::Decode(base64_data, base64_data_len, encode_data.get(),
                          &data_length) != fml::Base64::kNoError) {
    return {0, nullptr};
  }

  return {data_length, encode_data};
}

static RawResource DecodeSvgDataUri(const std::string& uri) {
  size_t comma = uri.find(',');
  if (comma == std::string::npos) {
    return {0, nullptr};
  }
  std::string_view payload(uri.data() + comma + 1, uri.size() - comma - 1);
  std::string decoded;
  decoded.reserve(payload.size());
  for (size_t i = 0; i < payload.size(); ++i) {
    if (payload[i] == '%' && i + 2 < payload.size()) {
      int hi = HexDigitValue(payload[i + 1]);
      int lo = HexDigitValue(payload[i + 2]);
      if (hi >= 0 && lo >= 0) {
        decoded.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
        continue;
      }
    }
    decoded.push_back(payload[i]);
  }
  if (decoded.empty()) {
    return {0, nullptr};
  }
  auto encode_data = std::shared_ptr<uint8_t>(new uint8_t[decoded.size()],
                                              std::default_delete<uint8_t[]>());
  std::memcpy(encode_data.get(), decoded.data(), decoded.size());
  return {decoded.size(), encode_data};
}

static RawResource DecodeDataUri(const std::string& uri) {
  if (IsBase64Uri(uri)) {
    return DecodeBase64Image(uri);
  }
  if (IsNonBase64SvgDataUri(uri)) {
    return DecodeSvgDataUri(uri);
  }
  return {0, nullptr};
}

DataImageLoader::DataImageLoader(fml::RefPtr<fml::TaskRunner> task_runner)
    : task_runner_(task_runner) {}

void DataImageLoader::Load(
    const std::string& src,
    const std::function<void(const uint8_t*, size_t)>& callback,
    const ResourceType resource_type, bool need_redirect) {
  if (!callback) {
    return;
  }

  if (!task_runner_) {
    callback(nullptr, 0);
    return;
  }

  task_runner_->PostTask([uri = src, callback]() {
    auto result = DecodeDataUri(uri);
    if (result.data) {
      callback(result.data.get(), result.length);
      return;
    }
    callback(nullptr, 0);
  });
}

RawResource DataImageLoader::LoadSync(const std::string& uri,
                                      const ResourceType resource_type,
                                      bool need_redirect) {
  auto result = DecodeDataUri(uri);
  if (result.data) {
    return result;
  }
  FML_LOG(ERROR) << "Data type uri not supported or failed decode.";
  return {0, nullptr};
}

}  // namespace clay
