# Memory Monitor Query Guide

Page-event queries use schema 14; global-event queries use schema 13.
The standard event UI recipes use top-level property filters, grouping,
aggregates, and arithmetic **between aggregate results**. They do not require
bitwise operations, cross-event joins, or custom row-wise expressions.

The question overview is also documented in [memory_monitor.h](../memory_monitor.h).
For full property types and emission conditions, see the
[property reference](./memory_monitor_property_registration.md).

## Event timing and reporting rules

“Reporting time” here means when the monitor constructs an event and hands it to
EventTracker. Queueing, flush, and platform delivery occur afterward. Arrival
time must not be interpreted as the exact observation time.

### Enablement and collection

When monitoring configuration is first initialized, `global_sample_rate`
determines process inclusion. The decision remains fixed for that process.
The default is 0: no monitoring events are produced unless enabled.

Element, MTS, BTS, bundle-local MTS pool, and QuickJS slot tracking follow the
global process decision. UI memory collection has its own process draw.
The page event plus `lynxsdk_memory_process` and `lynxsdk_memory_page` emit
`lynx_ui_memory_enabled`; keep it fixed when querying their page-memory totals.

`page_scheduled_sample_rate` separately controls scheduled page-event delivery.
It defaults to 0.1 and is drawn once per process, conditional on global
selection and independently of UI collection. It leaves planned observations,
early-summary statistics/delivery, and global events unchanged.

Allocations, frees, Element/UI updates, and engine memory callbacks refresh
caches without emitting these telemetry events themselves.
`mts_threshold_mb` and `bts_threshold_mb` configure engine cache
updates, not event triggers or forced GC.

### Page event: `lynxsdk_performance_entry_memory_v2`

Page schema 14 starts one phase at the first `loadBundleEnd` and a second at the
first completed `pipeline/loadBundle`. Completion state is observed on the report
thread. Q1 early summaries require a Shell lifetime strictly greater than 1000ms,
measured from creation to logical exit. Q2 scheduled rows are eligible from
the first observation. Q3 residency continues to start at page creation.

For historical 5s comparisons, select schema 13 with `scheduled_offset_ms=5000`.
For schema 14 select `has_first_load_complete=1 AND phase_offset_ms=5000`.
Keep `report_kind=scheduled` in both queries. Early-summary percentiles use
different baselines: schema 14 also includes observations before completion
and can include instances that exit without completing.

| Carrier | Reporting time | Per-instance rule |
| --- | --- | --- |
| `scheduled`, `has_first_load_complete=0` | 0, 1, 2, 3, 5, 8 seconds after template end, until completion | Up to six rows in selected processes |
| `scheduled`, `has_first_load_complete=1` | 0, 1, 2, 3, 5, 8, 12, 16, 20, 40, 60, 120, 300, 600, 1800 seconds after completion | Up to 15 rows in the same processes |
| `scheduled` with `has_early_usage_summary=1` | Normally the completion phase's 20s observation; if delayed, the first planned callback that actually reaches 20s | Selected processes publish the summary once alongside that point's current-memory fields |
| `early_summary` with `has_early_usage_summary=1` | At the same window boundary when scheduled delivery is disabled, or at monitor destruction if still pending | Summarize saved observations once; no extra measurement or current-memory/offset fields |

Planned-point rules:

- Elapsed time drives the schedule regardless of visibility, foreground state,
  or interaction. A late callback reports its pending point; further elapsed
  deadlines are skipped, not backfilled.
- Logical exit or missing page state stops scheduled observations. There are no
  planned offsets beyond 1800s.
- Reload neither resets the anchor nor affects the schedule or summary.
- `current_page_memory_bytes` is emitted on scheduled rows and sums all
  available page records. Missing MTS/BTS contributions remain absent from
  that sum rather than invalidating the row.
- A page without a template-end anchor has no page schedule or summary, but can
  participate in global accounting and residency.

Early-summary rules:

- Combine up to six observations before completion and nine afterward, each with
  equal weight. Target duration sums actual phase durations capped at 8s and 20s.
  A gap after the initial 8s contributes neither time nor readings.
- Select `has_early_usage_summary=1 AND has_first_load_complete=0` for instances
  exiting without completion. The summary is pending until normal teardown.
- `first_load_complete_delay_ms` on completed rows measures the full delay.
  After completion, `scheduled_offset_ms = min(delay,8000) + phase_offset_ms`.
  For fixed-offset distributions filter on completion state and `phase_offset_ms`.
- At destruction, Shell's saved exit time bounds the summary when available;
  otherwise destruction time is used. Shell then flushes queued page events.
- Only early planned observations enter the equal-weight total/BTS/MTS means
  and sample peaks. Summary-metric emission requires every due point to have
  been observed.
- Incomplete summaries still publish their summary marker and window but omit
  all means/peaks. They consume the same once-per-instance budget.
- After summary publication, destruction adds no page event. Crashes, OOM, and
  forced termination may bypass destruction, so not every instance necessarily
  delivers a summary.

See the [page design](./page_memory_monitor_reporting_design.md) for details.

### Global snapshot events

The first enabled page, shared-VM, or bundle-local pool registration starts an
**8-second process poll** and installs a memory-pressure listener. Registration
itself does not immediately generate a snapshot; polling generates one only on
a trigger.

| Trigger | Condition | Emitted analysis events |
| --- | --- | --- |
| Timer | `time_interval_sec` deadline; default 300s | `lynxsdk_memory_page`, `lynxsdk_memory_page_residual`, `lynxsdk_memory_vm_stat`, `lynxsdk_memory_mts_pool`, and `report_kind=sample` QuickJS events, when each has an eligible sample |
| PSS | Positive PSS reaches a higher high-water bucket | `lynxsdk_memory_process`; default bucket width is 256MiB |
| Memory warning | Platform pressure level above NONE | Contributes an endpoint to `lynxsdk_memory_persistence`; each notification queues a snapshot |
| QuickJS overflow | First page-slot allocation failure | `lynxsdk_memory_vm_quickjs` with `report_kind=slot_overflow`, once per VM lifetime |

Trigger and collection rules:

- Timer and PSS in one poll share one collected snapshot but produce their
  independently qualified events. The PSS high-water bucket begins at zero, so
  the first poll can cross multiple buckets.
  Peaks between polls may be missed; suspension and reporter congestion delay
  detection.
- Warning and overflow requests queue independently. They do not automatically
  merge into the next timer/PSS snapshot or reset its deadline.
- Disabling timer/PSS does not disable warnings, slot events, or residency.
- Each snapshot independently selects at most one active page, one all-engine
  shared VM, one QuickJS VM, one bundle-local MTS pool, and one confirmed
  positive-residual exited page.
  Page/VM draws are uniform in their respective populations; exited pages use
  positive-byte proportional sampling. An ineligible analysis event is omitted.
- Trigger VM details describe the cause, not a random sample, and can differ
  from the sampled VM.
- Page and QuickJS data use caches; shared V8/JSVM heaps are queried on their
  owning JS threads with a 1s timeout. Failure or timeout suppresses the process
  event and that VM sample's heap fields, while its lifecycle/reuse fields
  remain usable.
- Page/VM creation, exit, destruction, and full-GC callbacks do not themselves
  request additional lifecycle snapshots. Subsequent snapshots read residuals.
  The process poll continues after individual pages exit.

### Residency event: `lynxsdk_memory_page_residency`

In processes selected by both `global_sample_rate` and
`page_residency_sample_rate`, each page creation enrolls one 600000ms
observation, including pages that never finish loading. The process poll
checks the earliest deadline before scanning. Due instances are combined by
`page_key` and reported `vm_name`.
Instances without a known VM name remain in the cohort and omit `vm_name`.

- Each instance is evaluated once. Duplicate registration/reload does not
  restart its window.
- Early exits wait until the original deadline. Only a completed process
  observation window contributes to `evaluated_page_count`; termination before
  completion contributes neither count.
- `alive_page_count` includes instances whose exit is later than the fixed
  deadline, or that have not exited. Exit exactly at the deadline is not alive.
  A late poll changes delivery time, not the evaluation timestamp.
- Active instances use the key available at evaluation; exited instances use
  the key saved at exit. A global sample can resolve a key before first load.
- The VM name is saved when the page binds to a registered VM, so even a page
  that exits before its deadline is counted under that name. These rows have no
  trigger, PSS, memory, or random-sample details.
  Counts are actual counts in selected processes, without page weights.
- Residency needs no additional heap/PSS query. The same poll may independently
  produce snapshot-derived events. Termination after a deadline but before
  polling/delivery can still lose data.

See the [global design](./memory_monitor_reporting_design.md), and the
[page](../memory_monitor.cc), [global](../global_memory_monitor.cc), and
[sample aggregation](../memory_monitor_data.h) implementations.

## Common query settings

| Setting | Value or rule |
| --- | --- |
| Page event | `lynxsdk_performance_entry_memory_v2` |
| Global events | `lynxsdk_memory_process`, `lynxsdk_memory_page`, `lynxsdk_memory_page_residency`, `lynxsdk_memory_page_residual`, `lynxsdk_memory_persistence`, `lynxsdk_memory_vm_stat`, `lynxsdk_memory_vm_quickjs`, `lynxsdk_memory_mts_pool` |
| Version | Page: 14; global: 13 |
| Cohort | Fix SDK/build, date range, platform, experiment, and source configuration |
| Event deduplication | Provided by the data platform; no monitor-owned deduplication fields |
| Timer cohort | Encoded by production of the page, residual, VM-stat, and sampled QuickJS events |
| Valid PSS | Encoded by production of `lynxsdk_memory_process` |
| Units | Divide bytes by 1048576 for MiB; multiply fractions by 100 for percent |

