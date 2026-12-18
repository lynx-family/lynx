// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { url } from '@kit.ArkTS';
import { describe, expect, it } from '@ohos/hypium';
import { LynxGroup } from '../../../main/ets/jsbridge/LynxGroup';
import { requestsCanvasGroup, resolveCanvasGroupID } from '../../../main/ets/jsbridge/CanvasGroup';

export default function CanvasGroupTest() {
  describe('CanvasGroupTest', () => {
    const canvas = requestsCanvasGroup(url.URL.parseURL('https://example.org/?enable_canvas=1'));
    const group = LynxGroup.createSharedLynxGroup();
    const id = group.getGroupID();
    const enabled = (): string => '1';

    it('splitsSharedGroupsOnlyWhenEnabled', 0, () => {
      const copy = LynxGroup.copy(group)!;
      expect(resolveCanvasGroupID(group, canvas, false, () => undefined)).assertUndefined();
      expect(resolveCanvasGroupID(group, canvas, false, () => '0')).assertUndefined();
      expect(resolveCanvasGroupID(group, canvas, false, enabled)).assertEqual(id + '_canvas');
      const shared = url.URL.parseURL('https://example.org/?enable_canvas=true&share_group=1');
      expect(resolveCanvasGroupID(copy, requestsCanvasGroup(shared), false, () => 'true')).assertEqual(id + '_canvas');
      expect(copy.getGroupID()).assertEqual(id);
      expect(group.getGroupID()).assertEqual(id);
    });

    it('neverSplitsNamedGroupsOrTheirCopies', 0, () => {
      ['feed', 'feed_canvas', '007'].forEach((name: string) => {
        const named = LynxGroup.createSharedLynxGroup(name);
        expect(resolveCanvasGroupID(named, canvas, false, enabled)).assertUndefined();
        expect(resolveCanvasGroupID(LynxGroup.copy(named), canvas, false, enabled)).assertUndefined();
      });
      const auto = LynxGroup.createSharedLynxGroup('');
      expect(resolveCanvasGroupID(auto, canvas, false, enabled)).assertEqual(auto.getGroupID() + '_canvas');
    });

    it('preservesRuntimeAndSchemaOverrides', 0, () => {
      expect(resolveCanvasGroupID(group, canvas, true, enabled)).assertUndefined();
      expect(resolveCanvasGroupID(LynxGroup.createSingleLynxGroup(), canvas, false, enabled)).assertUndefined();
      expect(resolveCanvasGroupID(undefined, canvas, false, enabled)).assertUndefined();
      expect(requestsCanvasGroup(undefined)).assertFalse();
      const queries = ['enable_canvas_optimize=1', 'enable_canvas=0', 'enable_canvas=1&group=',
        'enable_canvas=1&group=feed', 'enable_canvas=1&use_storage_group=1',
        'enable_canvas=1&group=-1', 'enable_canvas=1&share_group=0', 'enable_canvas=1&disable_share=1',
        'enable_canvas=1&disable_canvas=0', 'enable_canvas=1&disable_canvas=1',
        'url=' + encodeURIComponent('https://example.org/?enable_canvas=1')];
      queries.forEach((query: string) => {
        const page = url.URL.parseURL('https://example.org/?' + query);
        expect(requestsCanvasGroup(page)).assertFalse();
      });
    });
  });
}
