# Page Memory Reporting Design

This document describes `schema_version=14` of `lynxsdk_performance_entry_memory_v2`.
Page observations aggregate cached values without querying producers on demand.
Their schedule does not depend on app foreground state or page visibility.
The primary metric is an equal-weight mean of planned observations, published
once per instance (Q1.1). The same summary provides total-memory,
page-attributed BTS, and MTS means/peaks (Q1.2-Q1.6). Destruction publishes a
pending summary without measuring memory again.

Related documents:

- [Global reporting design](./memory_monitor_reporting_design.md): resident
  pages, shared VMs, bundle-local MTS pools, exited-page residuals, and
  concurrent same-key instances.
- [Query guide](./memory_monitor_query_guide.md): complete query recipes.
- [Property reference](./memory_monitor_property_registration.md): property
  types and conditional emission rules.
- [MemoryMonitor](../memory_monitor.h): monitoring questions and interfaces.

## 1. Goals and primary metric

The page event answers which page keys have high memory per instance. The global
event answers which objects keep contributing to process memory and how much
concurrent instances of the same key consume together. The two event types have
separate schedules and reporting rules.

The page event combines fixed observation points with one summary per instance:

```text
early observations = up to six template-phase points + up to nine completion-phase points
M = sum of observed page-memory values at due planned points
    / number of observed planned points
page memory score in MiB = PCT95(M) / 1048576
```

Each instance contributes one M, with no weighting by lifetime, event count, or
number of observations. A page exiting before completion at 1.5s uses its
template-phase 0s and 1s observations. If both are 300MiB, it contributes 300MiB: do not scale by
1.5/20, fill the remaining window with zeros, or estimate memory at exit.
Early summaries require more than 1000ms between Shell creation and logical exit.
An eligible page can still contribute a single anchor observation when less
than a second elapses between template end and exit. Stratify by completion
state and active window duration when comparing pages.

Name the main leaderboard **“P95 of early planned page-memory means.”** It is
a low-cost screening metric based on available caches, not a real-time curve,
lifetime peak, exclusive PSS, or post-GC live memory. Page events do not collect
process PSS. Cache freshness and measurement error require separate validation.

## 2. Anchor and fixed schedule

### 2.1 Two report-thread anchors

The first `loadBundleEnd` starts the template phase immediately. Normal loads and
reused engines deliver the same timing key. On the first completed
`pipeline/loadBundle` entry, the monitor cancels remaining template-phase
deadlines and starts the completion phase at 0s. Both anchors use report-thread
monotonic receipt time. Reload, visibility changes and duplicate notifications
never start another phase. The global residency deadline still uses creation + 10min.

### 2.2 Planned points and event budget

| Phase | Plan in seconds from this phase's anchor | Summary contribution |
| --- | --- | --- |
| Before completion | 0, 1, 2, 3, 5, 8 | All due points; retain them while waiting for completion or exit |
| After completion | 0, 1, 2, 3, 5, 8, 12, 16, 20, 40, 60, 120, 300, 600, 1800 | First nine points; publish at the 20s boundary or on earlier logical exit |

A single one-shot timer runs both phases sequentially. The first 8s deadline
does not publish a summary. A page exiting without completion publishes its
saved template observations on normal teardown even if it waited minutes.

`page_scheduled_sample_rate` (default 0.1, conditional on global process
selection) controls delivery of up to 6 + 15 scheduled rows. Every globally
selected instance still observes the points and can publish one joint summary.
Normally it rides the completion phase's 20s row. Without scheduled delivery,
or on an earlier exit, it uses a standalone `early_summary` row.

When scheduled delivery is enabled, each observation enters the event queue
immediately, including observations during the Shell's first 1000ms.

`phase_offset_ms` selects a fixed point within one phase. On a completion-phase
row, `scheduled_offset_ms = min(first_load_complete_delay_ms, 8000) + phase_offset_ms`.
For a completion at 35s, the template 8s and completion 0s rows both have
`scheduled_offset_ms=8000`; their completion flags and phase offsets distinguish them.

