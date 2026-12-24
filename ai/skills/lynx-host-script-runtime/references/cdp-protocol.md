# HSR Global CDP Protocol: loadScript, evaluate and runtime events

Host Script Runtime (HSR) exposes a process-level Chrome DevTools Protocol (CDP)
domain (`HSR`) over the global DevTool session (`session -1`). AI agents and
debugging tools use these methods to load scripts, evaluate expressions, and
receive unsolicited runtime messages without binding to a single page VM.

Protocol schemas live under `devtool/lynx_devtool/protocol/custom_cdp_docs/HSR/`:

- `HSR.loadScript` (`methods/loadScript.yaml`)
- `HSR.evaluate` (`methods/evaluate.yaml`)
- `HSR.messageReceived` (`events/messageReceived.yaml`)

## Transport boundary and default behavior

When the optional HSR addon (`org.lynxsdk.lynx:lynx-host-script` on Android or
`LynxHostScriptRuntime` on iOS) is not installed or bound, the default platform
transport returns `-32000: HSR runtime is not connected`. Invalid parameters
return `-32602`.

Once the optional HSR addon is installed and connected:

- `HSR.loadScript` accepts `{ "thread"?: "bts" | "mts" | "ui", "source": { "type": "inline", "script": string } | { "type": "url", "url": string } }`.
  It replaces only the target thread context while keeping other contexts and
  live `LynxView` instances intact. Passing an empty inline script unloads that
  context. It completes with `{}` once synchronous entry execution finishes, or
  returns a non-empty error message on failure.
- `HSR.evaluate` accepts `{ "thread"?: "bts" | "mts" | "ui", "expression": string }`.
  It evaluates in the existing target context and returns
  `{"valueType":"json","value":<json>}` for JSON-serializable values (including
  `null`) or `{"valueType":"undefined"}` for JavaScript `undefined`. Exceptions,
  Promise/thenable results, and non-serializable values return an error.

URL source examples:

```json
{"source":{"type":"url","url":"https://example.com/host.js"}}
{"source":{"type":"url","url":"file://host:/data/host.js"}}
```

All external resource locations use `type: "url"`. The CDP transport preserves
the URL verbatim and delegates fetching to the platform resource fetcher
(`LynxGenericResourceFetcher.fetchResource` on Android, `LynxTemplateProvider`
on iOS).

## Runtime integration boundary

Platform adapters implement
`GlobalDevToolPlatformFacade::HandleHSRScript(request, callback)`.

- Calls enter on the DevTool thread.
- The callback signature is `(Json::Value result, const std::string& error_message)`.
  Errors take precedence over `result`.
- The callback may run on any thread; `InspectorHSRAgent` dispatches the reply
  on the DevTool thread with the original CDP request id.
- Each request must complete once. Dropping a callback without invoking it
  produces an error response.
- Holding a callback keeps the request pending; client timeout does not
  interrupt JavaScript execution.

## Runtime-to-agent events

Native host or runtime code can publish unsolicited events from any thread:

```cpp
GlobalDevToolPlatformFacade::GetInstance().SendHSRMessageReceived("ready");
```

The facade emits the following event on the DevTool thread over global session
`-1`:

```json
{"method":"HSR.messageReceived","params":{"message":"ready"}}
```

`message` is an opaque string (empty strings are valid). The event has no
request id and does not complete any pending `HSR.loadScript` or `HSR.evaluate`
request. Delivery follows the active global DevTool channel with no additional
buffering or replay.

## Schema entry

`LoadHSRScriptFromSchema(params, callback)` normalizes launch/schema parameters
into the same runtime request boundary:

```json
{"target":"script","script":"globalThis.count = 1;"}
{"target":"url","url":"https://example.com/host.js"}
{"target":"url","url":"file://host:/data/host.js"}
```

Decode query parameters once, reject duplicate or conflicting fields, and post
the normalized request to the DevTool thread.

## Native unit test verification

`InspectorHSRAgentTest.*` verifies CDP dispatch, parameter validation,
cross-thread callbacks, duplicate/abandoned replies, runtime errors, and
unsolicited `HSR.messageReceived` events:

```sh
tools/env.sh gn gen out/hsr --args='enable_unittests=true enable_inspector=true enable_napi_binding=true use_flutter_cxx=false is_asan=false is_debug=true enable_testbench_recorder=true enable_testbench_replay=true'
tools/env.sh ninja -C out/hsr devtool_agent_unittest_exec
out/hsr/devtool_agent_unittest_exec --gtest_filter='InspectorHSRAgentTest.*'
tools/env.sh python3 devtool/lynx_devtool/protocol/scripts/update_cdp_metadata.py --check
```
