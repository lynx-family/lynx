# Reverse fence synchronization for Clay shared images

This document covers the [public API](../public/clay.h) for managed shared image
sinks on Android (EGL and Vulkan) and Apple platforms (Metal).

## 1. Consumer-to-producer handoff

After submitting its last GPU read, the consumer returns the old front image
through `ReleaseFront` or `UpdateFront` with a release fence. Clay orders the
next write after that read on the producer's GPU queue. In steady state, the
producer thread can submit work without blocking on the GPU or copying each
frame. If synchronization fails, drop the frame or copy into independent
storage. Never overwrite storage that a consumer may still be reading.

| Entry point | Responsibility |
|---|---|
| [clay.cc](../ui/public/clay.cc) | Import native fences, wrap status callbacks, and acquire images with a producer wait context. |
| [shared_image_sink_accessor.cc](../gfx/shared_image/shared_image_sink_accessor.cc) | Check the wait result before returning a writable representation. |
| [shared_image_sink.cc](../gfx/shared_image/shared_image_sink.cc) | Cancel reservations, rotate through slots, quarantine unsafe storage, and allocate replacements. |

## 2. Import and ownership

Use [`ClayFenceSyncImportInfo` and `ClayFenceSyncImport`](../public/clay.h)
on both platforms. Metal imports an in-process event, whereas export returns
a handle for another device. Zero-initialize the input, set `struct_size`,
`type` and the fields below. Clay requires the last mandatory field, ignores
trailing fields and clears a valid `*out`. Unsupported types and platforms
return `Unsupported`. Invalid arguments return `Failed`. Only `Success`
returns a fence. The read can still be pending.

### Android

Set `native_fence_fd` to a nonnegative `sync_file` FD (zero is valid).
Without requiring a current EGL context, Clay validates type and status
using `SYNC_IOC_FILE_INFO`. Readability alone cannot establish completion,
so import fails if the kernel lacks this query. On success Clay owns the
original FD through RAII and the caller must set its copy to `-1`.
On failure the caller retains ownership.

### Metal

Commit a signal after the last read before handoff. Set `metal_shared_event`
to the `MTLSharedEvent` and `metal_event_value` to its target. The optional
committed `metal_command_buffer` lets Clay verify submission, queue order
and errors. Clay retains both objects. Completion alone does not prove the
event reached its target. Each higher value must cover all earlier reads.
Use separate events for independent queues or join their work before signaling.

### Transferring the fence

`ReleaseFront` and `UpdateFront` take ownership on entry, even if the latter
returns false. Never resubmit or destroy a transferred fence. Destroy unused
fences. Pass null only without outstanding work. If import fails with reads
pending, use a status callback or retire storage. The original
`ClayCreateExternalFenceSync` remains available.

## 3. Producer integration

### Internal accessor

`AcquireBack`, `TryAcquireBack` and `AcquireBackForced` share one implementation.
Unmanaged sinks delegate once and forward buffer age, reporting `kSuccess`
for blocking and `kUnkown` for try/forced acquisition for compatibility.

Managed sinks reserve a slot and resolve its dependency before returning a
writable representation. All modes distinguish `kFencePending`, `kFenceFailed`
and `kDetached`. Try and forced modes poll callbacks with zero timeout.
Callbacks run before cache lookup, so pending leases preserve cached entries.
An unresolved dependency prevents publication, frame notification and
`swap_id` updates. Raw platform views require completed reads and retain
the fence when canceling a failed or pending reservation.

When all slots are pending, Android GL reports this to the rasterizer, which
reschedules static content without a UI commit. Detachment and permanent
errors do not trigger this retry.

### C API

`TryAcquireBack` takes no write context. It preserves legacy fence behavior
and polls imports with zero timeout.
With `AcquireBack`, retrieve and handle the fence explicitly. External GPU
producers can pass a wait context to the optional
[`ClaySharedImageSinkTryAcquireBackWithWait`](../public/clay.h). Only `Ready`
and `Ordered` populate the image and optional buffer age.

| Result | Producer action |
|---|---|
| `Ready` | The dependency is complete. CPU access and GPU writes are safe. |
| `Ordered` | Write only on the supplied GPU stream and commit it before `SwapBack`. |
| `Busy` | No slot is available. Retry later. |
| `Pending` | The dependency is still outstanding. Retry later. |
| `Unsupported` | Supply a compatible context. A context mismatch leaves the dependency intact. |
| `Failed` | Retry with replacement storage or use independent storage. |
| `Detached` | Stop acquiring images from this sink. |

A null context only checks completion. On Metal, pass the actual write command
buffer before encoding starts. Encode writes in that buffer or guarantee that
they execute after it. Accept `Ordered` only if submission is guaranteed. Never
abandon an encoded wait and write on another queue. CPU mapping, pixel locking,
and unordered access through a native handle on another queue require `Ready`.

### Backend behavior