### 2.3 Delayed and missed points

The schedule uses monotonic time. Visibility and show/hide notifications neither
mean page exit nor reset the anchor.

If suspension or reporter congestion delays a timer, the pending point is
reported with its planned `scheduled_offset_ms`. Further deadlines that have
already elapsed are skipped. One current cache value must not be copied into
several missed historical points.

For eligible summaries, mean and peak fields require every due planned point:

| Rule | Limit |
| --- | --- |
| Required planned-point coverage | 100% |

The monitor does not report or reject scheduling delay. These observations still
use cached producer values and do not prove that every source measured memory at
the exact planned time.

## 3. Accounting and engine capabilities

### 3.1 Reusing `memory_records_`

`MemoryMonitor` sums non-BTS record categories and ignores `detail_` for flat
telemetry aggregation. It then obtains BTS attribution independently:

```text
bts = GetInstanceBtsMemoryUsage(instance_id)
if bts == max(size_t):
    bts = owned-VM heap from kCategoryBTSEngine

page_accounted = sum(non-BTS record.size_bytes_) + bts
```

A BTS record need not exist before a shared slot is consulted. A missing shared
VM returns the sentinel and selects the standalone record path. RuntimeManager
owns creation and binding order.

When a shared BTS record exists, refresh replaces its VM-heap value with the
page's current attributed slot value. This keeps later
`ReportMemoryUsage()` iteration source-agnostic: the cached BTS record
already represents this page rather than the whole shared VM.

An owned VM without a BTS record, or a JSC VM without heap support, contributes
no BTS bytes to the page total. Producers must provide balanced allocation
deltas and values representable by the record types.

Source callbacks update per-category records and call `ReportMemoryUsage`.
It refreshes after 16ms while Trace is active, otherwise after 60s, including
builds without Perfetto. Forced updates bypass the interval. Scheduled page
observations, the initial anchor, and global queries also call
`RefreshMemoryUsage` and reset the last-refresh timestamp. Each refresh
updates `InstanceState::memory_usage` and the BTS component already included in
that total. Before a global snapshot, every active page with a live
`MemoryMonitor` refreshes from its current category records. Pages without one
retain the existing aggregate while their shared BTS component is recomposed
from current slot caches, so shared heaps remain deduplicated without querying
QuickJS on demand.

Once the page has logically exited or its registry entry is gone, further
scheduled observations stop. Summary delivery does not execute this accounting
path or read the global registry.

### 3.2 Single page-memory scope

```text
Owned BTS:
  page memory = Element + MTS heap + BTS heap + platform UI

Attributable shared QuickJS:
  page memory = Element + MTS heap + this page's slot + platform UI
```

Do not assign a shared heap to every page or divide it evenly among active
pages. Common, Unknown, and Overflow bytes cannot be attributed precisely to
one page instance.

| Scenario | Page BTS value | Page total |
| --- | --- | --- |
| Standalone QuickJS with a heap record | Owned heap | Includes the owned heap |
| Shared QuickJS with a valid sampled slot | Slot bytes, including measured zero | Includes the slot |
| Shared QuickJS with tracking unavailable or an overflow page | Unavailable | Omits BTS |
| Shared V8/JSVM | Unavailable per page | Omits BTS; whole heap remains in the global event |
| JSC | Unavailable | Omits BTS |
| Architecture explicitly disables BTS | Not applicable | Omits BTS |

LepusNG/QuickJS MTS heaps belong to their pages. Other MTS context types have no
measured MTS heap in this monitor, so their page totals omit that contribution.
Runtimes still owned by a bundle-local `MTSRuntimePool` are not page instances.
Their reported heaps appear only in `lynxsdk_memory_mts_pool` and process
accounting; they never contribute to page `current_mts_heap_bytes`,
`GlobalMemoryUsage.total.mts_bytes`, or page `total_bytes`.
Use `mts_context_type`, `bts_runtime_type`, and `bts_shared` to define comparable
cohorts.

