// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { describe, expect, it } from '@ohos/hypium';
import { LynxBackgroundRuntimeOptions } from '../../../main/ets/jsbridge/LynxBackgroundRuntimeOptions';
import { LynxGroup } from '../../../main/ets/jsbridge/LynxGroup';

export default function LynxGroupTest() {
  describe('LynxGroupTest', () => {
    it('uses the name as the runtime group ID', 0, () => {
      const first = LynxGroup.createSharedLynxGroup('feed');
      expect(first.getGroupID()).assertEqual('feed');
      expect(LynxGroup.createSharedLynxGroup('feed').getGroupID()).assertEqual(first.getGroupID());
      expect(first.getJSGroupThreadNameOrDefault()).assertEqual('feed');

      first.jsGroupThreadName = 'worker';
      const options = new LynxBackgroundRuntimeOptions();
      options.lynxGroup = first;
      const copy = new LynxBackgroundRuntimeOptions(options);
      expect(copy.getGroupID()).assertEqual('feed');
      expect(copy.getJSGroupThreadName()).assertEqual('worker');
    });

    it('auto-increments only for empty or omitted names', 0, () => {
      const first = LynxGroup.createSharedLynxGroup();
      const firstID = Number(first.getGroupID());
      expect(firstID.toString()).assertEqual(first.getGroupID());
      expect(firstID >= 0).assertTrue();
      expect(LynxGroup.createSharedLynxGroup('007').getGroupID()).assertEqual('007');
      expect(LynxGroup.copy(first)?.getGroupID()).assertEqual(first.getGroupID());
      expect(LynxGroup.createSingleLynxGroup().getGroupID()).assertEqual('-1');
      expect(LynxGroup.createSharedLynxGroup('').getGroupID()).assertEqual((firstID + 1).toString());
    });
  });
}
