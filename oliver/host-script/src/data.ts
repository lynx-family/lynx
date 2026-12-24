// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

/** Page data must be JSON serializable; serialization happens on invocation. */
export type LynxTemplateData = Record<string, unknown>;

export class LynxUpdateMeta {
  updateData?: LynxTemplateData;
  globalProps?: LynxTemplateData;

  constructor(init?: {
    updateData?: LynxTemplateData;
    globalProps?: LynxTemplateData;
  }) {
    this.updateData = init?.updateData;
    this.globalProps = init?.globalProps;
  }
}
