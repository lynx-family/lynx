// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type {
  FrameWaitResult,
  LynxTimingInfo,
  HeadlessLynxView,
  LynxTemplateRenderer,
  ScreenshotResult,
} from '../dist';

declare const view: HeadlessLynxView;
declare const renderer: LynxTemplateRenderer;
declare const withMetadata: boolean;

for (const target of [view, renderer]) {
  const legacy: Promise<void> = target.waitForFrame(500);
  const ready: Promise<FrameWaitResult> = target.waitForFrame({ settleMs: 0 });
  const timing: LynxTimingInfo = target.getAllTimingInfo();
  // @ts-expect-error Unknown wait policy.
  target.waitForFrame({ timingPolicy: 'optional' });
  const png: Promise<Buffer> = target.screenshot();
  const plain: Promise<Buffer> = target.screenshot({ withMetadata: false });
  const full: Promise<ScreenshotResult> = target.screenshot({
    withMetadata: true,
  });
  const options = { settleMs: 0, withMetadata };
  const result: Promise<Buffer | ScreenshotResult> = target.screenshot(options);
  // @ts-expect-error A runtime flag requires narrowing before using Buffer methods.
  const unsafe: Promise<Buffer> = target.screenshot(options);
}