### Page identity

`page_key` uses the first nonempty host `page_id` other than `unknown`. Until
then it uses [the normalized URL](../../memory_page_key.cc). The first lookup
pins the fallback; if the URL itself was missing, the first nonempty fallback
can still fill it. Multiple instances may share a key.

For memory event attribution, the reporter makes **at most three host lookups
per instance, including the first lookup**, with at least 3 seconds between
lookups. Earlier observations use the cached key without spending an attempt.
Page observations can retry even if scheduled event delivery is disabled.
Global timer draws can retry for a live page, VM page binding or module-cache
creator. Multiple draws of the same instance in one snapshot use one lookup.
Exit can use a remaining attempt after the same interval. The first valid ID
stops lookups for monitoring attribution; after three misses the URL fallback
remains, even if the host later supplies an ID. Trace metadata is independent.

Rows already emitted under the fallback stay there. Later rows and an
unpublished early summary can use the host ID. The timer page row uses the
keys cached before the draw for both `page_key` and its group statistics.
IDs discovered by that draw or the VM/creator draws affect subsequent page
rows. A peer whose ID is still missing can remain in a different group.

A nonempty monitoring label takes precedence in `vm_name`. The fallback is the
group ID for shared QuickJS/JSC or the RuntimeManager name for V8/JSVM.
If the effective name consists entirely of ASCII digits (`0`–`9`), the VM
events report `#number#`. For example, `0` and `0012` group together; `-1`
and `feed_12` stay unchanged. Use `vm_name = "#number#"` to select this group.
Each VM still contributes independently with its original sampling weight.
Compare like SDK builds; older builds can report the digits instead. The page event's
`bts_group_id` identifies a business group and can differ from `vm_name`; do
not use it to match a Q7.1 VM name to pages.

Bundle-local pools first use their template URL as `page_key`. Before a
snapshot, the monitor finds the lowest active instance ID whose original URL
exactly matches that template URL, resolves the instance's host page ID once,
and freezes it for the pool. Pools without a current match retain the URL
fallback and retry later. `LynxGlobalPool` is excluded by its separate
construction path.

Unless a recipe explicitly specifies a population-wide denominator, numerator
and denominator use identical filters and groups.
If SUM is unavailable, `AVG(field) × non-null count(field)` expresses the same
sum. Do not substitute the event count of an unrelated field.

### Units, grouping, and denominators

Q3 survival is a fraction; its memory subquestion is a byte-snapshot
contribution. Q5/Q6 A/B values are mean bytes. Q6 A alone is cumulative residual
burden in **byte-snapshots**, not one page's size and not Q7 byte-time.

Display A and B separately to check grouping. A UI label such as “event A” does
not establish that B shares the same group. Query B independently with the
same settings and compare each group. A population-wide denominator would
change a group mean into a contribution relative to that population.

For multiple days, combine sums before division; do not average daily A/B.
Display actual rows and independent processes. SUM(weight) estimates population
scale; it is not the number of independent observations.
Identity rules can vary by build, so fix the build or use an explicit key mapping.

### Fixed sampling configuration

`MEMORY_MONITOR_CONFIG` is a compact comma-separated key/value list, for
example:

```text
global_sample_rate,1,lynx_ui_sample_rate,1,page_scheduled_sample_rate,0.1,page_residency_sample_rate,0.1,pss_threshold_mb,256
```

The supported independent keys are `global_sample_rate`,
`lynx_ui_sample_rate`, `page_scheduled_sample_rate`, `page_residency_sample_rate`,
`time_interval_sec`, `pss_threshold_mb`, `mts_threshold_mb`, and `bts_threshold_mb`. The format
does not use sections, dots, or `=`. It does not trim whitespace. An incomplete
final pair, unknown key, or invalid value is ignored; a later duplicate key
replaces the earlier value.

`global_sample_rate` controls process inclusion.
`lynx_ui_sample_rate` is conditional on that process decision. The resulting
`lynx_ui_memory_enabled` value is emitted on events whose totals can include UI
memory, so UI-inclusive and UI-excluded processes can be queried separately.

`page_scheduled_sample_rate` defaults to 0.1: 0 suppresses scheduled rows and
1 enables them for every globally selected process. Its decision is independent
of `lynx_ui_sample_rate`. Effective inclusion for Q2 scheduled rows is
`global_sample_rate * page_scheduled_sample_rate`; Q1 summaries retain
`global_sample_rate`. Do not infer summary coverage from scheduled-row counts
or restrict Q1 to either carrier.

`page_residency_sample_rate` defaults to 0.1: about 10% of globally selected
processes enroll all their pages. The draw occurs once per process, independently
of UI and scheduled-page sampling. Set it to 0 to skip residency observations
or to 1 to enroll every globally selected process. Only Q3.1 and Q3.3 use
`global_sample_rate * page_residency_sample_rate`; Q3.2 still uses the global
process sample. Sampling the event again after SDK delivery further
reduces the observed counts. Forced monitoring enables all gates.

Within an equal-inclusion-probability cohort, AVG/PCT does not need division by
the process sampling rate. Mixing equally sized populations sampled at 0.01 and
0.1 gives roughly ten times as many events from the latter. N, N/n, V, and
residual weights correct object selection inside a process, not process
selection.

### Available-record accounting

Page memory has one scope:

```text
page memory = sum(all available non-BTS memory records)
            + owned BTS heap or attributable shared QuickJS slot
```

No per-source validity state is emitted. A missing record contributes nothing to
the sum. This keeps every page in the cohort but can underestimate pages whose
MTS is not LepusNG/QuickJS or whose BTS is JSC/shared V8/shared JSVM. Use
`mts_context_type`, `bts_runtime_type`, and `bts_shared` to form comparable
runtime cohorts. Use `lynx_ui_memory_enabled` to choose whether UI is part of the
configured scope.

Component fields are diagnostics and are always numeric. A zero can mean a
measured zero or that no record was available; the runtime/configuration
dimensions define the intended cohort. Shared VM whole heaps remain available
through Q5 and are not copied into each page.

## Q1. Which pages have high memory per instance?

### Q1.1 Early mean memory

Use `lynxsdk_performance_entry_memory_v2`:

```text
has_early_usage_summary = 1
AND early_sample_mean_memory_bytes EXISTS
```

Group by `page_key`, calculate `PCT95(early_sample_mean_memory_bytes)`, and sort
descending. Each instance contributes one mean regardless of duration, sample
count, or event count. Do not restrict `report_kind`: full-window summaries
can use either carrier depending on the scheduled-delivery decision.

- Short-page comparison: add `early_window_target_duration_ms < 5000`.
  A 3-second high-memory page is not scaled by 3/20.
- Complete-window comparison: require an emitted mean, completion, and target duration equal to 20000 + min(first_load_complete_delay_ms, 8000). With simple filters, use delay >= 8000 and target duration = 28000 for the full two-phase cohort.
- Quality: compare summaries with an emitted mean against all received summary
  rows after platform deduplication.

A page with 0s/1s values of 100/200MiB that ends at 1.5s contributes 150MiB.
A page reaching template end at age 800ms and exiting at age 1200ms can
contribute its single 240MiB observation. The same page exiting at age 1000ms
contributes its scheduled row when selected and skips the early summary.
Bytes assigned to Unknown or unavailable runtime
sources can reduce the page's value; see Q10 and keep runtime cohorts fixed.

This metric is a distribution of instance means. It is not P95 of all raw
events, the mean of per-offset P95s, or a lifetime peak.

### Q1.2 Early peak memory

Use `lynxsdk_performance_entry_memory_v2`:

```text
has_early_usage_summary = 1
AND early_sample_peak_memory_bytes EXISTS
```

Group by `page_key`, calculate `PCT95(early_sample_peak_memory_bytes)`, and sort
descending. P50/P90/P99 can use the same field. Divide by 1048576 for MiB.
Each instance contributes one maximum across the due early points of both phases. Do not restrict `report_kind`; full-window
summaries use either the 20s scheduled row or a standalone `early_summary`.

Keep UI/runtime dimensions and target-duration cohorts fixed as in Q1.1. For
a complete two-phase cohort using fixed filters, require completion, delay >= 8000 and target duration = 28000.
Short pages contribute the maximum of the planned points before exit; missing
due points omit the peak. Include measured zeros.

This is the peak of sampled caches: transients between points or before the
template-end anchor can be missed. Longer observed windows provide
more opportunities to observe a high value. Later scheduled rows and teardown
values do not enter this peak.

### Q1.3 Early mean BTS memory

Use `lynxsdk_performance_entry_memory_v2`:

```text
has_early_usage_summary = 1
AND early_sample_mean_bts_attributed_bytes EXISTS
```

Group by `page_key`, calculate
`PCT95(early_sample_mean_bts_attributed_bytes)`, and sort descending. Each
instance contributes one equal-weight mean over the same due points as Q1.1.
Keep `bts_runtime_type`, `bts_shared`, and target-duration cohorts fixed.

This is page-attributed BTS memory: a standalone runtime contributes its private
heap, while a tracked shared QuickJS runtime contributes the page slot. Shared
whole-VM heaps are intentionally excluded and remain a Q5 metric. Unsupported or
unattributed shared runtimes contribute numeric zero, so runtime cohorts must not
be mixed.

### Q1.4 Early peak BTS memory

Use `lynxsdk_performance_entry_memory_v2`:

```text
has_early_usage_summary = 1
AND early_sample_peak_bts_attributed_bytes EXISTS
```

