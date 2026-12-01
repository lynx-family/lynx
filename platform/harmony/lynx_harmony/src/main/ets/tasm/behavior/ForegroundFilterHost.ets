// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { typeNode, UIContext } from '@kit.ArkUI';
import { uiEffect } from '@kit.ArkGraphics2D';

export class ForegroundFilterHost {
  private readonly context: UIContext;
  private readonly attributes: StackAttribute;
  private blendType?: BlendApplyType;

  private constructor(context: UIContext, attributes: StackAttribute) {
    this.context = context;
    this.attributes = attributes;
  }

  static create(context: UIContext, id: number, radiusPx: number): ForegroundFilterHost | undefined {
    const frame = context.getFrameNodeByUniqueId(id);
    const attributes = frame ? typeNode.getAttribute(frame, 'Stack') : undefined;
    if (!attributes) {
      return undefined;
    }
    const filter = new ForegroundFilterHost(context, attributes);
    filter.setBlurRadius(radiusPx);
    return filter;
  }

  setBlurRadius(radiusPx: number): void {
    this.context.runScopedTask(() => {
      const type = radiusPx > 0 ? BlendApplyType.FAST : BlendApplyType.OFFSCREEN;
      if (type !== this.blendType) {
        this.attributes.blendMode(BlendMode.SRC_OVER, type);
        this.blendType = type;
      }
      this.attributes.foregroundFilter(uiEffect.createFilter().blur(radiusPx));
    });
  }
}
