// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

const path = require('path');

const { runHostScriptRuntimeTests } = require('./helpers/host-script-cases.js');
const { getHelloWorldTemplateUrl } = require('./helpers/remote-templates.js');

const PACKAGE_ROOT = path.resolve(__dirname, '..');

runHostScriptRuntimeTests({
  packageRoot: PACKAGE_ROOT,
  templateUrl: getHelloWorldTemplateUrl(),
})
  .then(() => {
    console.log('node-lynx Host Script Runtime tests finished successfully.');
    process.exitCode = 0;
  })
  .catch((error) => {
    console.error(
      error instanceof Error ? error.stack || error.message : String(error)
    );
    process.exit(1);
  });