Group by `page_key`, calculate
`PCT95(early_sample_peak_bts_attributed_bytes)`, and sort descending. Each
instance contributes one maximum over the same planned observations as Q1.2.
Use the same runtime, sharing, and target-duration cohorts as Q1.3. The value is
a sampled attributed-memory peak, not a continuous peak or a shared VM heap.

### Q1.5 Early mean MTS memory

Use `lynxsdk_performance_entry_memory_v2`:

```text
has_early_usage_summary = 1
AND early_sample_mean_mts_heap_bytes EXISTS
```

Group by `page_key`, calculate `PCT95(early_sample_mean_mts_heap_bytes)`, and
sort descending. Each instance contributes one equal-weight mean over the same
due points as Q1.1. Keep `mts_context_type` and target-duration cohorts fixed.
Unsupported or unavailable MTS records contribute numeric zero, so context
types must not be mixed.

### Q1.6 Early peak MTS memory

Use `lynxsdk_performance_entry_memory_v2`:

```text
has_early_usage_summary = 1
AND early_sample_peak_mts_heap_bytes EXISTS
```

Group by `page_key`, calculate `PCT95(early_sample_peak_mts_heap_bytes)`, and
sort descending. Each instance contributes one maximum over the same planned
observations as Q1.2. Use the same context and target-duration cohorts as Q1.5.
The value is a sampled MTS heap peak, not a continuous peak.

## Q2. Fixed points and source diagnostics

### Q2.1 Page-memory fixed points

Use `lynxsdk_performance_entry_memory_v2`:

```text
report_kind = scheduled
AND has_first_load_complete = 1
AND phase_offset_ms = 5000
```

Group by `page_key` and calculate AVG/PCT95 of `current_page_memory_bytes`.
Change the offset to study a different point; do not mix offsets into an
instance distribution.

Keep `lynx_ui_memory_enabled`, `mts_context_type`, `bts_runtime_type`, and
`bts_shared` fixed as required by the analysis. The total is always emitted,
including zero.

### Q2.2 MTS-only page ranking

Keep the scheduled/offset conditions and require:

```text
mts_context_type = 1
```

Group by `page_key` and `bts_runtime_type`, then calculate AVG/PCT95 of
`current_mts_heap_bytes`.

### Q2.3 BTS-only page ranking

Use the same scheduled/offset conditions and add:

```text
bts_runtime_type = "quickjs"
```

Group by `page_key`, `bts_runtime_type`, and `bts_shared`, then calculate
AVG/PCT95 of `current_bts_attributed_bytes`.

- Standalone QuickJS contributes its page-owned whole heap.
- Shared QuickJS contributes its page slot and requires actual slot tracking
  plus slot data.
- Shared V8/JSVM and JSC have no page-key BTS attribution; query their whole
  heaps by VM name in Q5.
- A page whose architecture explicitly disables BTS contributes zero BTS bytes.

### Q2.4 VM-only fixed-point mean from MTS+BTS

For supported QuickJS MTS/BTS rows:

```text
report_kind = scheduled
AND has_first_load_complete = 1
AND phase_offset_ms = 5000
AND mts_context_type = 1
AND bts_runtime_type = "quickjs"
```

Group by `page_key`, `bts_runtime_type`, and `bts_shared`:

| Metric | Expression |
| --- | --- |
| A | `SUM(current_mts_heap_bytes)` |
| B | `SUM(current_bts_attributed_bytes)` |
| C | Event count after identical filters, or non-null count of `current_mts_heap_bytes` |
| Mean VM-only bytes per instance | `(A+B)/C` |

Because A/B/C use identical rows, `(A+B)/C` equals AVG(MTS+BTS) over those rows.
Shared QuickJS still requires actual slot attribution.

Top-level aggregates cannot derive `PCT95(MTS+BTS)`:
`PCT95(MTS)+PCT95(BTS)` is not the combined-value P95. Without backend row-wise
expression support, name the primary view “Mean VM-only page memory at 5s” and
display separate MTS and BTS P95s.

### Q2.5 Graphics-memory page ranking

Use `lynxsdk_performance_entry_memory_v2` with:

```text
schema_version = 14
AND report_kind = scheduled
AND has_first_load_complete = 1
AND phase_offset_ms = 5000
AND lynx_ui_memory_enabled = 1
AND current_graphics_bytes EXISTS
```

Group by `page_key`, keeping the common cohort settings fixed:

| Metric | Expression | Meaning |
| --- | --- | --- |
| A | `AVG(current_graphics_bytes) / 1048576` | Mean graphics memory per observed instance, in MiB |
| B | `PCT95(current_graphics_bytes) / 1048576` | Graphics-memory P95, in MiB |
| C | `SUM(current_graphics_bytes) / 1048576` | Cumulative sampled contribution, in MiB-snapshots |
| D | Event count after identical filters | Number of observed instances at this offset |

Sort by B descending to find pages with high graphics-memory P95; compare A
and D alongside it. Sort by A for mean per-instance cost, or by C for cumulative
observed contribution. C also grows with traffic and is not simultaneous memory
usage or a sampling-corrected population total.

Keep zero values in all four metrics. Adding `current_graphics_bytes > 0`
instead describes only instances with a positive graphics observation and
changes the denominator. Change the offset to study another point, but do not
mix offsets: only instances observed at the chosen point enter this ranking.
`early_summary` rows have no graphics mean or peak.

The field measures cached memory attributed to graphics categories, including
their UI base memory; it is not GPU-resident memory. Shared owners are counted
once within each page collection, without deduplication across pages. It is
already included in `current_platform_ui_bytes` and `current_page_memory_bytes`,
so do not add it to either total. Builds whose graphics classifier selects no
categories report zero; keep the build and classification rules fixed.
On Android and iOS, a UI snapshot containing a graphics component requests
another collection after five seconds without a new snapshot (one second while
Memory Trace is recording). The fixed-point event does not wait for that
collection or force the component to recalculate.

## Q3. Which pages remain resident after creation?

### Q3.1 Survival within a complete observation window

Event: `lynxsdk_memory_page_residency`.

```text
residency_threshold_ms = 600000
```

Group both aggregates by `page_key`:

| Metric | Expression | Meaning |
| --- | --- | --- |
| A: surviving instances | `SUM(alive_page_count)` | Evaluated instances still logically alive at creation + 10min |
| B: evaluated instances | `SUM(evaluated_page_count)` | Instances whose processes completed the 10min observation |
| Survival fraction | `A/B` | Conditional page-instance survival; display as a percentage |

Each instance is evaluated once. Reload does not add another instance. Sum all
rows for each `page_key`, including rows without `vm_name`, to retain the
original counts across VMs. A batch may now contain more rows for the same
page key, but each instance is still counted once. Counts are actual counts in
residency-selected processes, not weighted page samples. Compare raw A and B
only at the same process sampling rates. A/B needs no sampling-rate correction
within a fixed-rate cohort.

An early exit waits until its original deadline before B can increment. If the
process completes the window, it contributes A=0/B=1; if it ends before the
window completes, neither count is contributed. Thus a page that survives every
eligible window has 100% survival regardless of short-process frequency.
Process age exceeding 10min is insufficient: the window begins at this page's
creation.

No timer, presence, or memory-validity filter is needed. All engines and
never-loaded pages participate. Survival does not imply visibility,
interaction, or permanent retention.

The 8-second poll normally adds up to about 8 seconds of detection delay;
suspension can add more. Evaluation uses recorded logical exit time and treats
an exact-deadline exit as not alive. Active keys are read at evaluation; exited
keys were saved at exit.

Show A, B, row count, and independent process count. Do not display a ratio for
B=0. Date filters select report delivery periods, so combine A/B sums across
days. This is conditional instance survival, not user UV or a probability of
remaining forever.

Example: of 100 creations, 60 processes end too early and 40 complete the window.
If all 40 pages survive, the result is 40/40=100%; if 10 of those pages exit
early, it is 30/40=75%.

### Q3.2 Resident-page memory contribution

Event: `lynxsdk_memory_page`.

```text
page_age_ms >= 600000
```

Group by `page_key`:

| Metric | Expression |
| --- | --- |
| A: cumulative resident-memory contribution, descending | `SUM(page_memory_bytes_weighted)` |
| B: observable resident instance-snapshots | `SUM(active_page_count)` |
| Auxiliary mean instance size in MiB | `A/B/1048576` |

The page was selected uniformly from all N active instances. Retain N after
filtering to resident pages. A has units of byte-snapshots and combines instance
count, size, and repeated presence. A/B estimates individual size.

For comparisons across traffic scales, fix the baseline process-snapshot volume
or normalize by all baseline timer snapshots. A is not current global memory.
Shared common overhead and exited residuals are excluded. Keep UI and runtime
cohorts fixed because unavailable MTS/BTS records can lower page values. Do not
use Q3.1's one-time evaluation count as this denominator or add this page view
to whole VM heaps.

### Q3.3 Which pages on a given VM name are likely to survive 10 minutes?

```text
Event:    lynxsdk_memory_page_residency
Filter:   schema_version = 13 AND residency_threshold_ms = 600000
          AND vm_name = "default_lynx_group"
Group by: page_key
A = SUM(alive_page_count)
B = SUM(evaluated_page_count)
C = A / B
```

Sort by **C descending** to find page keys likely to remain alive. Show A, B
and the number of independent processes; use a minimum B appropriate to the
traffic before ranking. Sort by **A descending** to find the businesses
contributing the most long-lived instances in the residency-selected processes.
Keep the global and residency sampling rates fixed when comparing those counts.
A high rate on one or two observations is different from a frequently used
page with many survivors.

