# CHANGELOG

## 0.1.6
1. [Feature] Support registering host BTS `nativeModules` on `HeadlessLynxView` and `LynxTemplateRenderer`, with synchronous return values (including `Buffer`/`TypedArray`/`ArrayBuffer`), asynchronous callbacks, and Promise rejection reporting. Recreate the view to restore the modules after a DevTools reload.
2. [Feature] Support dispatching global events to the BTS runtime with `sendGlobalEvent`.
3. [Feature] Support custom `resourceFetcher` callbacks in `HeadlessLynxViewOptions` and export `LynxResourceType` for template and asset interception.
4. [Feature] Support capturing full or cropped RGBA frames with `captureFrame` on `HeadlessLynxView` and `LynxTemplateRenderer`.

## 0.1.5
1. [BugFix] Restrict DebugRouter OpenCard to public `http://` and `https://` URLs by default, re-checking resolved addresses and every redirect. Pass `--allow-any-open-card-source` or `allowAnySource: true` to also load local files and loopback or private hosts.

## 0.1.4
1. [BugFix] Prevent macOS preview window crashes during close and destruction by retaining the window host through renderer shutdown and safely handling pending callbacks.

## 0.1.3
1. [Feature] Support evaluating JavaScript in a view's BTS runtime with `evaluateScript`.
2. [Feature] Support sharing a BTS runtime across views with the same non-empty `groupName`.
3. [Feature] Support synchronous local JavaScript loading from configurable `resourceRootPaths`.

## 0.1.2
1. [Feature] Support process-wide Lynx log level configuration through LynxEnv and the CLI.

## 0.1.1
1. [Feature] Set default clientInfo in node-lynx for debug router
2. [Feature] Support headless CDP input events through Input.emulateTouchFromMouseEvent.

## 0.1.0
1. [Feature] Migrate node-lynx to the embedder windowless headless renderer with Clay software rendering support.
