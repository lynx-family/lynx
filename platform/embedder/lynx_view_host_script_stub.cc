// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/lynx_view_host_script.h"

namespace lynx {
namespace embedder {

int32_t PackEmbedderHostScriptMeasureSpec(float, int32_t) { return 0; }

void UnpackEmbedderHostScriptMeasureSpec(int32_t, float* size, int32_t* mode) {
  if (size) {
    *size = 0.f;
  }
  if (mode) {
    *mode = 1;
  }
}

void RegisterEmbedderHostScriptModuleInterceptor() {}

HostScriptCreateOptions BeforeEmbedderHostScriptViewCreate(
    const lynx_view_builder_t& builder) {
  HostScriptCreateOptions out;
  out.builder = builder;
  out.builder.background_runtime = nullptr;
  return out;
}

void RegisterEmbedderHostScriptView(lynx_view_t*) {}
void UnregisterEmbedderHostScriptView(lynx_view_t*) {}

void NotifyEmbedderHostScriptViewLifecycle(lynx_view_t*, const char*, int32_t,
                                           const std::string&) {}

HostScriptLoadMeta BeforeEmbedderHostScriptLoadTemplate(
    lynx_view_t*, const lynx_load_meta_t& meta) {
  HostScriptLoadMeta out;
  out.meta.url = meta.url;
  out.meta.template_bundle = meta.template_bundle;
  out.meta.initial_data = meta.initial_data;
  out.meta.global_props = meta.global_props;
  if (meta.binary_data.data && meta.binary_data.length > 0) {
    out.meta.binary_data.data = meta.binary_data.data;
    out.meta.binary_data.length = meta.binary_data.length;
  }
  return out;
}

lynx_update_meta_t BeforeEmbedderHostScriptUpdateMetaData(
    lynx_view_t*, const lynx_update_meta_t& meta) {
  lynx_update_meta_t out;
  out.update_data = meta.update_data;
  out.global_props = meta.global_props;
  return out;
}

void BeforeEmbedderHostScriptUpdateViewport(lynx_view_t*, float*, int32_t*,
                                            float*, int32_t*) {}

}  // namespace embedder
}  // namespace lynx
