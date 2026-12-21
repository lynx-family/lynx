---
id: android-fragment-platform-rendering
type: module-design
status: active
title: Android fragment platform rendering
depends-on: [shared-create-view-scheduler]
---

## Responsibility

The Android fragment renderer adapts components without native fragment hosts through LynxUI. Eligible adapted UIs are prepared concurrently with element-tree flush; native renderers can exist before their Java hosts. This overlaps construction and safe initial-property processing without delaying native-only layout bookkeeping.

## Threading boundary

Eligibility requires the existing environment and owner create-view-async switches plus Behavior opt-in. Native fragment hosts, root reuse, context-free owners and fallback view reuse remain synchronous. Behavior opt-in remains responsible for component-specific construction and property-setter safety.

Each `PlatformRendererContext` owns a shared `CreateViewScheduler<ScopedGlobalJavaRef<jobject>>`, following the `shared-create-view-scheduler` contract. A renderer retains its opaque `TaskRef`. The first operation requiring a Java host calls `Consume`, which claims work that has not started, assists LIFO preparations from the active flush snapshot while an in-flight worker is unfinished, and falls back synchronously on main (`CreateMode::kFallback`) without blocking if the worker is still running after assistance, finalizing only the requested host on main exactly once. Assistance never invokes Java finalizers or publishes another renderer. An engaged empty result completes an abort; `nullopt` can reject preparation already on the same UI stack, so the renderer keeps its TaskRef until successful consumption or teardown. It clears the pending reference before Java finalization. Parent/child attachment requires both hosts. Consuming only inside the display-list callback is insufficient because rebuilding sublayers can attach views first. Workers cannot depend on main-thread completion, and late background completions are discarded without blocking UI.

## Flush snapshots

`NativePaintingCtxAndroid::BeforeFlush`, called by `Flush`, drains `TakeBatch` on the producer before handing operations to `DynamicUIOperationQueue`. The first normal operation of each producer flush reserves a snapshot slot. Before transfer, that slot receives the snapshot and a high-priority UI operation activates it. The normal-operation marker reactivates the same snapshot because the dynamic queue may coalesce multiple producer flushes, running all their high-priority operations before any normal operations. Without this marker, later work could replace the assistance snapshot for an earlier host dependency.

A normal reset operation ends every producer flush, including layout-only flushes without `FinishTasmOperation`. `FinishTasmOperation` retains its Java notification and queue-status ordering; resetting only there would either miss layout-only batches or precede later host dependencies. Empty snapshots also establish a boundary. There is no cross-flush queue accumulation: submissions after `TakeBatch` remain for the next producer flush. A nested flush may replace/reset active assistance, but the shared scheduler retains the snapshot belonging to an already-running wait. Queue operations and in-flight consumption retain the scheduler, not a raw painting-context pointer; workers retain only their task and JNI payload. Context destruction resets active assistance and continues to reject host publication.

## Initial properties

Preparation follows the legacy C++-scheduled `createViewAsync` sequence: construct the UI, attach events and gestures, and process the complete initial properties on the preparation thread (worker or assisting UI thread). Adapted initial properties arrive as named PropBundle properties, not compact style buffers. One `StylesDiffMap` backed by the original property map is reused for construction, the single property pass, and after-props processing; there is no property-name partition, routing copy or per-property wrapper.

After-props hooks, transition and keyframe animation completion, and owner publication run on main. Behavior opt-in is responsible for setter safety, including inherited setters that affect shared registries, as in legacy asynchronous creation. Publication checks do not roll back preparation-time registry side effects. Legacy LynxUI creation is unchanged.

## Lifetime

JNI references retain preparation inputs across flush and consumption. Teardown and Java UI owner replacement prevent prepared completions from publishing into obsolete UI state. Discarding an unpublished or partially initialized preparation releases its task/JNI references without adding a `LynxUI.destroy()` call or a component lifecycle callback. This preserves legacy asynchronous-creation behavior; `supportCreateAsync` does not authorize an additional abort lifecycle. Already-published UIs retain the normal owner destruction path. Releasing preparation references alone does not guarantee reclamation of component-private resources. Renderer binding, hierarchy changes and destruction remain main-thread operations. Renderer operations, including component construction, property setters and after-props hooks, must not call `LynxView.destroy()`. Enforcement of access to host lifecycle APIs and general reentrant hierarchy-teardown protection are outside this module. Java rechecks owner/context validity before further setters or publication. No FCP improvement is inferred from unit-test success; latency claims require device measurements.

Element IDs are unique, with one native renderer per ID; same-ID renderer replacement is not a supported contract. Queued work arriving after teardown is rejected at entry. Destruction of an initialized renderer uses `DestroyPlatformRenderer`; a renderer without an initialized host only unregisters and drops its pending preparation, without invoking public host destruction or adding an unpublished UI destruction callback.

## Verification

`DeferredRendererPreparationTest` uses the real native renderer with injected scheduler dispatch. It covers native-only registration/layout caching, first-host-use finalization, teardown before first host use, reentrant finalization and late teardown, coalesced flush snapshots, preparation-only LIFO assistance, retry after same-stack preparation rejection, and reset after a layout-only flush. The batch tests exercise `NativePaintingCtxAndroid` and `DynamicUIOperationQueue`; deterministic native scheduler tests separately cover worker ownership and nested-wait mechanics. JNI tests require a rebuilt Android native test library before execution results apply to this integration.
