// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { componentSnapshot } from '@kit.ArkUI';
import { image } from '@kit.ImageKit';

export interface ComponentSnapshotProvider {
  getComponentSnapshot(id: string, options?: componentSnapshot.SnapshotOptions): Promise<image.PixelMap>;
}

// Internal renderer integration. Keys are the owning LynxContext instances.
export const componentSnapshotProviders = new WeakMap<Object, ComponentSnapshotProvider>();