| Backend | GPU ordering | Failure and retry |
|---|---|---|
| Android EGL | Create a temporary EGL sync object on the producer's current display from a duplicate FD. Submit `eglWaitSyncKHR` or the core wait and destroy the object. | Follow EGL ownership rules for the duplicate and retain the original until handoff succeeds. Poll without blocking if the extension is missing, the context is incompatible, or submission fails. |
| Android Vulkan | Import a duplicate FD into a temporary semaphore and submit the wait with the layout transition and write dependency. | Close any duplicate whose ownership did not transfer. Preserve the original FD on submission failure. Perform required layout transitions even after the fence signals. |
| Metal | Proceed if the event reached its target. Otherwise encode a wait in the write command buffer or an earlier buffer on the same queue. Skip the wait only when the signal buffer is known to be committed on that queue ahead of the write. | Retain the dependency if the event is pending and the wait cannot be encoded. Handle errors from the optional signal buffer as failures. |

Android queries read the `sync_file` status directly. Explicit `ClientWait`
checks the status again after `poll`. Metal compares `signaledValue` with the
target. For an event imported without a command buffer, only explicit
`ClientWait` registers an event notification and blocks. Poll if the event
might never signal.

## 4. CPU fallback

[`ClayCreateExternalFenceSyncWithStatus`](../public/clay.h) takes a wait
callback, an optional destroy callback and their shared `user_data`.
`ClayFenceWaitCallback(user_data, timeout_ns)` returns a `ClayFenceSyncResult`.
A zero `timeout_ns` requests an immediate check. `TryAcquireBack` always passes
zero. Internal blocking and queue acquisition share a 500 ms budget. Explicit
`ClientWait` passes `UINT64_MAX`. The callback must honor the budget because
Clay cannot interrupt external code. Public `Poll` and `ServerWait` never invoke
an external CPU wait.

`Signaled` allows reuse. `Pending` preserves the dependency. `Failed` stops
retries on that storage. Any other result violates the contract and blocks reuse.

A consumer that may sample the old image after `UpdateFront` can use a
status callback for the entire lease. Return `Pending` while new reads are
possible, even if all previous reads have finished. Close admission before
checking the final GPU completion proofs. Clay caches terminal results.

The legacy void callback retains its behavior. Clay calls a registered destroy
callback once on release, possibly before GPU completion. If import fails
without a reliable wait, return a callback fence that always reports `Failed`
and keep resources alive for outstanding GPU work. No per-frame condition
variable is needed.

## 5. Slot recovery and resource lifetime

### Reservation and reuse

Serialize producer calls. Clay reserves a slot under lock, runs callbacks and
waits outside it, and checks backing identity and reservation before canceling.
GPU ordering permits writing on the ordered stream, never early destruction.

On `Pending`, Clay cancels the reservation, retains the dependency and skips
pending slots for at most one rotation. Retry a single slot on the next frame
or readiness notification. Timeout leaves completion uncertain.

Report permanent errors as `Failed`. Clay never reuses failed storage. On
retry the factory allocates independent storage and resets `swap_id`. Redraw
fully at age zero. Allocation failure preserves failure. The host provides
replacements for fixed handles and unmanaged sinks.

### Quarantine limits

Each sink quarantines up to four potentially active backings totaling at
most 64 MiB (four bytes per RGBA pixel). At either limit Clay pins the
failed slot, prefers a healthy peer and can allocate a new slot if capacity
permits. Recovery reclaims budget only after Metal command buffer termination
or terminal status of every fence in an Android sync file. Unknown status
and external callback failure cannot prove completion.

Without a healthy slot or reclaimable storage, acquisition fails. Drain GPU
work and rebuild the sink. Before teardown, drain work or retain resources
still in use. `ClearBackFences` preserves unresolved release dependencies.

### Asynchronous GPU errors

Timeout and replacement cannot cancel GPU waits. A Metal event cannot reveal
a lost signal. Without guaranteed signaling, poll or copy to independent
storage. Never simulate completion by advancing a shared timeline.

For cross-queue waits Clay monitors the committed signal buffer and the
waiting buffer's completion. Asynchronous errors block acquisition and
publication on the affected queue. The host must rebuild the rendering
context and accessor with a new queue. Clay cannot replace it automatically.

Failed EGL submissions preserve the FD for retry. Context loss blocks writes
through the invalid representation and returns the existing failure result.

## 6. Integration and verification

1. Probe import and status symbols at runtime, retaining compatibility on older
   SDKs. Update accessor and context-aware writes first. Submit native signals
   before handoff or use status callbacks for asynchronous releases.
2. Run the [regression suite](../gfx/shared_image/tests/README.md) for both
   front APIs, single/double buffering, EGL, Vulkan and same/cross-queue Metal.
   Hold signals to verify GPU submission without completion and no CPU writes
   while pending.
3. Exercise missing contexts/extensions, invalid FDs, missed Metal targets,
   callback/allocation failures, detachment and late completion. Check safe
   publication and reuse, single-slot recovery, zero replacement age, bounded
   quarantine and exactly one close or destruction per transferred FD or
   registered callback.
4. Track queued waits, completed/pending dependencies, replacements, peak
   quarantined bytes, fallback count and p95/p99 producer wait times per
   backend. Verify steady-state nonblocking handoff on devices before
   removing compatibility paths.

See the [Android synchronization framework](https://source.android.com/docs/core/graphics/sync)
and [Metal event timeline](https://developer.apple.com/documentation/metal/mtlsharedevent/signaledvalue?language=objc).