SDK-accounted bytes have coverage limits for shared images, textures, global
caches, and platform estimates. Their sum need not equal physical resident
pages.

## 4. Configuration and freshness

### 4.1 Observation time versus measurement time

Aggregation time is when the report thread combines caches. Producer measurement
time is when each source actually reads its memory. Reading a cache does not
update its true measurement time.

Identical values at multiple planned points mean that the observed cache is
unchanged, not that underlying engine usage is unchanged. An `OnGC` callback name
alone does not make a page observation a post-GC sample. Global exited-page
residuals separately require the engine's full-GC flag and strict comparison of
measurement and exit times.

### 4.2 Cohort dimensions

The global process draw enables Element, MTS, BTS, and QuickJS slot collection.
Lynx UI has one additional process-level draw. The event exposes that decision
as `lynx_ui_memory_enabled`; no other source-enablement or source-completeness
fields are needed.

Scheduled rows always expose `current_page_memory_bytes` and four numeric
components. Missing records contribute zero to these fields. This intentionally
trades per-row completeness states for a simpler contract:

- keep `lynx_ui_memory_enabled` fixed to decide whether UI is in scope;
- filter `mts_context_type=1` when MTS heap contribution is required;
- filter `bts_runtime_type="quickjs"` and use `bts_shared` when attributable BTS
  is required;
- use the global VM event for whole shared V8/JSVM heaps.

These dimensions do not prove freshness or that asynchronous images have
finished loading. The page event has no evidence sufficient to select a real-time
measurement cohort.

### 4.3 Summary failure denominator

Anchored pages with a Shell lifetime above 1000ms are eligible for the single
early summary. Compare received
unique summaries with and without `early_sample_mean_memory_bytes` to measure
planned-point coverage. Missing values remain in the denominator rather than
being silently retried. Scheduling delay and reload do not invalidate a
summary.

## 5. Early planned-sample mean and peak

Let D be the actual delay from template end to first load completion, and T
the reported `early_window_target_duration_ms`. Durations are in milliseconds.

```text
without completion: T = clamp(exit - template_end, 0, 8000)
with completion:    T = min(D, 8000) + clamp(end - completion, 0, 20000)
mean = sum(all observed early values from both phases) / number of those values
peak = maximum of the same values
```

### 5.1 Required observations

The three accumulators (page total, BTS and MTS) each track up to 15 distinct
early observations. An immediate completion can produce two 0ms readings.
At an exact transition deadline, keep a template point already observed;
otherwise completion cancels that point. Points due strictly before the
transition remain required. At exit, all points due through logical exit
are required. Missing or invalid due observations suppress the affected
mean and peak while preserving the summary marker. No exit measurement or
backfill is performed. Late points from 40s onward never enter early statistics.

### 5.2 Complete-window comparison

For a full completion window across both summary carriers select
`has_first_load_complete=1`, a present mean/peak, and
`T = min(D, 8000) + 20000`. A simple fixed-filter cohort is D >= 8000 and
T = 28000. It contains only pages whose entire template window elapsed.
Select `has_early_usage_summary=1 AND has_first_load_complete=0` for pages
that exited without completing; their initial scheduled rows alone cannot
establish their eventual completion state.

### 5.3 Early peak query (Q1.2)

Select `has_early_usage_summary=1` and a present
`early_sample_peak_memory_bytes`. Group by `page_key` and calculate
`PCT95(early_sample_peak_memory_bytes)`; P50/P90/P99 use the same field.
Each instance contributes one maximum of its observed early points, including
valid zero. For complete-window comparisons, apply the joint duration criterion above.

Keep target-duration and UI/runtime cohorts fixed. The denser initial schedule
improves the opportunity to observe loading spikes, but caches can miss
transients between points or before the template-end anchor. Later
scheduled values and teardown values do not enter the early peak.

### 5.4 Early BTS queries (Q1.3/Q1.4)

