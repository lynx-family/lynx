# Host Script Runtime (HSR)

Host Script Runtime (HSR) is Lynx's optional, programmable debugging and
AI-facing inspection interface. It runs isolated process-level JavaScript
controllers across Lynx execution domains (`bts`, `mts`, `ui`) to intercept
NativeModules, View lifecycle operations, and resource fetches, drive live
`LynxView` instances, and inspect runtime state over global CDP (`session -1`).

## Architecture

- **Core C++ runtime** (`core/shell/host_script/`): process-wide domain
  lifecycle (`ProcessRuntime`), synchronous interceptor chains, View proxy
  registry (`LynxViewRegistry`), resource hooks, and value snapshots.
- **Embedded JS bootstrap** (`js_libraries/host-script-core/`): framework/tool
  realm isolation, interceptor validation rules, and persistent debug ledgers
  compiled into `hsr_core_js_embedded.cc`.
- **Global CDP agent** (`devtool/lynx_devtool/agent/domain_agent/inspector_hsr_agent.*`
  and `devtool/lynx_devtool/protocol/custom_cdp_docs/HSR/`): routes
  `HSR.loadScript` and `HSR.evaluate` on global session `-1` without requiring
  an active page session.
- **Public JS/TS SDK** (`oliver/host-script/`, `@lynx-js/host-script`): public
  runtime APIs, typed wrappers, and `LynxUpdateMeta` helpers for scripts
  running inside HSR.
- **AI Agent Skill** (`ai/skills/lynx-host-script-runtime/`): standalone
  `hsr-runtime.d.ts` declarations, API guide, error-code parity checks, and
  global CDP protocol guide (`references/cdp-protocol.md`).

## Platform support matrix

HSR stays out of default production builds unless a host opts in:

| Platform | Module / Target | Status | How to enable / build |
| --- | --- | --- | --- |
| Android | `platform/android/lynx_host_script` (`org.lynxsdk.lynx:lynx-host-script`) | Available | Opt-in Gradle module `:LynxHostScript` (`enable_android_host_script = true`). Call `LynxHostScriptRuntime.install()` on the UI thread after `LynxEnv.init(...)`. Pass `-Penable_android_host_script=true` to include Android HSR instrumentation tests. |
| iOS | `platform/darwin/ios/lynx/host_script` (`LynxHostScriptRuntime`) | Available (core runtime & Podspec) | Opt-in Podspec target generated via `python3 tools/ios_tools/generate_podspec_scripts_by_gn.py --root . --target //platform/darwin/ios/lynx:lynx_host_script_podspec` (or `--enable-host-script`). Call `[LynxHostScript install]` on the main thread after configuring `LynxEnv`. |
| HarmonyOS | — | Planned | Core C++ runtime is platform-neutral; HarmonyOS platform bindings are not wired yet. |
| Desktop (macOS / Windows / Linux Embedder) | — | Planned | Core C++ runtime and native unit tests build on desktop hosts; embedder platform hooks are not wired yet. |

## Verification

- **Core JS bootstrap check**: `node js_libraries/host-script-core/scripts/build.mjs --check`
- **JS/TS SDK package smoke & strict type tests**: `pnpm --dir oliver/host-script test:package`
- **AI skill evaluation suite**: `node ai/skills/lynx-host-script-runtime/evals/run_evals.mjs`
- **Native C++ unit tests**: `host_script_interceptor_unittests_exec`, `process_runtime_unittests_exec`, `host_script_module_interceptor_unittests_exec`, and `devtool_agent_unittest_exec`

## License

Apache License 2.0. See [LICENSE](../../../LICENSE).
