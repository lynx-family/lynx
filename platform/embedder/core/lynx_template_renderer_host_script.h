// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_EMBEDDER_CORE_LYNX_TEMPLATE_RENDERER_HOST_SCRIPT_H_
#define PLATFORM_EMBEDDER_CORE_LYNX_TEMPLATE_RENDERER_HOST_SCRIPT_H_

#include "base/include/fml/task_runner.h"
#include "base/include/log/log_context.h"

namespace lynx {
namespace embedder {

void OnEmbedderTemplateRendererShellCreating(base::LynxEntityId view_id);
void OnEmbedderTemplateRendererShellCreated(
    const fml::RefPtr<fml::TaskRunner>& ui_runner);
void OnEmbedderTemplateRendererShellDestroyed(base::LynxEntityId view_id);

}  // namespace embedder
}  // namespace lynx

#endif  // PLATFORM_EMBEDDER_CORE_LYNX_TEMPLATE_RENDERER_HOST_SCRIPT_H_