Select the unique summary and require
`early_sample_mean_bts_attributed_bytes` or
`early_sample_peak_bts_attributed_bytes`. Group by `page_key` and calculate the
desired percentile. These fields use exactly the same due points and
completeness gate as the total-memory fields.

The BTS value is a standalone private heap or the page's tracked shared
QuickJS slot. It is not the whole shared VM heap. Keep runtime type, sharing,
and target-duration cohorts fixed; unsupported or unattributed shared runtimes
remain numeric zero.

### 5.5 Early MTS queries (Q1.5/Q1.6)

Select the unique summary and require `early_sample_mean_mts_heap_bytes` or
`early_sample_peak_mts_heap_bytes`. Group by `page_key` and calculate the
desired percentile. These fields use the same planned points as the total and
BTS fields, but an independent accumulator.

Keep `mts_context_type` and target-duration cohorts fixed. Unsupported or
unavailable MTS records remain numeric zero. The peak covers scheduled cache
observations rather than a continuous MTS measurement.

## 6. Destruction and once-only publication

### 6.1 Delivering saved observations

At each phase's 0s observation, `MemoryMonitor` saves identity metadata.
Planned observations accumulate statistics. Destruction emits
`report_kind=early_summary` only if the summary is still pending:

```text
cancel the page timer
if there is no anchor, the summary was published, or Shell lifetime <= 1000ms: skip the summary
use saved identity, planned-sample statistics and end time
capture the completed event by value and enqueue it with OnEvent
release monitor state
Shell's controller-destruction task explicitly calls Flush(instance_id)
```

The same saved-summary path runs at the early-window boundary for processes
without scheduled delivery. Its target duration includes the template prefix
and the 20s completion window. It consumes the same once-per-instance budget,
even when missed observations invalidate the statistics.

This path does not call `RefreshMemoryUsage` or read records, `last_usage_`,
slots, VMs, or `GlobalMemoryMonitor`. Runtime teardown and GC cannot change saved
observations. An end summary therefore carries neither `current_*` values nor
`scheduled_offset_ms`.

[LynxShell::Destroy](../../../../shell/lynx_shell.cc) records logical exit and
calls `OnInstanceDestroyed` once. Pages without attributable shared slots can be
removed immediately. The performance and runtime actors continue independent
asynchronous teardown; neither must wait for an exit measurement.

`SetExitTime` supplies the logical bound used to determine which planned points
were due. Direct destruction without that time uses the destruction timestamp;
the fallback may include additional due points and omit the mean when those
points were not observed.

The template-end observation saves the initial engine identity. First load
completion refreshes it, including any BTS binding established in between.
Pages that exit before completion retain the engine identity saved at template end.
The page key initially uses the [URL fallback](../../memory_page_key.cc) if
the host `page_id` is empty or `unknown`. The first-load observation,
subsequent page observations and global samples share at most three host
lookups per instance, at least 3 seconds apart. An earlier observation reuses
the cached key without using an attempt.
Exit may use a remaining attempt after the same interval. The first valid
ID updates the live key and any unpublished end summary; the last `page_key`
written to the event supplies the value in the reported dictionary.
Earlier observations are never reissued. Summary publication needs no lookup
after instance cleanup, and same-key instances are still measured separately.

### 6.2 Publication outcomes

| Scenario | Summary carrier | Result |
| --- | --- | --- |
| Shell lifetime ≤1000ms | None | Only scheduled rows are eligible for delivery |
| Eligible page exits before completion or within 20s after completion | `early_summary` | Summarize saved planned points |
| Page reaches its normal 20s observation with scheduled delivery | 20s `scheduled` | No additional summary at destruction |
| Page reaches the window boundary without scheduled delivery | `early_summary` | No scheduled rows or additional summary at destruction |
| 20s observation races with exit | Reporter-thread publication state | Publish once, without a new exit observation |
| Sampling fails | The applicable carrier without mean/peak | Do not publish a second summary to retry |
| No anchor | None | No empty summary or primary-score entry |
| 20s point is missed | A delayed planned callback or end summary | Missing points invalidate the summary; no backfill |

