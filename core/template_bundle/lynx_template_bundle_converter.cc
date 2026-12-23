// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// OSS-specific `SerializeMTSBundle`. The rest of the converter's
// implementation lives in `lynx_template_bundle_converter_impl.cc` so the OSS
// and internal builds do not have to keep two copies of the shared logic in
// sync. See that file for the entry-point declaration.

#include "core/template_bundle/lynx_template_bundle_converter.h"

#include <memory>

#include "core/runtime/lepusng/quick_context.h"
#include "third_party/rapidjson/document.h"

namespace lynx {
namespace tasm {

void SerializeMTSBundle(
    const std::shared_ptr<runtime::ContextBundle>& context_bundle,
    rapidjson::Document& document) {
  // serialize just support lepusng
  if (context_bundle && context_bundle->IsLepusNG()) {
    auto& allocator = document.GetAllocator();
    const auto& scripts =
        static_cast<const lepus::QuickContextBundle&>(*context_bundle)
            .scripts();
    // Only binary bundles with a single MTS bytecode script are supported.
    // TODO(nihao.royal): Support serializing MTS source and multiple scripts.
    rapidjson::Value lepus_code(rapidjson::kArrayType);
    if (scripts.size() == 1 && scripts.front().IsBytecode()) {
      for (auto byte : scripts.front().bytecode) {
        lepus_code.PushBack(byte, allocator);
      }
    }
    const uint64_t length = lepus_code.Size();
    document.AddMember("lepus_code", lepus_code, allocator);
    document.AddMember("lepus_code_len", length, allocator);
  }
}

}  // namespace tasm
}  // namespace lynx
