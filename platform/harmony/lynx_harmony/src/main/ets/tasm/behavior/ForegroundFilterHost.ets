// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { BuilderNode, NodeContent, typeNode, UIContext } from '@kit.ArkUI';
import { uiEffect } from '@kit.ArkGraphics2D';

interface FilterParams {
  content: NodeContent;
  radiusPx: number;
}

function filterBlendType(radiusPx: number): BlendApplyType {
  return radiusPx > 0 ? BlendApplyType.FAST : BlendApplyType.OFFSCREEN;
}

@Builder
function foregroundFilter($$: FilterParams) {
  Stack({ alignContent: Alignment.TopStart }) {
    ContentSlot($$.content)
  }
  .width('100%')
  .height('100%')
  .blendMode(BlendMode.SRC_OVER, filterBlendType($$.radiusPx))
  .foregroundFilter(uiEffect.createFilter().blur($$.radiusPx))
}

export class NativeStackFilter {
  private readonly context: UIContext;
  private readonly attributes: StackAttribute;

  private constructor(context: UIContext, attributes: StackAttribute) {
    this.context = context;
    this.attributes = attributes;
  }

  static create(context: UIContext, id: number, radiusPx: number): NativeStackFilter | undefined {
    const frame = context.getFrameNodeByUniqueId(id);
    const attributes = frame ? typeNode.getAttribute(frame, 'Stack') : undefined;
    if (!attributes) {
      return undefined;
    }
    const filter = new NativeStackFilter(context, attributes);
    filter.setBlurRadius(radiusPx);
    return filter;
  }

  setBlurRadius(radiusPx: number): void {
    this.context.runScopedTask(() => {
      this.attributes.blendMode(BlendMode.SRC_OVER, filterBlendType(radiusPx));
      this.attributes.foregroundFilter(uiEffect.createFilter().blur(radiusPx));
    });
  }
}

export class ForegroundFilterHost extends BuilderNode<[FilterParams]> {
  readonly content: NodeContent = new NodeContent();

  constructor(context: UIContext, radiusPx: number) {
    super(context);
    this.build(wrapBuilder<[FilterParams]>(foregroundFilter), { content: this.content, radiusPx: radiusPx });
  }

  setBlurRadius(radiusPx: number): void {
    this.update({ content: this.content, radiusPx: radiusPx } as FilterParams);
  }
}
