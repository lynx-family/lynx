// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/embedder/core/lynx_template_renderer_host_script.h"

namespace lynx {
namespace embedder {

void OnEmbedderTemplateRendererShellCreating(base::LynxEntityId) {}
void OnEmbedderTemplateRendererShellCreated(
    const fml::RefPtr<fml::TaskRunner>&) {}
void OnEmbedderTemplateRendererShellDestroyed(base::LynxEntityId) {}

}  // namespace embedder
}  // namespace lynx
