// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/core/lynx_template_renderer_host_script.h"

#include "core/shell/host_script/runtime/host_script_module_interceptor.h"
#include "core/shell/host_script/runtime/interceptor.h"
#include "core/shell/host_script/runtime/platform/embedder/process_runtime_embedder.h"

namespace lynx {
namespace embedder {

void OnEmbedderTemplateRendererShellCreating(base::LynxEntityId view_id) {
  shell::HostScriptModuleInterceptor::Register();
  shell::Interceptor::RegisterView(view_id);
}

void OnEmbedderTemplateRendererShellCreated(
    const fml::RefPtr<fml::TaskRunner>& ui_runner) {
  shell::PrepareEmbedderHostScriptRuntime(ui_runner, true);
}

void OnEmbedderTemplateRendererShellDestroyed(base::LynxEntityId view_id) {
  shell::Interceptor::DestroyView(view_id);
}

}  // namespace embedder
}  // namespace lynx
