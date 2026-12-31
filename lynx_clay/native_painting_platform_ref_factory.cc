// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "lynx_clay/native_painting_platform_ref_factory.h"

#include <memory>
#include <utility>

#include "clay/lynx_adaptor/recorded_page_clay.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"
#include "lynx_clay/platform_renderer_clay.h"

namespace lynx::tasm {
namespace {

class RecordedNativePaintingPlatformRef final
    : public NativePaintingCtxPlatformRef {
 public:
  RecordedNativePaintingPlatformRef(
      std::unique_ptr<PlatformRendererFactory> factory,
      std::shared_ptr<PlatformRendererClayContext> context,
      std::shared_ptr<PaintingCtxPlatformRef> view_ref)
      : NativePaintingCtxPlatformRef(std::move(factory)),
        context_(std::move(context)),
        view_ref_(std::move(view_ref)) {}

  void FlushViewOperations() override {
    if (context_ && view_ref_) {
      context_->Flush(*view_ref_);
    }
  }

 private:
  std::shared_ptr<PlatformRendererClayContext> context_;
  std::shared_ptr<PaintingCtxPlatformRef> view_ref_;
};

}  // namespace

std::shared_ptr<NativePaintingPlatformRef>
CreateRecordedNativePaintingPlatformRef(
    std::shared_ptr<RecordedPageContext> page_context,
    std::shared_ptr<PaintingCtxPlatformRef> view_ref) {
  auto context =
      std::make_shared<PlatformRendererClayContext>(std::move(page_context));
  auto factory = std::make_unique<PlatformRendererClayFactory>(context);
  return std::make_shared<RecordedNativePaintingPlatformRef>(
      std::move(factory), std::move(context), std::move(view_ref));
}

}  // namespace lynx::tasm