Each instance whose process completed its creation-based 10-minute window
contributes once to B. If it exited at or before the deadline it contributes
zero to A, even if its VM has since been destroyed. A surviving instance
contributes one to A. Incomplete windows contribute to neither. Learning
the VM name does not restart the window. This measures page survival from
creation, not time since VM binding or time as the VM's only live user.

Use builds carrying `vm_name` on this event. It is the same effective name
used by `lynxsdk_memory_vm_stat` (including `#number#` for ASCII digit-only
names); multiple physical VMs and engine types can share it. No heap, slot,
or engine-type filter is needed. Older rows and pages with no known VM name
cannot be attributed to a named group. They still count in unfiltered Q3.1.
A pre-created runtime restores its VM binding when it attaches to a live
Shell. A short-lived VM that is gone before the reporter processes the
binding can still leave the instance in the unnamed cohort.

## Q4. Which pages consume memory through concurrent instances?

Event: `lynxsdk_memory_page`. No additional base filter is required.

Group by `page_key`:

| Metric | Expression |
| --- | --- |
| A | `SUM(page_group_memory_bytes_weighted)` |
| B | `SUM(active_page_count)` |
| C | `SUM(page_group_selection_weight)` |
| Mean concurrent memory when the key is present | `A/C` |
| Mean concurrent instances | `B/C` |

To focus on multiple instances, apply
`page_group_instance_count>=2` to every metric; use >=4 for at
least four concurrent instances.

Do not filter a whole group by the selected member's engine. Same-key groups can
contain different engines, and that filter changes the selection probability
without changing the recorded group weight.

For N active instances and n members of one key, group selection probability is
n/N and weight is N/n. Ordinary PCT of raw group memory does not correct that
probability. These recipes use directly configurable weighted means.

A high per-instance page score and high concurrent-group cost are different
findings. Many moderate-sized instances can exceed one large instance in total.

## Q5. Which shared VMs are large and long-lived?

### Q5.1 Heap contribution and mean VM size

Event: `lynxsdk_memory_vm_stat`.

```text
vm_age_ms >= 1800000
```

Group by `vm_name` and `vm_runtime_type`:

| Metric | Expression | Meaning |
| --- | --- | --- |
| A: contribution, descending | `SUM(vm_heap_bytes_weighted)` | Corrected heap contribution of same-name/type old VMs, in byte-snapshots |
| B | `SUM(vm_heap_selection_weight)` | Matching inverse selection weights, emitted only with a usable heap |
| Mean heap size | `A/B` | Corrected bytes per VM-snapshot |
| Mean heap size in MiB | `A/B/1048576` | Display value |

One VM is drawn uniformly from all registered shared VMs, including JSC and
missing heaps. Heap values and `vm_heap_selection_weight` are emitted
only when the selected VM has a usable heap for this snapshot. Therefore
`A/B=SUM(h×V)/SUM(V)` over exactly the measurable heap rows.

Filtering does not change the original weight. `shared_vm_heap_bytes_sum` is
the process total and must not be attributed to the selected VM name.
The ratio is an estimate across same-name objects, processes, and times, not one
unique VM, a maximum, a P95, concurrent same-name total, or growth.

Valid zero heaps are included. Missing/unsupported heaps have neither heap value
nor heap denominator and cannot be filled with zero. JSC remains usable for Q9
but cannot enter this heap cohort.
The final mean is not divided by the process sampling rate.

For example, 11,366,260.29 bytes is about 10.84MiB (11.37 decimal MB). A low mean
does not itself demonstrate undermeasurement: a few large heaps may coexist with
many small heaps. The measured engine heap is not page memory, PSS,
reserved virtual space, or all native engine overhead.

V8 reports `used_heap_size()`, JSVM reports `usedHeapSize`, and QuickJS reports
`LEPUS_GetHeapSize()`. QuickJS updates a callback cache; V8/JSVM queries wait
for at most one second during collection. Completeness does not prove cache
freshness.

Age>=30min does not mean idle. To study VMs unused by pages but still retained,
add to both metrics:

```text
vm_active_page_count = 0
AND vm_idle_ms >= 600000
```

