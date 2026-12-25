// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import CanvasGroupTest from './CanvasGroupTest.test';
import LynxHostScriptViewHooksTest from './LynxHostScriptViewHooksTest.test';
import LynxLogContextTest from './LynxLogContextTest.test';
import LynxErrorTest from './LynxErrorTest.test';
import DevToolSettingsTest from './DevToolSettingsTest.test';
import LynxResourceModuleTest from './LynxResourceModuleTest.test';
import LynxGroupTest from './LynxGroupTest.test';
import LynxViewGroupTest from './LynxViewGroupTest.test';
import LynxBackgroundRuntimeTest from './LynxBackgroundRuntimeTest.test';

export default function testsuite() {
  CanvasGroupTest();
  LynxHostScriptViewHooksTest();
  LynxLogContextTest();
  LynxErrorTest();
  DevToolSettingsTest();
  LynxResourceModuleTest();
  LynxGroupTest();
  LynxViewGroupTest();
  LynxBackgroundRuntimeTest();
}
