// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// Load this script in the Host Script BTS context. In the page BTS, try:
// NativeModules.ReplayBridge.call('profile.get', {}, console.log);
// console.log(NativeModules.ReplayBridge.call('config.get', {}));
// In HSR, call hsrReplayDemo.dispose() before registering the demo again.

(() => {
  const moduleName = 'ReplayBridge';
  const isReplayCall = (event, api) =>
    event.missingModule &&
    event.module === moduleName &&
    event.method === 'call' &&
    event.args[0] === api;

  const subscriptions = [
    interceptor.on('jsb.resolveModule', (event, chain) =>
      event.module === moduleName
        ? chain.mock({ methods: ['call'] })
        : chain.next()
    ),

    interceptor.on('jsb.call', (event, chain) => {
      if (
        !isReplayCall(event, 'profile.get') ||
        !event.callbackIndices.includes(2)
      ) {
        return chain.next();
      }
      return chain.mock({
        callbacks: [{ argumentIndex: 2, args: [{ name: 'Lynx Demo' }] }],
      });
    }),

    interceptor.on('jsb.call', (event, chain) =>
      isReplayCall(event, 'config.get')
        ? chain.mock({ returnValue: { enabled: true } })
        : chain.next()
    ),
  ];

  globalThis.hsrReplayDemo = {
    dispose() {
      for (const subscription of subscriptions) subscription.dispose();
    },
  };
})();