Even that cohort does not alone prove a permanent leak. For the share of all
Android V8 snapshots and heap observed while idle, see
[Q9.6](#q96-how-often-is-android-v8-idle-and-how-much-heap-does-it-hold).

Possible explanations for a small mean:

- Many small same-name VMs can create a large cumulative A and a small A/B.
- Names pool objects, processes, and times; V8/JSVM RuntimeManager names can
  span business groups. Rare peaks are diluted by ordinary observations.
- Engine heap scope differs from PSS, page memory, reserved space, and
  native overhead.
- A QuickJS cache can miss later growth or overstate memory freed since its
  last update.
- V varies between snapshots, and finite-sample selection error remains.
- A population-wide denominator, mismatched grouping, or different validity
  filters can lower the ratio incorrectly.

Which explanation dominates requires same-cohort data. Display
`vm_heap_source_age_ms` and compare <=60000ms and <=300000ms subsets as
diagnostics. These filters change the population and are not default main-board
conditions. Missing source age is unknown, not zero.

Show A, B, actual rows, independent processes, and raw heap MIN/MAX together.
Within identical valid rows, positive-weight A/B must be between raw MIN/MAX.
Outside that range, inspect grouping, missing fields, and backend aggregation.
MAX is only the largest observed sample.

### Q5.2 Heap size percentiles

Event: `lynxsdk_memory_vm_stat`, with the same age filter as Q5.1:

```text
vm_age_ms >= 1800000
```

Group by `vm_name`, `vm_runtime_type`, and **`vm_selection_weight`**:

| Metric | Expression in MiB |
| --- | --- |
| A: P50 | `PCT50(vm_heap_bytes)/1048576` |
| B: P90 | `PCT90(vm_heap_bytes)/1048576` |
| C: P95 | `PCT95(vm_heap_bytes)/1048576` |
| D: P99 | `PCT99(vm_heap_bytes)/1048576` |

If grouping dimensions are limited, filter `vm_selection_weight` to one exact
integer, such as 1 or 2, then group by name/type. A range such as <=5 is not an
equal-probability stratum. Valid zero is already included. Show actual rows and
independent processes; sparse P99s are unstable.

Within one V stratum, each VM has probability 1/V, so ordinary PCT estimates
that stratum's **VM-snapshot heap distribution**. It is not one observation per
VM lifetime, and cache/quality/process-selection constraints still apply.

Removing V grouping gives the distribution of “one VM per process snapshot”:
each VM in a process with fewer VMs has higher inclusion probability.
It is not a corrected percentile of all VM-snapshots.

Do not take PCT of weighted heap, divide PCT(h×V) by PCT(V), or average stratum
P95s. Pooled percentiles require a weighted quantile using
`vm_selection_weight`; ordinary aggregates and arithmetic between their
results cannot express it. The stratified query needs no additional event fields.

### Q5.3 QuickJS VM residual contribution

Event: `lynxsdk_memory_vm_quickjs`, with:

```text
report_kind = sample
```

Use the emitted retained fields directly; their presence is the producer-side
completeness gate. Group by `vm_name`; this event is QuickJS-only and therefore
omits a redundant runtime-type property:

| Metric | Expression | Meaning |
| --- | --- | --- |
| A: cumulative residual contribution, descending | `SUM(vm_retained_bytes_weighted)` | Attributable VM residual burden in byte-snapshots |
| B: VM-snapshots | `SUM(vm_retained_selection_weight)` | Estimated count for the same valid cohort |
| Mean residual per VM in MiB | `A/B/1048576` | Includes confirmed zero-residual VMs |

Field presence enforces completeness: actual QuickJS tracking; valid slots and
full-GC data strictly after exit for every tracked exited page in that VM;
fewer than 253 allocated page slots; no allocation failure or untracked exit
history.

The raw value sums all qualifying exited-page slots in the VM; the weighted
value multiplies by the number of registered QuickJS VMs. Unknown is omitted
and confirmed zero is emitted.
Field presence already enforces completeness for the selected VM; another VM's
pending pages do not exclude it.

VM-age or cumulative-binding filters may be added to both A/B.
Unknown/Common/Overflow and unattributed bytes are excluded, so this is tracked
residual rather than all permanent VM leakage. It overlaps whole heap and Q6;
do not add those values.

Excluding saturated VMs omits heavily reused objects. Use Q9 capacity and Q10
Overflow views to expose that coverage boundary.

## Q6. Which exited pages retain memory after full GC?

Event: `lynxsdk_memory_page_residual`. Event production already requires a
confirmed positive residual and a positive selection weight.

Group both metrics by `leak_page_key` with identical filters:

| Metric | Expression | Meaning |
| --- | --- | --- |
| A: cumulative residual contribution | `SUM(shared_vm_tracked_exited_page_retained_bytes)` | Corrected same-key residual burden, in byte-snapshots |
| B | `SUM(leak_page_selection_weight)` | Estimated positive-residual page-snapshots |
| Mean post-full-GC positive residual | `A/B` | Corrected bytes per positive-residual page-snapshot |
| Mean in MiB | `A/B/1048576` | Per-page size leaderboard |

Name the mean view “Mean post-full-GC positive residual.” Every selected row
already has a valid full GC captured strictly after page exit. Show A, B, rows,
and independent processes. B=0 means no mean, not zero memory.

### Filter by subsequent page bindings

Add the same `leak_page_vm_post_exit_page_count=N` filter to A and B to select
residuals observed after N subsequent page bindings to that page's BTS VM.
Use `>=N` for a minimum-reuse view, or group by this field alongside
`leak_page_key` to compare means at different reuse counts. Keep the original
`leak_page_selection_weight`; do not renormalize after filtering.

The count is the VM's cumulative accepted binding count at residual selection
minus its count saved on logical page exit. It includes incomplete loads and
untracked/overflow pages. Pages bound before exit, other VMs, repeated property
updates, and reloads on the same binding do not count. Subsequent page exits do
not subtract from it; leaving and rebinding can add another binding.
The exit boundary follows reporter-accepted lifecycle notification order.

For example, select `N=0` for A's initial post-exit observation, then compare
`N>=20` for observations after at least 20 subsequent bindings. Apply identical
filters to both metrics and show both cumulative contribution A and mean A/B.
The residual still uses the latest qualifying full-GC slot value, while N is
captured at selection. N can increase before the next full GC, so this filter
does not ensure that the saved GC followed all N bindings.

### Which pages occasionally retain a large amount?

#### Newer builds with `leak_page_retained_bytes`

Find page keys with at least 16 MiB left in an exited page's slot after full
GC, observed when its VM has accepted at least two more bindings.

- **Event:** `lynxsdk_memory_page_residual` (`schema_version=13`). Select
  the app, platform, SDK build, and time range to investigate.
- **Global filters (A–D):** `leak_page_vm_post_exit_page_count >= 2` and
  `leak_page_retained_bytes` exists. This keeps rows without a raw slot size
  out of the denominators as well as the numerators.
- **Group by:** `leak_page_key`. Leave the page key unfiltered to rank all keys.

| Metric | Aggregation | Metric filter |
| --- | --- | --- |
| A | `SUM(shared_vm_tracked_exited_page_retained_bytes)` | None |
| B | `SUM(leak_page_selection_weight)` | None |
| C | `SUM(leak_page_selection_weight)` | `leak_page_retained_bytes >= 16777216` |
| D | `SUM(shared_vm_tracked_exited_page_retained_bytes)` | `leak_page_retained_bytes >= 16777216` |

Sort by **D descending** to rank keys by their cumulative large-residual
bytes across snapshots. Display `C/B` for the estimated fraction of positive
page-snapshots at or above 16 MiB and `D/A` for their share of the key's
residual bytes. Leave ratios undefined for a zero denominator. Show actual
threshold-hit rows and independent processes: an exited instance can recur
across snapshots, so `C/B` is not a leak probability per exit.

When C is positive, `D/C` estimates the weighted mean retained bytes per
page-snapshot that met the 16 MiB threshold. Display `D/C/1048576` in MiB.
Sort by `D/C` descending to find keys with the largest residuals **on average
when they hit**. A key can lead this ranking even if its hit fraction (`C/B`)
and cumulative contribution (D) rank low.

For example, 99 positive page-snapshots at 4 MiB and one at 50 MiB have a
mean of 4.46 MiB overall and 50 MiB among hits. The hit accounts for 1% of
those snapshots and about 11% of their bytes. Raw event counts and unweighted
percentiles overrepresent large residuals because selection is proportional
to bytes.

#### Older builds without `leak_page_retained_bytes`

Find page keys with at least 16 MiB of post-full-GC slot residual, observed
after at least two subsequent bindings to the same VM. The selected page's
size is `T/W`, where `T` is the process snapshot's confirmed residual total
and `W` is the selected page's inverse selection probability.

- **Event:** `lynxsdk_memory_page_residual` (`schema_version=13`). Select
  the app, platform, older SDK build, and time range to investigate.
- **Global filters (A–D):** `leak_page_vm_post_exit_page_count >= 2`,
  `shared_vm_tracked_exited_page_retained_bytes > 0` (T), and
  `leak_page_selection_weight > 0` (W). A missing binding count cannot
  qualify. No filter uses `leak_page_retained_bytes`.
- **Group by:** `leak_page_key`. Leave the page key unfiltered to rank all keys.

| Metric | Aggregation | Metric filter: standard event UI | Metric filter: per-event calculation or export |
| --- | --- | --- | --- |
| A | `SUM(shared_vm_tracked_exited_page_retained_bytes)` | None | None |
| B | `SUM(leak_page_selection_weight)` | None | None |
| C | `SUM(leak_page_selection_weight)` | `shared_vm_tracked_exited_page_retained_bytes >= 33554432` AND `leak_page_selection_weight <= 2` | `T/W >= 16777216` |
| D | `SUM(shared_vm_tracked_exited_page_retained_bytes)` | `shared_vm_tracked_exited_page_retained_bytes >= 33554432` AND `leak_page_selection_weight <= 2` | `T/W >= 16777216` |

The standard UI finds **definite candidates**: every hit has `T/W >= 16 MiB`.
For example, a 24 MiB page with weight 1 qualifies, but its 24 MiB total
falls below the 32 MiB total filter. The per-event calculation finds **all
threshold hits in the reported samples**. For an export, select all keys,
apply the global filters, and calculate `T/W` on each row before grouping.
`SUM(T)/SUM(W)` is a page key's mean and cannot test an individual observation.

Sort by **D descending** to rank keys by the cumulative residual bytes in
the hits. Display `C/B` for the estimated fraction of positive page-snapshots
represented by those hits and `D/A` for their share of the key's residual
bytes. With the standard UI, both numerators can miss qualifying observations.
Leave ratios undefined for a zero denominator. Show actual hit rows and
independent processes; repeated snapshots do not represent distinct page exits.

When C is positive, `D/C` estimates the weighted mean retained bytes per
page-snapshot that passed the chosen filter. Display `D/C/1048576` in MiB.
In the standard UI this mean covers only the definite candidates; with the
per-event filter it covers all reported hits at or above 16 MiB. Sort by
`D/C` descending to rank keys by mean size when they hit, even when their
hit fraction (`C/B`) or cumulative contribution (D) is small.

### Contribution versus mean

For selected residual L and total confirmed residual T:

```text
p = L/T
leak_page_selection_weight = T/L = 1/p
A/B = SUM(T) / SUM(T/L) = SUM(L * weight) / SUM(weight)
```

T equals L/p. Keep the original probability after filtering by key.
`vm_selection_weight` belongs to an independent draw and cannot be
substituted.

The mean covers confirmed **positive-residual page-snapshots**. It excludes
zeroed, untracked, and pending pages, and it is not one contribution per unique
exited instance. A still-retained page can contribute at many snapshots.
Positive-byte sampling cannot estimate a mean that includes every zeroed page.

A pending page does not invalidate a confirmed sample. T and the PPS candidate
set are constructed only from pages with a strictly post-exit full-GC value.
Therefore T, p=L/T, and T/L remain valid for the **confirmed subset** when
another page is pending. The pending page contributes neither a value nor a
zero. This default Q6 query deliberately estimates that confirmed subset rather
than all tracked exited pages.

For residuals of 90 and 10 bytes, the corrected mean target is 50 bytes.
An ordinary average of `leak_page_retained_bytes` favors the 90-byte page
because it is more likely to be selected. On older rows, L can be recovered
as `T/selection_weight` before aggregation; the same sampling bias applies.

T is bytes in one event. SUM(T) after selected-key attribution estimates
**cumulative residual byte-snapshot burden** across processes and times.
It combines residual size, number of instances, and repeated observations.
It is neither newly allocated bytes nor memory simultaneously present worldwide.

One eligible exited page retaining 8MiB across 1000 snapshots contributes
8000MiB-snapshots while still having an 8MiB per-snapshot residual.
Likewise, 1000 page-snapshots averaging 1MiB contribute 1000MiB-snapshots, more than
20 averaging 10MiB (200MiB-snapshots), although their mean is smaller.
Use contribution for aggregate burden and mean for individual residual size.
Fix observation scale for contribution comparisons.

### Coverage and interpretation

The query covers tracked QuickJS slots; absence of rows does not establish that
JSC/V8/JSVM have no residuals.
The full-GC timestamp must be strictly later than exit. Equal-millisecond
ordering waits for another full GC. Ordinary updates cannot replace this
confirmed residual snapshot.

Pending pages do not enter total residual or PPS and are not zero. The compact
Q6 event does not expose zero, pending, saturation, untracked, or owning-VM
diagnostics. Absence of a row therefore means there was no eligible positive
sample, not that every exited page released its memory. Tracking cannot recover
disabled, overflow, unsupported-engine, or exited-VM bytes. Valid post-GC
references or tasks can retain slot bytes, so the field prefix `leak` alone
does not prove permanent leakage.

## Q7. Which memory remains occupied over time?

Event: `lynxsdk_memory_persistence`, filtered to `schema_version=13`.
Q7.1 measures VM heap byte-time, Q7.2 global exited-page residual byte-time,
Q7.3 active-page slot byte-time by VM name, and Q7.4 the Q7.2 residual by VM
name. All use byte-ms. Divide by `1048576 × 3600000` for MiB-hours.
Do not add these time contributions to instantaneous memory.

### Q7.1 Which VMs contribute the most heap byte-time?

| Filters | Grouping | Metric |
| --- | --- | --- |
| `vm_attributed_heap_byte_ms` exists | `vm_name`, `vm_runtime_type` | `SUM(vm_attributed_heap_byte_ms)` |

Include all snapshot trigger types: timer/PSS/overflow/pressure snapshots split
the VM intervals. VM area remains h×V×valid snapshot interval, capped at
5 minutes and clipped to VM creation. The first snapshot has no preceding
interval; failed heap collection omits this field.

This is a snapshot-endpoint rectangle estimate. Heap changes within an
interval and VM destruction between snapshots can leave area unobserved.
To investigate a high contributor, take its exact `vm_name` and
`vm_runtime_type` to [Q9.4](#q94-which-pages-have-used-a-given-vm-name).
That lookup identifies candidate pages; it cannot split VM byte-time among them.
For the attributable slots of a shared QuickJS VM name, use Q7.3 for active
pages and Q7.4 for confirmed residuals after page exit.

### Q7.2 Which exited pages contribute the most residual byte-time?

| Filters | Grouping | Metric |
| --- | --- | --- |
| `leak_page_attributed_byte_ms` exists | `leak_page_key` | `SUM(leak_page_attributed_byte_ms)` |

Include **all rows** with the residual field: timer/PSS/overflow/pressure
snapshots and residual-only rows emitted when a VM is destroyed.

For exited pages, each slot accumulates its previous confirmed residual bytes
times the interval to the next full GC. The first full GC strictly after exit
starts the integral. For example, 10 MiB at g1, 5 MiB 60 seconds later at g2,
then zero another 60 seconds later at g3 contributes
`10×60 + 5×60 = 900 MiB-seconds`, even though its current residual is zero.
There is no 5-minute cap on these GC intervals.

At each report, positive unreported page areas A_i are sampled with probability
`A_i / SUM(A_i)`. The selected row carries
`leak_page_attributed_byte_ms = SUM(A_i)`, so its expectation grouped by
`leak_page_key` is that key's residual integral. This draw is independent of
Q6's current-byte draw. Do not apply `leak_page_selection_weight` again.

Each area increment is consumed once. Reports defer the current open segment
until the next GC; VM destruction closes and reports the final segment.
Pending pages do not suppress already confirmed areas. Ordinary/invalid GCs
and pre-exit or same-ms GCs do not contribute. Delayed exit delivery can start
from the latest qualifying saved GC, but unavailable earlier history and
abrupt process termination cannot be recovered. Event time reflects delivery
of accumulated segments, so a time-window sum may include area from before
the window. These metrics describe the observed post-GC step function and must
not be added to instantaneous memory.

Schema 10 used a snapshot-endpoint residual approximation. Keep versions
separate when querying Q7.2. The `vm_name` on a persistence row belongs to
Q7.1's independent draw. It cannot be used to filter Q7.2 by owning VM.

### Q7.3 Which active pages contribute the most BTS slot byte-time for a VM name?

```text
Event:    lynxsdk_memory_persistence
Filter:   schema_version = 13 AND active_page_attributed_byte_ms exists
          AND active_page_vm_name = "default_lynx_group"
Group by: active_page_key
A = SUM(active_page_attributed_byte_ms)
Sort:     A descending
```

Use builds carrying these fields and include **all snapshot triggers**:
timer, PSS, overflow and pressure. A is estimated cumulative BTS slot byte-ms
for that page key across tracked shared QuickJS VMs with the selected name.
For example, a 2 MiB slot over 10 seconds in a snapshot drawing one of four
live instances contributes `2 × 10 × 4 = 80 MiB-seconds` on selection.
The inverse draw weight is already included; do not multiply by page count
again or restrict to rows with `vm_name` or `vm_runtime_type`.

Active means the reporter has not processed the instance's logical exit;
visibility is irrelevant. A queued exit can lag the actual exit time.
The endpoint uses the latest valid slot observation strictly after the page's
slot allocation and no later than the snapshot. The interval starts at the
latest of the previous snapshot, current snapshot minus 5 minutes, page
creation, and slot allocation. A measured zero is valid. No preceding
snapshot, no usable slot observation, a private VM, or a reserved slot
(Unknown/Common/Overflow) yields no active area field. A page that lives and
exits between snapshots is missed. An attached pre-created runtime uses its
original slot allocation time; the page interval still starts no earlier
than Shell creation. A page that exits before the attach update is processed
is not backfilled. This ranks attributable
slot occupancy, not page loads, total page memory, or the entire VM heap.

### Q7.4 Which exited pages contribute the most residual byte-time for a VM name?

```text
Event:    lynxsdk_memory_persistence
Filter:   schema_version = 13 AND leak_page_attributed_byte_ms exists
          AND leak_page_vm_name = "default_lynx_group"
Group by: leak_page_key
A = SUM(leak_page_attributed_byte_ms)
Sort:     A descending
```

Use builds carrying `leak_page_vm_name`. Include **all residual rows**,
including those emitted when a VM is destroyed, even if `vm_name` and
`active_page_vm_name` are absent. A estimates cumulative confirmed residual
slot byte-ms for that page key across physical VMs with the selected name.
The first valid full GC strictly after logical exit establishes the baseline.
Subsequent full GCs and VM destruction close intervals, without a 5-minute
cap. A slot now at zero may still contribute earlier area. The existing
area-proportional draw already accounts for selection; use SUM directly.

Removing only the VM-name filter recovers Q7.2 for the same build cohort.
Older Q7.2 rows cannot be backfilled with `vm_name`. Both page VM names use
the host monitoring label when present, otherwise the group name, with
ASCII digit-only names grouped as `#number#`. To compare the two page phases,
apply the VM filter separately to each metric; the two page draws and Q7.1's
VM draw can all select different VMs. Q7.3 plus Q7.4 does not reconstruct
the whole-heap integral, and their ratio is not a leak probability.

## Q8. What is Lynx's share when PSS crosses 1/2/3GiB?

Event: `lynxsdk_memory_process`. For 1GiB:

```text
trigger_pss_previous_milestone_bytes < 1073741824
AND trigger_pss_milestone_bytes >= 1073741824
```

Group by platform and physical RAM metadata. Compute a ratio on each event:

```text
A = lynx_accounted_memory_bytes
B = process_pss_bytes

per-event accounted/PSS ratio = A/B
```

Calculate `PCT50/PCT90/PCT99(A/B) × 100`, with sample counts. Perform the
per-event division before the percentile aggregation.
Use 2147483648 for 2GiB and 3221225472 for 3GiB.
Do not require equality to a boundary, because one observation may cross
several buckets.

**P99(Lynx bytes)/P99(PSS) is not P99(Lynx bytes/PSS).**

This ratio uses the available-record numerator. Keep
`lynx_ui_memory_enabled` fixed and interpret runtime-specific missing MTS/BTS
memory as underestimation. Small threshold cohorts can validate formulas
without providing a stable production P99.

## Q9. How are shared VMs used across pages?

### Q9.1 Cross-engine reuse

Event: `lynxsdk_memory_vm_stat`. No heap or additional base filter applies.

Group by `vm_name` and `vm_runtime_type`:

| Metric | Expression | Purpose |
| --- | --- | --- |
| A: cumulative binding contribution | `SUM(vm_total_page_count_weighted)` | Combines reuse count and VM-snapshot scale |
| B: VM-snapshots | `SUM(vm_selection_weight)` | Same cohort as A |
| Mean cumulative bindings per VM, descending | `A/B` | How many bindings a VM had served when observed |

QuickJS, JSC, V8, and JSVM participate without heap or slot gates.
Each weighted term is cumulative bindings × V. Add
`vm_total_page_count>=100`, age, or idle conditions to both metrics while
retaining the original V.

For a high-reuse fraction, make A the weight sum above a binding threshold and
B the weight sum for all baseline VMs, then calculate A/B.

The counter records accepted bindings while monitoring is active. Ordinary
property updates and reload within the same VM do not increment it; leaving and
rebinding can. It is not successful loads, JS calls, or lifetime distinct page
IDs. Summing A across snapshots repeats earlier history, and A/B is a
VM-snapshot mean rather than one lifetime observation per VM.

VM names aggregate objects and may span businesses for RuntimeManager engines.
`report_kind=slot_overflow` QuickJS rows describe a different population and
are unsuitable for the cross-engine periodic leaderboard.
Use the same binding threshold in Q5.3 to investigate associated residuals.

### Q9.2 QuickJS first overflow

Event: `lynxsdk_memory_vm_quickjs`, with:

```text
report_kind = slot_overflow
```

Group by `vm_name`. Calculate PCT95 of `vm_age_ms` and AVG of
`vm_total_page_count`.

The event is emitted only for the first failed page-slot allocation in each VM.
`vm_slot_allocated_count` records the successful slot count at that point.
`vm_heap_bytes` is the heap value cached at trigger time and is always present.

These rows describe the triggering VM and use no VM selection weights. Window
censoring and missing delivery prevent treating event-count ratios as complete
lifecycle conversion rates.

### Q9.3 Which pages use VMs with unstable names?

Event: `lynxsdk_memory_vm_stat`, `schema_version=13`. Keep SDK/corejs version,
platform, app/app version, and monitoring configuration fixed. No heap, slot,
cache, or active-page filter is required; an idle VM can identify a page that
has exited.

Use the stable `vm_page_key` to find businesses. Do not require a recognized
name format: an arbitrary substring can vary, and one name alone cannot
establish which parts are random.

`vm_name_bucket` hashes the full effective name **before** numeric names are
grouped into `#number#`. It has 64 buckets (0..63). A nonempty monitoring
label takes precedence over the group/runtime name. Changes at any position
participate in hashing. The same name always has the same bucket across
processes; different names can collide. An empty name has no bucket.

Use the following two queries in the standard event UI. They require field
predicates, grouping, MIN/MAX/SUM, and arithmetic between aggregate results.
No prior page-key list, fuzzy matching, distinct count, or Python export is
required.

**Step 1: discover candidate pages across the selected app.**

Require nonempty `vm_page_key` and a present `vm_name_bucket`. Bucket zero is
valid: do not use `vm_name_bucket>0`. Do not select a particular page or name.
Group by `vm_page_key` and `vm_runtime_type`, not by bucket or raw name.

```text
A = MIN(vm_name_bucket)
B = MAX(vm_name_bucket)
C = B - A
```

Inspect groups with C>0. If the UI supports filtering aggregate results,
apply C>0 there; otherwise sort by C descending and inspect the positive
results. Apply the requested Top N after grouping and sorting. This prevents
C=0 groups from hiding positive candidates, but the returned N groups may
still be only part of the candidate set. Increase N or narrow the app/version/
time cohort to continue discovery.

C>0 establishes that the observed rows contain different names. C is not a
randomness score, probability, or name count: a larger range is not stronger
evidence of random naming. Do not apply sampling weights to A or B; doing so
would make a stable name appear to vary as VM/binding counts change.
Top N limits output groups, not the source events used for the extrema.

For illustration, the current hash gives these grouped results:

| `vm_page_key` | A | B | C | Discovery result |
| --- | ---: | ---: | ---: | --- |
| `feed/detail` | 22 | 60 | 38 | Candidate |
| `room/detail` | 26 | 30 | 4 | Candidate |
| `coupon/detail` | 16 | 16 | 0 | No observed bucket variation |
| `pay/index` | 27 | 27 | 0 | No observed bucket variation |

**Step 2: inspect reported names for an exact candidate page.**

Use [Q9.5](#q95-which-vm-names-have-served-a-given-page-key) with the same
app/version/time and runtime conditions. Select, for example:

```text
vm_page_key = feed/detail
vm_name != ""
```

Group by `vm_name`. Use `A=SUM(vm_total_page_count_weighted)` to display and
sort historical binding-snapshot contribution, then return the desired N
name groups. The resulting rows show actual names such as:

| `vm_name` | Bucket in the source event |
| --- | ---: |
| `feed_A7q_vm` | 22 |
| `feed_P9x_vm` | 26 |
| `feed_K2m_vm` | 60 |

Do not carry a bucket predicate into this query or restrict it to the minimum
and maximum buckets: the intermediate name at bucket 26 is also relevant.
The known page key supplies the business lookup. A `#number#` group does not
identify the original digits or prove that the SDK generated them. A literal
host label of `#number#` also belongs to this group. N limits the examples
shown, so they are not a complete inventory of associated names.

Bucket numbers have no semantic meaning. They do not merge names from the
same naming template, and one bucket does not identify one business or name.
Several intentionally stable names can spread across buckets; collisions can
hide differences. Occupied buckets are only a lower bound on distinct names
observed in the sample (capped at 64), not a distinct-VM count or proof of
randomness. C=0 does not establish stability: for example, `name-6` and
`name-9` both hash to 29, and sparse sampling may miss other names. Repeated
reports of one unchanged name do not change its extrema. This query does not
establish that names came from different processes; that requires an
independent process/launch identifier. Event counts and weights cannot
substitute for that identifier.

For a page's estimated share of all historical bindings in an app/runtime
cohort:

```text
A = SUM(vm_total_page_count_weighted), filtered to that vm_page_key
B = SUM(vm_total_page_count_weighted), all rows in the same cohort
share = A/B
```

Keep every other filter identical. B includes rows with a missing key.
Separately report key coverage:
`C=SUM(vm_total_page_count_weighted)` on nonempty `vm_page_key` rows,
`D=SUM(vm_total_page_count_weighted)` on all cohort rows, coverage=`C/D`.
If D is zero there are no observed bindings and the ratio is undefined.
Missing keys remain unattributed; filtering B to nonempty keys instead gives
a share only among identifiable bindings.

With V registered VMs and N bindings in the selected VM, a binding's marginal
selection probability is `1/(V*N)`, so the existing weighted binding count is
also its inverse selection weight. For example, V=3 and N=10 gives 30.
Do not multiply by N or V again. Repeated bindings with the same page key add
to that key; reload within the same VM does not add a binding.

This is partial historical provenance, not a complete VM-to-page inventory.
The copied key survives exit/rebind and updates while the chosen binding is
live; an empty selected key is omitted without redrawing. The same sample can
appear in many timer reports, so event counts are not independent samples.
Display row and independent-process counts. Contributions are snapshot-weighted
cumulative history, not period PV, distinct VM counts, or page heap usage.
Do not attribute `vm_heap_bytes_weighted` to `vm_page_key` or assume the sampled
page exclusively owns that VM.

### Q9.4 Which pages have used a given VM name?

Use `lynxsdk_memory_vm_stat` (`schema_version=13`). Copy the exact name and
runtime from Q7.1 and keep the same app, version, platform, time range, and
monitoring configuration. For example, if Q7.1 shows `default_lynx_group`
under `quickjs`:

```text
Filter:   vm_name = "default_lynx_group" AND vm_runtime_type = "quickjs"
          AND vm_page_key != ""
Group by: vm_page_key
A = SUM(vm_total_page_count_weighted), descending
```

Each result is a page key observed in the binding history of at least one
shared VM with that name and runtime. Several physical VMs can share a name.
A ranks historical bindings across timer snapshots; it does not rank pages
by their share of Q7.1 heap byte-time. For shared QuickJS, use
[Q2.3](#q23-bts-only-page-ranking) to check a candidate's measured page-slot
bytes at a fixed age.

### Q9.5 Which VM names have served a given page key?

Use `lynxsdk_memory_vm_stat` (`schema_version=13`) in the same analysis cohort.
Filter the known `page_key` value on the VM event's **`vm_page_key`** field:

```text
Filter:   vm_page_key = "feed/detail" AND vm_name != ""
Group by: vm_name, vm_runtime_type
A = SUM(vm_total_page_count_weighted), descending
```

This lists observed name/runtime pairs even when a page uses just one name.
Neither lookup needs a name bucket, successful heap collection, slot tracking,
or an active page. Each timer row represents one sampled historical binding;
its weight already includes both VM and binding selection. The sample can
survive page exit and recur across snapshots, so A is not PV or a count of
distinct VMs. Missing keys or names, sampling, and the UI's Top N can all hide
associations; an unlisted pair does not establish that the page never used it.

For a percentage in either direction, calculate `B=SUM(vm_total_page_count_weighted)`
in a separate ungrouped query. Keep the same input filter and cohort, but
include missing output keys (Q9.4) or empty output names (Q9.5). `A/B` is
the group's estimated share of historical bindings when B is positive. Do not
use the sum of the displayed Top N groups as B.

### Q9.6 How often is Android V8 idle, and how much heap does it hold?

Idle means **zero bound active pages** at a timer snapshot. `vm_idle_ms` is
the age of the current uninterrupted idle period: it starts at VM creation
or when the last page unbinds, and resets on the next binding. Do not sum it
across snapshots; several snapshots can observe the same idle period.

**Currently idle (any duration)**

Event: `lynxsdk_memory_vm_stat`. Global filters: OS = Android,
`schema_version=13`, `vm_name="runtime_manager/v8"`, `vm_runtime_type="v8"`.
Fix the app, app/SDK versions, time range and sampling configuration. No
grouping or VM-age filter is required.

| Metric | Aggregation | Metric filter |
| --- | --- | --- |
| A | `SUM(vm_selection_weight)` | None |
| B | `SUM(vm_selection_weight)` | `vm_active_page_count=0` |
| C | `SUM(vm_heap_bytes_weighted)` | None |
| D | `SUM(vm_heap_bytes_weighted)` | `vm_active_page_count=0` |
| E | `SUM(vm_heap_selection_weight)` | `vm_active_page_count=0` |

Set `B/A` and `D/C` to percentage, and `D/E/1048576` to a numeric value in MiB:

- `B/A`: share of weighted VM-snapshots with no bound pages, including
  snapshots where the heap query failed. At regular sampling intervals it
  approximates the idle share of observed VM time, not a per-VM lifetime ratio.
- `D/C`: share of measured V8 used-heap bytes across snapshots that came
  from idle VMs. This is a byte-snapshot share, not Q7.1 heap byte-time.
- `D/E/1048576`: mean used heap in MiB per measurable idle VM-snapshot.
  Heap bytes and their weight are emitted together, including for a valid
  zero-byte heap; `SUM` skips missing fields. No extra heap filter is needed.
  Use E rather than B because B also counts failed heap reads.
  If the UI requires an explicit validity filter, use `vm_heap_selection_weight>0`
  on the heap metrics only; `vm_heap_bytes>0` would exclude valid zeros.

**Continuously idle for at least 10 minutes**

Event: `lynxsdk_memory_vm_stat`. Global filters: OS = Android,
`schema_version=13`, `vm_name="runtime_manager/v8"`, `vm_runtime_type="v8"`.
Fix the app, app/SDK versions, time range and sampling configuration. Use no
grouping. Keep both idle predicates on **B, D and E only** so A and C still
represent all matching V8 snapshots and all measurable heap, respectively.

| Metric | Aggregation | Metric filter |
| --- | --- | --- |
| A | `SUM(vm_selection_weight)` | None |
| B | `SUM(vm_selection_weight)` | `vm_active_page_count=0 AND vm_idle_ms>=600000` |
| C | `SUM(vm_heap_bytes_weighted)` | None |
| D | `SUM(vm_heap_bytes_weighted)` | `vm_active_page_count=0 AND vm_idle_ms>=600000` |
| E | `SUM(vm_heap_selection_weight)` | `vm_active_page_count=0 AND vm_idle_ms>=600000` |

`B/A` is the share of all weighted VM-snapshots already idle for at least
10 minutes; `D/C` is their share of all measured used heap. Display both as
percentages. `D/E/1048576` is the mean measured used heap in MiB for that
subset. A failed heap read still counts toward A and, if idle long enough, B;
it contributes neither heap bytes nor heap weight.

With identical cohorts, divide the 10-minute `D/C` by the any-duration `D/C`
to see what fraction of **idle heap contribution** lies beyond the threshold.
For either query, a zero denominator makes the ratio undefined. If assessing
eviction *after use*, apply `vm_total_page_count>=1` globally in both queries
to exclude never-bound VMs. Zero bindings do not prove the engine has no
pending work. Used heap is not reclaimable process PSS, and these snapshots
do not count how often an evicted VM would need to be rebuilt.

## Q10. Which VMs have high Unknown, Common, or Overflow memory?

Event: `lynxsdk_memory_vm_quickjs`, with `report_kind=sample`. Build three
independent leaderboards. These rows are already periodic QuickJS observations
with valid slot data.

For each leaderboard additionally require its raw field to exist, then group by
`vm_name`:

| Category | Percentile input |
| --- | --- |
| Unknown, slot 0 | `vm_unknown_bytes` |
| Common, slot 1 | `vm_common_bytes` |
| Overflow, slot 2 | `vm_overflow_bytes` |

Calculate P50/P90/P95/P99 directly from each raw field and sort the desired
percentile descending. Divide by 1048576 for MiB. No weighted field or
selection denominator is required.

Rules:

- These are current reserved-slot caches, without a post-exit full-GC residual
  gate.
- Missing means unsupported/uncollected, not zero. Preserve measured zero in
  the percentile population; a raw>0 filter changes the population.
- Unknown indicates missing task-slot attribution. Common is shared overhead.
  Overflow contains active and exited bytes after slot exhaustion and is not
  wholly leakage or a single attributable page.
- All three are already included in heap and global accounting; do not add them
  again. JSC/V8/JSVM have no corresponding page-slot measurements.

Available records do not prove correct scheduling attribution. Unknown can be
nonzero while the page's own attributed slot is correspondingly lower.
Fixed version, time, platform, configuration, and process scale are necessary
for percentile comparisons.

## Q11. Which bundle-local MTS pools use the most memory?

Event: `lynxsdk_memory_mts_pool`. Group by `page_key` and
`mts_context_type`. Use identical row filters for each numerator and
denominator:

```text
A = SUM(mts_pool_heap_bytes_weighted)
B = SUM(mts_pool_heap_selection_weight)
C = SUM(mts_pool_runtime_count_weighted)

estimated cumulative pool heap contribution = A
mean heap per physical pool snapshot = A/B
mean runtime count per physical pool snapshot = C/B
```

Rank A to find page keys whose pools contribute the most total heap. Rank A/B
to find individually large physical pools. Compare C/B separately to distinguish
large runtimes from many cached runtimes.

The producer draws one physical pool uniformly from all P bundle-local pools
and emits inverse weight P. All context types and zero heap values are valid;
do not filter `mts_pool_heap_bytes > 0`. A zero is the context getter's measured
value, while event absence means no pool was selected because none existed.

Pool heap is already included in `lynx_accounted_memory_bytes` and
`mts_pool_heap_bytes_sum`. It is not part of page
`current_mts_heap_bytes`, `GlobalMemoryUsage.total.mts_bytes`, or
`GlobalMemoryUsage.total.total_bytes`; never add the pool event to those page
totals.

## Q12. Are global JS module cache entries reused, and who created them?

Event: `lynxsdk_memory_vm_stat`. Fix schema, SDK/corejs version, platform,
process sampling configuration, and VM age range. Filter for the presence of
`js_cache_page_weight`. Missing fields are unobserved state,
not measured zeros. No heap filter is required.

Each physical VM retains at most 128 creating app IDs across both caches.
JS sidecars also limit admission to 128 creators per corejs realm. New
creators are ignored once full; admitted creators continue reporting entries
and reuse, even after page exit. Untracked apps can still contribute hits to
admitted creators. Capacity is not reclaimed on page exit or cache deletion.
All Q12 formulas below describe this admitted population. Selection weights
do not correct the deterministic exclusion of later creators.

All counter fields already include their selection weights. Group by
`js_cache_page_key`:

```text
A = SUM(js_cache_page_factory_inserted)
B = SUM(js_cache_page_weight)
C = SUM(js_cache_page_factory_reused)
D = SUM(js_cache_page_factory_cross_app)

cumulative insertion-snapshot contribution = A
mean lifetime insertions per observed creator/VM snapshot = A/B
fraction of insertion-snapshot contribution ever reused = C/A
fraction ever reused across apps = D/A
```

Rank both A and A/B. For loadScript cache analysis, substitute `script` for
`factory` in A/C/D. The caches can hold related objects; adding their counts
does not yield distinct modules or retained bytes. The sampling weight is
V × C: uniform physical VM selection followed by uniform creator-ID selection.
Several creators with the same page key contribute separately; A/B averages
over those creator observations, not distinct page keys.

For VM-level analysis, group by `vm_name`/`vm_runtime_type`, replace
`js_cache_page_` with `js_cache_` in A/C/D's field names, and use
B=`SUM(vm_selection_weight)`. Do not group these VM totals by the sampled
creator key.

Creation itself and app-local exports-cache hits are excluded. A global cache
lookup counts even if the later execution fails. Each inserted entry can
contribute at most once to reuse and once to cross-app reuse. Rebinding a
cached factory does not count as another insertion. Replacement starts a new
entry; deletion does not erase past counts. Creator attribution survives page
exit, but there is no exited/active split.

These are repeated lifetime snapshots of observed entries, including removed
entries and closed realms. Sums are not new operations in the query interval.
Newer entries have had less opportunity for reuse; these ratios are not
five-minute reuse probabilities. No timestamps, eviction recommendations,
or retained-memory estimates can be derived from Q12.

## Validation principles and implementation references

Validate event-derived queries against independently calculated workload truth.
One path enumerates page/VM lifecycles, memory values, and full-GC timestamps.
The other drives the actual monitors, collects emitted events, and applies only
event-field filters and aggregates. Expected results must not be used to
construct the actual events or choose sample outcomes.

For directly observed distributions, compare group counts, means, and
P50/P90/P95/P99 using an explicit quantile convention such as nearest rank
`ceil(p*N)-1`. For Q3.1, compare exact alive/evaluated counts and the ratio.

Sampled estimates cannot equal full-enumeration truth in every run. Derive
variance independently and fix tolerances before execution, for example:

```text
abs(observed_sum - true_sum) <= 6*sqrt(variance) + floating_point_tolerance
```

Validate numerator and denominator separately, then propagate their error into
the ratio. If the denominator error bound includes zero, validate sums but do
not invent a zero mean. Assertions, rather than printed/XML diagnostic values,
must determine success.

| Query | Key checks |
| --- | --- |
| Q1.1-Q1.6 | One total/BTS/MTS mean and peak per instance, short/full-window distributions, fixed UI/runtime cohorts, early-only peaks, and intended high-memory ranking |
| Q2 | One offset, timing/scope gates, zero values, runtime-filtered MTS/BTS diagnostics, and UI-enabled graphics rankings without double counting |
| Q3 | Complete creation windows, early exits, exact deadlines, 100% survival for always-resident eligible pages, and separate resident-memory estimates |
| Q4 | Group-weighted bytes/counts and mixed-engine member handling |
| Q5 | Heap contribution/weights/mean; missing and zero heaps; complete VM residuals; percentile query semantics |
| Q6 | Strict post-exit full GC, pending/zero/positive distinctions, matching weighted cohorts |
| Q7.1 | All-trigger VM endpoints, creation clipping, 5-minute cap, and missing heap fields |
| Q7.2 | Slot GC integral, zeroed residual history, area PPS, draining, and destruction flush |
| Q7.3 | Live instance draw, slot allocation/5-minute clipping, measured zero versus unavailable, and all triggers |
| Q7.4 | Same residual integral and destruction flush as Q7.2, paired with the selected page's own VM name |
| Q8 | Per-event ratio distributions and crossings spanning multiple buckets |
| Q9 | Cross-engine bindings independently of heap support; capacity versus first failure; sampled page/name pairs and their binding weights |
| Q10 | Three independent reserved-slot rankings, zero values, missing tracking, and heap overlap |
| Q11 | Four context types, zero heaps, page-key resolution, process-only accounting, lifecycle cleanup, and matching pool weights |
| Q12 | First reuse/cross-app deduplication, lookup failures, JSON/async/wrapper paths, exited creator attribution, and same-key creator sampling weights |

Directed lifecycle checks should include duplicate creation/load notifications,
reload, never-loaded pages, reused IDs, out-of-order notifications, and stable
observation pointers when pending records move. Residual checks should include
both GC/exit notification orders, equal timestamps, invalid or older samples,
later zeroing, saturation, untracked exit history, and VM cleanup.

A replay validates consistency under its workload model. It does not establish
real producer freshness, background timer behavior, delivery reliability, or
production distributions. A synthetic percentile calculation also does not
prove the analytics backend implements the same grouping/quantile behavior.

Public source references:

- [Question contract and settings](../memory_monitor.h).
- [Page scheduling, identity, and summaries](../memory_monitor.cc).
- [Global triggers, residency, accounting, and selection](../global_memory_monitor.cc).
- [Accounting, planned points, and reservoir](../memory_monitor_data.h).
- [Event payload types](../../../event_report/event_tracker.h).
- [Event queueing and flush](../../../event_report/event_tracker.cc).