`has_early_usage_summary` identifies the one carrier. Later scheduled rows use
0 and omit summary metrics. Fixed-point queries select `scheduled`; an end
summary is not memory at exit.

Event deduplication is provided by the data platform. Crashes, OOM, or forced
termination may bypass destruction, so received summaries cannot prove coverage
of every short, high-memory page.

## 7. Page-key leaderboard and quality gates

Q1.1 cached-memory mean query:

```text
event = lynxsdk_performance_entry_memory_v2
schema_version = 14
has_early_usage_summary = 1
early_sample_mean_memory_bytes EXISTS

group by page_key
metric = PCT95(early_sample_mean_memory_bytes) / 1048576
```

Fix platform, SDK/build, experiment, and sampling configuration. Do not take PCT
over all raw events, average per-offset P95s, or divide the sum of every
instance's sample sums by the sum of every instance's sample counts. Those
operations change instance weighting.

P95 is a percentile, not 95% confidence. More users do not remove systematic
source or cache error.

Illustrative quality thresholds to validate for a deployment:

| Check | Suggested starting point |
| --- | --- |
| Summaries with a mean in the last 7 days | At least 1000 |
| Distinct users in the same cohort | At least 200 |
| Mean-emission rate | At least 90%, also checked by target-duration strata |
| Stability | At least 3 days with at least 200 valid summaries each |
| Daily versus 7-day score difference | Within 20% as a diagnostic, not a statistical guarantee |

Actual sample size means summaries, not weighted event counts. Instances from
the same user/process are correlated; rigorous confidence intervals need
clustered analysis. A 256MiB threshold can be a screening example, not an engine
safety limit. Sparse, low-coverage, or stale/unknown-freshness groups require
investigation rather than a low-memory label.

For summary success, let A count received unique summaries and B count rows with
emitted summary metrics. B/A is collection success among received summaries,
not end-to-end delivery.

Include missing-point failures in A. Pages without an anchor emit no page-memory
summary, so their coverage needs a separate lifecycle denominator.

Stratify target duration:

| Stratum | Duration |
| --- | --- |
| Under 5s | 0 <= T < 5000ms |
| 5–10s | 5000 <= T < 10000ms |
| 10–20s | 10000 <= T < 20000ms |
| 20–28s | 20000 <= T <= 28000ms; use the completion-window criterion in section 5 |

Visit-duration mix affects this metric. Good long-window coverage does not prove
short-page coverage.

## 8. Fixed points and the global complement

```text
event = lynxsdk_performance_entry_memory_v2
schema_version = 14
report_kind = scheduled
has_first_load_complete = 1
phase_offset_ms = 5000

group by page_key
AVG / PCT95 / PCT99(current_page_memory_bytes)
```

This cohort need not survive until 20s or have a primary summary. Include zero.
Do not combine different offsets or end summaries with the fixed-point cohort.
Later offsets select longer-lived pages; subtracting two offsets' P95s is not
same-instance growth. Fix UI/runtime dimensions to keep the available-record
scope comparable.

The full 20s comparison, sampled peak, and tail P99 provide complementary views.
P99 needs more observations, and a sample maximum is not a stable tail estimate.

Page means describe individual instances. Twenty concurrent instances of one key
at 10MiB each can still consume 200MiB in aggregate. Global same-key queries use
the selected group's total and N/n weight; their raw PCT does not inherit the
page summary's equal-instance interpretation. These overlapping views must not
be added or forced into one score.

## 9. Flat event properties

