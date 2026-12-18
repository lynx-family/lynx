// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_TEMPLATE_BUNDLE_LYNXML_LYNXML_BUNDLE_OBSERVER_H_
#define CORE_TEMPLATE_BUNDLE_LYNXML_LYNXML_BUNDLE_OBSERVER_H_

#include <memory>
#include <string>
#include <vector>

#include "core/template_bundle/lynxml/lynxml_parser.h"

namespace lynx {
namespace lepus {
class QuickContextBundle;
}  // namespace lepus
namespace tasm {
class LynxTemplateBundle;

// Builds the caller's LynxTemplateBundle in place during one LynxML parse.
// Parser callbacks initialize the page configuration and populate the bundle's
// private script and style data as each block is validated. If error() is
// nonempty after parsing, the caller must discard the partially built bundle.
class LynxMLBundleObserver final : public lynxml::LynxMLParser::Observer {
 public:
  explicit LynxMLBundleObserver(LynxTemplateBundle& bundle) : bundle_(bundle) {}
  void OnDocumentStart(std::vector<lynxml::Attribute> attributes) override;
  void OnSourceBlock(lynxml::SourceBlock block) override;
  void OnDocumentEnd() override;
  void OnError(lynxml::ParseError error) override;
  const std::string& error() const { return error_; }

 private:
  void AddStyle(const lynxml::SourceBlock& block);
  void AddStyleFragment(const std::string& source);
  LynxTemplateBundle& bundle_;
  std::string error_;
  std::shared_ptr<lepus::QuickContextBundle> main_context_;
  std::vector<std::string> background_scripts_;
  bool has_style_{false};
};
}  // namespace tasm
}  // namespace lynx

#endif  // CORE_TEMPLATE_BUNDLE_LYNXML_LYNXML_BUNDLE_OBSERVER_H_
