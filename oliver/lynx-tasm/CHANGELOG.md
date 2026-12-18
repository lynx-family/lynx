# CHANGELOG

# 0.0.58
* Fix a crash on macOS when loading Node-Lynx in the same process.

# 0.0.57
* Add `encodeAsync`, which encodes on the native thread pool and returns a Promise, so multiple entries can be encoded concurrently without worker threads.
* Make template id generators thread-local so concurrent encodes in one process no longer race.

# 0.0.56
* Reduce peak memory usage when generating LepusNG debug information and speed up WASM encoding by copying the output buffer in bulk.

# 0.0.55
* Recompiling with this version gives the CSS universal selector (`*`) zero specificity. For example, `body *` and `text` now have equal specificity: when both match in the same layer at the same importance, the later declaration wins. Previously compiled bundles are unchanged.

# 0.0.54
* Report invalid CSS selectors through encoder diagnostics without logging the same error separately.

# 0.0.53
* File custom section debug info under the section name, and skip the empty root entry when a bundle has no root lepus code.

# 0.0.52
* Support serializing decoded CSS descriptors into CSS text.

# 0.0.51
* update supported lynx version to 4.2

# 0.0.50
* Optimize lepusNG external debugInfo size

# 0.0.49
* Add optional encode performance tracing to NAPI and WASM APIs, returning per-stage durations in `EncodeResult.trace`.

# 0.0.48
*  Skip unsupported patterns in TypeSpecification instead of throwing for lepus bytecode optimization

# 0.0.47
* Encode custom section CSS with its embedded compiler options

# 0.0.46
* add lepusng bytecode optimization

# 0.0.45
* support lepusng var defs outside to reduce package size when targetSdkVersion greater or equal to 4.1

# 0.0.44
* enhance lepus ir passes with module-level immutability analysis to eliminate more redundant loads, branches, and movs

# 0.0.43
* fix incorrect assignment elimination under optional chaining when IR optimization is enabled 

# 0.0.42
* fix lepus crash when multiple closures capture a reassigned toplevel variable

# 0.0.41
* fix lepus bytecode optimization register overflow and add debug prints when Lepus bytecode optimization flag is set

# 0.0.40
* Support CSR attributesArray entries using the kind-based static, slot, and spread schema.

# 0.0.39
* delete aggregate template pass in lepus ir pass to optimize parse time.

# 0.0.38
* Include custom section CSS in diagnostics output

# 0.0.37
* Support CSS !important in parsing, cascade, and inline styles

# 0.0.36
* fix segment fault while decode template without pageConfig

# 0.0.35
* fix customSections encoding types.

# 0.0.34
* optimize lepus bytecode phase 2;

# 0.0.33
* fix encode JsBytecode issue.

# 0.0.32
* Support encoding and decoding template attribute arrays, slot indices, and object-form template entries.

# 0.0.31
* add lepus IR optimize module to optimize lepus bytecode;

# 0.0.30
* enlarge wasm MAXIMUM_MEMORY to 4G;

# 0.0.29
* Introducing cli command for `@lynx-js/tasm`;

# 0.0.28
* Support parsing comma-separated keyframe key lists in CSS keyframes (e.g., "0%,50%,100%" or "from, to"), which are flattened into multiple keyframe entries sharing the same style properties.

# 0.0.27
* Update supported lynx version to 3.7

# 0.0.26
* fix `Module.__malloc` not found issue. #5150

# 0.0.24
* Optimize the encoding process of CSS, unsupported CSS properties will not stop the encoding process.

# 0.0.23
* Support render functions for framework to load lazy CSS with `__LoadStyleSheet` and `__AdoptStyleSheet`.

# 0.0.22
* Change `path.resolve` to `require.resolve` for webpack pre-bundle

# 0.0.21
* supports to resolve `compilerOption` in a tasm file.

# 0.0.20
* support LEPUS_Eval with filename for sourcemap.

# 0.0.19
* add renderer functions for exposure control `stopExposure` and `resumeExposure`.

# 0.0.18
* fix encode error with `experimental_enableQuickjsByteCode`.

# 0.0.16
* Using `macOS-latest` runner to publish tasm artifact.

# 0.0.14
* add renderer functions for event handle `__AddEventListener`, `__RemoveEventListener`, `__CreateEvent`, `__DispatchEvent`, `__StopPropagation` and `__StopImmediatePropagation`.

# 0.0.13
* Support encode keyframe information in style objects into template for simple styling.

# 0.0.12
* Fix the issue that `StyleObjects` are not encoded as parsed `CSSValues` when `enableParallelElement` is false.

# 0.0.11
* add renderer functions for simple styling mode `__CreateStyleObject`, `__SetStyleObject` and `__UpdateStyleObject`.

# 0.0.10
* remove `FeatureCount` from template_codec module.

# 0.0.9
* add 'enableSimpleStyling' to compileOptions. And support encode style objects into template for simplified styling mode.

# 0.0.8
* support new css properties: `offset-path`, `offset-distance`, `offset-rotate`.

# 0.0.7
* support `decode_wasm` to resolve a tasm file.

# 0.0.6
* support `decode_napi` to resolve a tasm file.

# 0.0.5
* Update supported lynx version to 3.2

# 0.0.4
* Update supported lynx version to 3.0

# 0.0.3
* support compile `@lynx-js/tasm` as wasm binary.
