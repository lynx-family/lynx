// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_EMBEDDER_LYNX_VIEW_HOST_SCRIPT_H_
#define PLATFORM_EMBEDDER_LYNX_VIEW_HOST_SCRIPT_H_

#include <cstdint>
#include <string>
#include <vector>

#include "platform/embedder/lynx_load_meta_priv.h"
#include "platform/embedder/lynx_update_meta_priv.h"
#include "platform/embedder/lynx_view_builder_priv.h"

struct lynx_view_t;

namespace lynx {
namespace embedder {

struct HostScriptCreateOptions {
  lynx_view_builder_t builder;
  int thread_mode = 0;
  int32_t initial_width_mode = 1;
  int32_t initial_height_mode = 1;
};

struct HostScriptLoadMeta {
  lynx_load_meta_t meta;
  std::vector<uint8_t> owned_binary;
};

int32_t PackEmbedderHostScriptMeasureSpec(float size, int32_t mode);
void UnpackEmbedderHostScriptMeasureSpec(int32_t spec, float* size,
                                         int32_t* mode);

void RegisterEmbedderHostScriptModuleInterceptor();

HostScriptCreateOptions BeforeEmbedderHostScriptViewCreate(
    const lynx_view_builder_t& builder);

void RegisterEmbedderHostScriptView(lynx_view_t* view);
void UnregisterEmbedderHostScriptView(lynx_view_t* view);

void NotifyEmbedderHostScriptViewLifecycle(lynx_view_t* view,
                                           const char* event_name,
                                           int32_t code = 0,
                                           const std::string& message = {});

HostScriptLoadMeta BeforeEmbedderHostScriptLoadTemplate(
    lynx_view_t* view, const lynx_load_meta_t& meta);

lynx_update_meta_t BeforeEmbedderHostScriptUpdateMetaData(
    lynx_view_t* view, const lynx_update_meta_t& meta);

void BeforeEmbedderHostScriptUpdateViewport(lynx_view_t* view, float* width,
                                            int32_t* width_mode, float* height,
                                            int32_t* height_mode);

}  // namespace embedder
}  // namespace lynx

#endif  // PLATFORM_EMBEDDER_LYNX_VIEW_HOST_SCRIPT_H_
