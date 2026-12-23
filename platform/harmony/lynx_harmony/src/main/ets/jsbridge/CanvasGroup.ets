// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { url } from '@kit.ArkTS';
import { LynxGroup } from './LynxGroup';
import { LynxTrailHub, LynxTrailKey } from '../tasm/LynxTrailHub';

function enabled(value: string): boolean {
  return value === '1' || value === 'true';
}

function canvasGroupSetting(): string | undefined {
  return LynxTrailHub.getInstance().stringValueForTrailKey(LynxTrailKey.ENABLE_HARMONY_CANVAS_GROUP);
}

export function requestsCanvasGroup(uri?: url.URL): boolean {
  if (!uri) {
    return false;
  }
  const params = uri.params;
  return enabled(params.get('enable_canvas') ?? '') && !params.has('group') &&
    !params.has('disable_canvas') && !enabled(params.get('disable_share') ?? '') &&
    enabled(params.get('share_group') ?? '1') && !enabled(params.get('use_storage_group') ?? '');
}

// Only compare Canvas overrides on reuse. Without an override, keep the existing reuse policy.
export function resolveCanvasGroupID(group: LynxGroup | undefined, requested: boolean,
  hasBackgroundRuntime: boolean, readSetting: () => string | undefined = canvasGroupSetting): string | undefined {
  if (!requested || hasBackgroundRuntime || !group || group.isSingleGroup() || !enabled(readSetting() ?? '')) {
    return undefined;
  }
  return group.getGroupID() + '_canvas';
}
