// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RUNTIME_JS_JS_BUNDLE_H_
#define CORE_RUNTIME_JS_JS_BUNDLE_H_

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/runtime/js/jsi/jsi.h"

namespace lynx {
namespace runtime {
namespace js {

// Only used by the LynxML template-bundle builder. Wraps app-service source
// code in the return-by-function format expected by Lynx Core's card loading
// path. Returns the line offset that maps wrapped code back to the source.
int AddAppServiceWrapForJsContent(std::string &js_content);

// Wraps a module factory and returns the line offset of its original source.
int AddModuleWrapForJsContent(std::string &js_content);

// A `JsContent` represents content of a js file, either source code or
// bytecode.
class JsContent {
 public:
  enum class Type {
    SOURCE,
    BYTECODE,
    ERROR,
  };

  JsContent(std::shared_ptr<StringBuffer> buffer, Type type)
      : buffer_(std::move(buffer)), type_(type) {}
  JsContent(std::string buffer, Type type, int source_line_offset = 0)
      : buffer_(std::make_shared<StringBuffer>(std::move(buffer))),
        type_(type),
        source_line_offset_(source_line_offset) {}
  JsContent(const char *buffer, Type type)
      : buffer_(std::make_shared<StringBuffer>(std::string(buffer))),
        type_(type) {}
  JsContent(const base::String &buffer, Type type)
      : buffer_(std::make_shared<BaseStringBuffer>(buffer)), type_(type) {}

  std::shared_ptr<Buffer> GetBuffer() && { return std::move(buffer_); }

  const std::shared_ptr<Buffer> &GetBuffer() const & { return buffer_; }

  bool IsSourceCode() const { return type_ == Type::SOURCE; }
  bool IsByteCode() const { return type_ == Type::BYTECODE; }
  bool IsError() const { return type_ == Type::ERROR; }

  int GetSourceLineOffset() const { return source_line_offset_; }

 private:
  std::shared_ptr<Buffer> buffer_;
  Type type_;
  // Passed to the compiler so stack traces use the original source positions.
  int source_line_offset_ = 0;
};

class JsBundle {
 public:
  void AddInlineScript(std::string source);
  const std::vector<JsContent> &GetInlineScripts() const {
    return inline_scripts_;
  }

  void AddJsContent(const std::string &path, JsContent content);

  std::optional<std::reference_wrapper<const JsContent>> GetJsContent(
      const std::string &path) const;

  const std::unordered_map<std::string, JsContent> &GetAllJsFiles() const;

 private:
  // Wrapped inline modules in declaration order, separate from named files.
  std::vector<JsContent> inline_scripts_;

  // A js bundle can contain both sources and bytecodes.
  std::unordered_map<std::string, JsContent> js_files_;
};
}  // namespace js
}  // namespace runtime
}  // namespace lynx

#endif  // CORE_RUNTIME_JS_JS_BUNDLE_H_