See the [page-property table](./memory_monitor_property_registration.md#page-event-lynxsdk_performance_entry_memory_v2)
for the fixed properties and dynamic UI category properties.

Common identity and carrier properties:

```text
schema_version
lynx_ui_memory_enabled
page_key
mts_context_type
bts_group_id
bts_runtime_type
bts_shared
report_kind
has_first_load_complete
first_load_complete_delay_ms (after completion only)
```

`MemoryMonitor` reads `bts_group_id` directly from `InstanceState::group_id`;
it is not a generic event parameter. Scheduled rows use the current value,
while standalone early summaries retain the value from first load completion,
or from template end if the page exits before completion.

Use platform event metadata for calendar dates and deduplication, not a direct
conversion from monotonic time.

Scheduled observations:

```text
scheduled_offset_ms
phase_offset_ms
current_page_memory_bytes
current_element_count
current_element_bytes
current_mts_heap_bytes
current_bts_attributed_bytes
current_platform_ui_bytes
current_graphics_bytes
```

Every scheduled row carries the element count, total and four memory components.
Missing records remain numeric zero; use UI/runtime dimensions to interpret them.
Combining component percentiles cannot produce the percentile of their sum.

When UI collection is enabled, each UI category also contributes its cached
byte size under a key formed by replacing `-` with `_` and appending `SizeBytes`
(for example, `x-viewpager-ng` becomes `x_viewpager_ngSizeBytes`). These fields
retain zero values and are absent from saved end summaries. They describe the
UI subtotal and must not be added to it again.

`current_graphics_bytes` is the subset of UI memory selected by
[`IsGraphicsMemoryCategory`](../../memory_graphics.cc). The open-source
implementation selects no categories. The field includes the whole matching
category, including UI base memory, and is not a GPU-residency measurement.
UI producers keep the existing byte-count and detail callbacks. One additional
byte-count callback receives the collection's identity-based set of shared
owners. Its default calls the existing byte-count callback, so ordinary
components do not need to override it. Components with shared memory add their
owner to the set and include its shared bytes only on the first occurrence.
Every UI's private bytes and instance count are retained.
Deduplication is local to each collection and spans category names. Diagnostic
reads do not change reporting state. The reporter applies each successful UI
collection as a complete snapshot, removing categories owned by the previous
UI snapshot that are now missing, including when the snapshot is empty. Records
from other producers are retained. An unavailable collection does not replace
the previous snapshot. Detail strings are not used for accounting.
UI collectors send the reserved `kUIMemorySnapshotBegin` record, the collected
records, and `kUIMemorySnapshotEnd` through the existing single-record update
interface in one reporter-thread task. `MemoryMonitor` buffers these records
until the end sentinel, then replaces the UI snapshot and reports once.
An empty batch clears the previous UI snapshot. Sentinels never enter memory
accounting. Updates outside a batch retain their incremental behavior.
Platform UI collectors set `MemoryRecord::is_ui_` when constructing records.
`MemoryMonitor` preserves this flag independently of the batch sentinels.
UI totals, graphics totals, per-category UI fields, and snapshot cleanup
use this flag rather than inferring UI ownership from category names. Other
records still contribute to page totals without contributing to UI totals.
The graphics subtotal is already included in UI and page totals. It is emitted
only on scheduled rows; early summaries do not gain graphics statistics.

On Android and iOS, the first screen and later page updates request a full UI
snapshot when UI memory collection is enabled. Those requests share a two-second
delay. Once a complete snapshot contains a graphics category with at least one
UI instance (even at zero bytes), the C++ monitor requests another full UI
snapshot after five seconds without an update. While Memory Trace is recording,
the delay is one second. Starting Memory Trace shortens a pending five-second
wait; if the UI is already collecting, the monitor waits for its reply.
After recording stops, the next complete snapshot uses five seconds again.
The platform collects on the UI thread and uses the usual shared-owner
deduplication. Ordinary pages have no refresh timer; a snapshot with
no graphics instances or page teardown cancels it. Scheduled page observations
still read the latest cache without waiting for the UI thread. A component
whose getter returns an estimate contributes that estimate, not a GPU heap query.

Summary properties:

```text
has_early_usage_summary
early_window_target_duration_ms
early_sample_mean_memory_bytes
early_sample_peak_memory_bytes
early_sample_mean_bts_attributed_bytes
early_sample_peak_bts_attributed_bytes
early_sample_mean_mts_heap_bytes
early_sample_peak_mts_heap_bytes
```

Incomplete summaries omit all means/peaks instead of emitting zero.
The complete-window comparison reuses these properties.

## 10. Ownership and delivery

`MemoryMonitor` owns bounded state: Shell creation time, phase anchor, next point,
timer, source caches, three accumulators, one publication flag, and saved identity.
Publishing the summary releases its saved identity.

Producers measure on their owning threads. Category-record combination,
accounting, summary aggregation, and event construction happen on the report
thread. Callbacks update source records; the page schedule reads those records
without requesting a cross-thread all-source snapshot or inferring GC
confidence.

Events use [EventTracker](../../../event_report/event_tracker.cc):

```text
EventTracker::OnEvent(builder)
  SetName("lynxsdk_performance_entry_memory_v2")
  SetInstanceId(instance_id)
  SetProps(...)  // flat properties
```

Regular events are queued for a later flush. Shell's controller-destruction task
releases the controller, lets `MemoryMonitor` publish its saved summary, then
explicitly calls `EventTracker::Flush(instance_id)`. The performance controller
does not rely on a shell actor's automatic post-invocation flush for this step.

Builders capture completed values, never a monitor that may be destroyed before
the builder runs. Delivery remains asynchronous and cannot guarantee arrival
after a forced process termination.

## 11. Numerical examples

Assume template end coincides with Shell creation and all due points are available.
The first four rows describe pages without completion; the final row has immediate completion:

| Planned seconds / exit second | Observations in MiB | Count | Mean in MiB |
| --- | --- | ---: | ---: |
| 0, 1 / 1.5 | 300, 300 | 2 | 300 |
| 0, 1 / 1.5 | 100, 200 | 2 | 150 |
| 0 / 0.5 | 300 | 1 | No early summary |
| 0, 1, 2, 3, 5, 8 / 8.5 | 100, 200, 300, 400, 500, 600 | 6 | 350 |
| 0; then 0, 1, 2, 3, 5, 8, 12, 16, 20 / later | All 100 | 10 | 100 |

The second row contributes 150MiB even if actual exit-time usage is 300MiB or GC
has reduced it to zero. Changes after the last planned point are unobserved.

With a template reading of 80 followed by completion readings
`80,620,80,80,80,80,80,80,80`, the combined mean is 134MiB and the
sampled peak is 620MiB. Neither guarantees capture of the true instantaneous peak.

## 12. Validation scope

Behavioral validation should cover:

- Duplicate load completion, later pipelines, actual FMP, and reload having no
  effect on the existing window.
- Shared-heap records replaced by page slots, including valid zero and missing
  attribution.
- V8/JSVM subtotals and unsupported JSC/MTS sources.
- Short windows, absent anchors, missing due points, and one-point summaries.
- Delayed callbacks remaining valid without backfilling skipped points.
- Once-only publication when 20s and destruction race.
- A 1s total/BTS/MTS peak enters Q1.2/Q1.4/Q1.6 while larger values from 40s
  onward cannot alter it.
- Both runtime/monitor teardown orders; cleared records, changed slots, or a
  removed global entry must not alter saved observations.
- Producer updates without events or aggregate-page refresh, followed by
  aggregate refresh at the next scheduled observation or active Trace emission.
- Global snapshots refreshing active pages from source records changed between
  scheduled observations.
- Deferred flush and explicit destruction flush preserving captured values.

Cache-error experiments should compare independent memory trajectories with
callback caches while varying callback thresholds, delivery delay, silent
intervals, and slot attribution changes at constant heap size. Evaluate
fixed-point error, mean error, page-key ranking, and mean-emission rates by
target duration.

Simulations validate the modeled workload and query implementation, not actual
producer freshness, background scheduling, short-page delivery, or production
distributions. Those require runtime evidence. Distinguish disabled sources,
missing caches, and usable but old caches instead of filling unknowns with zero.
