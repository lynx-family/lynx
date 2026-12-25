# Lynx Host Script Runtime

`@lynx/lynx_host_script` is an optional HarmonyOS HAR package that provides the
Lynx Host Script Runtime (`liblynx_hsr.so`) and ArkTS bindings for loading and
evaluating Host Scripts, interacting with `LynxView` instances, and inspecting
elements for automation.

Core `@lynx/lynx` stays free of the Host Script runtime unless this package is
installed and initialized.

## Installation

```bash
ohpm install @lynx/lynx_host_script
```

Within the Lynx Harmony workspace, you can declare the dependency with the
shared version parameter:

```json5
{
  "dependencies": {
    "@lynx/lynx": "@param:dependencies.lynx_version",
    "@lynx/lynx_host_script": "@param:dependencies.lynx_version"
  }
}
```

## Usage

Initialize `LynxEnv` and install the Host Script runtime on the UI thread before
creating the `LynxView` instances you want Host Scripts to control:

```ts
import { LynxEnv } from '@lynx/lynx';
import { LynxHostScript, LynxHostScriptRuntime } from '@lynx/lynx_host_script';

LynxEnv.initialize(context);

if (LynxHostScriptRuntime.install()) {
  LynxHostScript.loadScript(
    source,
    'host-script.js',
    LynxHostScript.THREAD_BACKGROUND,
    (error: string | null) => {
      if (error) {
        // Handle load failure.
      }
    },
  );
}
```

### APIs

- `LynxHostScriptRuntime.install()`: Registers the standalone Host Script
  runtime provider and View hooks with `@lynx/lynx` for the current ArkTS
  environment.
- `LynxHostScript.isAvailable()`: Returns whether the runtime is installed and
  bound to the current ArkTS environment.
- `LynxHostScript.getViewId(context)`: Looks up the registered Host Script view
  ID for a `LynxContext`.
- `LynxHostScript.loadScript(source, url, thread, callback)` /
  `LynxHostScript.evaluate(source, url, thread, callback)`: Executes scripts on
  `THREAD_BACKGROUND`, `THREAD_MAIN`, or `THREAD_UI`.
- `LynxHostScript.getViewGeometry(context)`,
  `LynxHostScript.getElementByTestTag(context, testTag)`,
  `LynxHostScript.getElementTree(context)`,
  `LynxHostScript.scrollIntoView(context, testTag)` (returns whether the tagged
  element exists and triggers a best-effort scroll when inside a scrollable
  container),
  `LynxHostScript.emulateTouch(context, eventType, xPx, yPx)`: Native element
  inspection and touch emulation helpers for UI automation.

### Template loads and reloads

A new template load uses the View's load-time global props as defaults. Updates
to the running page do not change those defaults. To reload the current page,
call `view.reloadTemplate()` without `globalProps` to retain the latest values,
including host updates. Passing `globalProps` replaces the entire object.
Pass `{ globalProps: {} }` to clear it.

## License

This module is licensed under the [Apache License, Version 2.0](LICENSE).
