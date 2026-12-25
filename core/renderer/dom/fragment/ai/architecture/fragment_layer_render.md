# Fragment Layer Rendering Architecture

## 1. Overview

Fragment Layer Rendering records a fragment subtree into a platform-neutral
display list and applies that list on Android or Darwin.

The design has two independently updated parts:

- **Content items**: drawing commands such as fill, border, text, image, and
  gradients.
- **Subtree properties**: transform, opacity, and filter values that can change
  without rebuilding the content items.

The current content protocol is a typed, fixed-stride item buffer. The legacy
parallel operation/integer/float arrays are not part of the protocol.

## 2. Core Data Model

The implementation lives in:

- `gfx/public/display_list.h`
- `gfx/display_list/display_list.cc`
- `core/renderer/dom/fragment/display_list_builder.h`
- `core/renderer/dom/fragment/display_list_builder.cc`
- `gfx/public/display_list_reader.h`
- `gfx/display_list/display_list_reader.cc`
- `gfx/public/rounded_rectangle.h`

The storage, reader, and rounded-rectangle target, `gfx/display_list:display_list`,
does not depend on style or Starlight. The builder and renderer-specific layout
helpers remain in `core/renderer/dom/fragment` for a later migration.
These steps change paths and build ownership, not APIs or the buffer protocol.
Shared-library packaging and consumer linkage remain unchanged until the related
dependencies have migrated. A later step will place the shared implementation in
`liblynxgfx.so` for Lynx and Clay and verify its exported symbols and linkage.
All reader consumers use `gfx/public/display_list_reader.h`. The old forwarding
header is removed because CocoaPods copies private headers into a flat directory.

### 2.1 DisplayListItem

Each content command is one `DisplayListItem`:

```cpp
typedef struct DisplayListItem {
  DisplayListOpType type;
  union Payload {
    // One typed payload structure per DisplayListOpType.
  } payload;
} DisplayListItem;
```

`DisplayListItem` is a standard-layout, trivially copyable, 56-byte structure.
Its offsets are guarded by `static_assert` checks because Android consumes the
items through a direct byte buffer.

The operation type selects the matching payload:

| Operation | Payload |
| --- | --- |
| `kBegin` | fragment id/type, frame, and overflow flags |
| `kEnd` | no payload |
| `kFill` | color and clip-box index |
| `kDrawView` | view id and final local offset |
| `kText` | text id and box index |
| `kImage` | image id and box index |
| `kBackgroundImage` | image, tiling/clip indices, repeat modes, and size mode and percentage-position metadata |
| `kBorder` | box indices, four colors, and four styles |
| `kClipRect` | rectangle and optional eight radii |
| `kRecordBox` | rectangle and optional eight radii |
| `kLinearGradient`, `kRadialGradient`, `kConicGradient` | data offsets/counts and gradient parameters |
| `kBeginMaskLayer` | `MaskComposite` operator (starts a mask layer scope inside the mask `DisplayList`) |
| `kEndMaskLayer` | no payload (ends the current mask layer scope) |
| `kBoxShadow` | box indices, color, blur radius, and clip mode |

Unknown operation types can be skipped by advancing one fixed-size item.

Linear gradients optionally exclude a recorded inner rounded rectangle. The
`inner_clip_index_plus_one` field occupies byte 40 without changing the 56-byte
stride: zero keeps a filled gradient, positive values reference a prior box at
index `value - 1`. Native builders supply the sentinel or a valid recorded index.
Android and Harmony difference-clip locally; Darwin applies an even-odd mask to
the gradient layer, not to the host. Radial gradient fields are unchanged.

Compose drawing callbacks accept only the `lynx.draw.recording` v1 envelope.
The bounded compiler reads and validates the complete input while writing
supported rectangle and rounded-rectangle paths, solid/Clamp linear paint, and
uniform-inset border clips into scratch storage in the final `DisplayList`
format. Modifier operation 12 uses the drawing-behind callback; operation 17
uses the foreground callback;
operation 18 records a singleton geometry as an explicit clip in its own
modifier boundary. Its carrier keeps CSS overflow visible so ordinary DrawClip
cannot replace the explicit mask. Only a successfully compiled list is appended
after checking destination capacity. On Darwin, decorations preceding
content remain below the host; commands following text, image, or native-child
content retain foreground order inside the host.

Background color is recorded before background images, using the bottommost
CSS image layer's clip. Image layers are recorded from last to first, so the
first CSS background is painted on top, as required by
[CSS Backgrounds §2.1](https://www.w3.org/TR/css-backgrounds-3/#layering).
Property lists (size, position, origin, clip, repeat) and image resources remain
indexed by the original CSS layer index, not by painting order.

Background images retain a numeric fallback tiling box and a single
`BackgroundSizeMode`. Lengths and percentages are resolved by Fragment into the
box dimensions before recording. The `size_mode` field at item offset 24 selects
resolved (0), auto width (1), auto height (2), auto both (3), cover (4), or contain
(5). Values 0-3 retain the former auto-axis mask's numeric encoding, but consumers
now interpret the field as one mode rather than independent flags. The 56-byte
item size and the existing position offsets are unchanged.

Auto modes defer the indicated dimensions until the consumer has image sizes.
For cover/contain, the fallback tile dimensions are the background-origin area;
consumers scale proportionally using the maximum (cover) or minimum (contain) of
the area-to-image dimension ratios. `position_x` and `position_y` store percentage
coefficients (percentage / 100), or zero for absolute positions. Consumers apply
the same position correction, clipping, and repeat after resolving the tile.
Sizing uses the full origin area before host clipping, without mutating stored
boxes. Android, iOS, and Harmony retain their existing image completion callbacks.
Gradients do not use the image sizing mode.

Android resolves auto/auto to the loaded image's dimensions scaled by density,
and a single auto axis from the other dimension and intrinsic aspect ratio.
After resolution, it shifts each coordinate by
`(fallback_size - resolved_size) * position_coefficient` before clipping and
repeating tiles. This preserves percentage positioning even when the bitmap
is larger than the origin box. The recorded box is never mutated: image
completion can invalidate the renderer and redraw the same display list.
An unresolved image still binds its renderer host before drawing is deferred,
so asynchronous load completion can schedule that redraw.

#### Fragment masks

A fragment with a non-empty mask image creates a platform renderer and a
stacking context. The renderer owns the entire masked subtree, including native
children. Removing the last mask image clears the mask on the next
subtree-property update. A single `none` produces no mask. A `none` entry among
other images contributes a transparent source and keeps its CSS layer index.

Mask updates are decoupled from ordinary content redraws (mirroring
`clip-path`). `Fragment::DrawLayerProperties` emits
`DisplayListSubtreePropertyOpType::kMask` (`data.mask.has_mask` set to `1` when
carrying a mask `DisplayList`, or `0` to clear it). `DisplayList` holds the
immutable mask command buffer separately via `std::shared_ptr<const DisplayList>`
so content-only updates preserve the active mask and mask-only updates do not
rewrite content.

Inside the mask `DisplayList`, `Fragment::DrawImageLayers` records layers with
its own local `BoxModelRecorder` (separate from content box indices) and
separate image resources, reusing the same geometry, repeat, and gradient
code. Without parsed origin or clip values, the renderer uses the border box for
masks. Masks and backgrounds both default to `0% 0%` in their respective
positioning areas. The renderer uses the recorded percentages to adjust offsets
when the intrinsic image size arrives.

Each layer is strictly append-only and bracketed by `kBeginMaskLayer`
(carrying a 32-bit `MaskComposite` at byte 4) and `kEndMaskLayer`. Between them
lie optional `kRecordBox` items and zero or one standard image/gradient command
(`none` or an unavailable source emits an empty scope). Gradient data and image
handles stay inside the mask `DisplayList`.

Replay proceeds from the bottom CSS layer to the top. The bottom layer uses
`add`. Each subsequent layer is the source and the accumulated mask is the
destination. The operator list repeats in CSS index order.

| Operator | Porter-Duff operation |
| --- | --- |
| `add` | source over |
| `subtract` | source out |
| `intersect` | source in |
| `exclude` | xor |

Each operator covers the entire mask area, including the space outside a
no-repeat tile. A pending or failed image contributes transparent pixels.
The host receives the resulting alpha once, after its decorations, content
and descendants have been drawn.

### 2.2 DisplayList storage

`DisplayList` owns:

```cpp
base::auto_create_optional<base::InlineVector<DisplayListItem, 8>>
    content_items_;
base::auto_create_optional<base::Vector<uint8_t>> content_data_;
base::auto_create_optional<base::InlineVector<SubtreeProperty, 1>>
    subtree_properties_;
```

- `content_items_` stores the fixed-size commands.
- `content_data_` stores variable-length gradient colors and stops.
- `subtree_properties_` stores transform, opacity, and filter values.

Image references are retained separately so resources remain alive while a
display list is being consumed. Sublayer ids are also retained for platform
renderer hierarchy updates.

Image recording methods take `fml::RefPtr<PaintImage>` by value and move the
reference into display-list storage. Passing an lvalue keeps the caller's
reference and retains one for the list; passing an rvalue transfers its
reference without an additional retain/release pair. Fragments move temporary
background-image references, but keep cached image references for later redraws.

### 2.3 Variable-length gradient data

Gradient colors and stops do not fit in the fixed item payload. The builder
appends them to `content_data_` and records byte offsets and element counts in
the gradient item:

```cpp
item.payload.linear_gradient.color_count_offset = color_offset;
item.payload.linear_gradient.color_count = color_count;
item.payload.linear_gradient.stop_count_offset = stop_offset;
item.payload.linear_gradient.stop_count = stop_count;
```

Consumers must use the counts before dereferencing the corresponding data
offsets.

### 2.4 Subtree properties

`SubtreeProperty` is a separate fixed-layout structure:

```cpp
typedef struct SubtreeProperty {
  DisplayListSubtreePropertyOpType type;
  union Data {
    float transform[16];
    float opacity;
    struct {
      int32_t type;
      float amount;
    } filter;
  } data;
} SubtreeProperty;
```

Like `DisplayListItem`, its size and offsets are ABI-checked.

### 2.5 Compose final-list cache

Cache-aware callbacks receive the element and physical width/height, and return
`[canReuse, encodedRecording]` outside the versioned recording envelope. The
producer owns recording validity, including observed State, size, Density, build
block and target changes. It retains the complete encoding and returns it on
every call. Each installed native callback owns an immutable compiled
`DisplayList`. A reusable recording skips decoding and geometry conversion when
that list exists at the current physical pixel scale. A new binding or changed
compilation scale decodes the supplied recording without rerunning producer work.

`AppendDrawingContent` receives validated decoder-owned content or its immutable
cached copy, distinct from the destination and without owner-layer properties or
resources. The decoder constructs `RecordBox`, `Fill`, `Border`, `LinearGradient`,
`BoxShadow` and `ClipRect` items with valid box references and aligned gradient
data. Append counts boxes and checks destination capacity once before writing,
because a warm cache hit may encounter a larger destination prefix. It then
copies content and relocates box references and nonempty gradient-data offsets.
Empty success replaces a prior cached list. Decode or append failure leaves
destination content unchanged; append-capacity diagnostics are batch-level
because cached items have no original wire-command mapping. Fragment shadow
state is marked only after a successful append. A failed decode discards the
previous compiled list, so an unsupported replacement cannot reuse stale content.

## 3. Build Flow

`DisplayListBuilder` exposes the fluent recording API used by fragments:

```cpp
DisplayListBuilder builder(render_offset_x, render_offset_y);
builder.Begin(id, type, x, y, width, height)
    .Fill(color, clip_index)
    .DrawText(text_id, box_index)
    .End();
DisplayList list = builder.Build();
```

Each content method initializes one zero-filled `DisplayListItem`, writes the
typed payload, and appends that item exactly once. Gradient and background-image
helpers follow the same rule while also retaining their trailing data or image
resource.

Subtree property methods append only to `subtree_properties_`; they do not add
content items.

## 4. Reading a Display List

Native consumers use `DisplayListReader`:

```cpp
DisplayListReader reader(list);
while (reader.HasNext()) {
  const DisplayListItem& item = reader.Next();
  switch (item.type) {
    case DisplayListOpType::kFill:
      ApplyFill(item.payload.fill.color, item.payload.fill.clip_index);
      break;
    default:
      break;
  }
}
```

For gradients, `DisplayListReader::Colors()` and `Stops()` resolve the offsets
from the item against the trailing data buffer.

## 5. Platform Integration

### 5.1 Darwin

`LynxDisplayListApplier` owns a `DisplayListReader` and reads typed payload
fields directly from the C++ display list. No content serialization or
parallel-array reconstruction is performed.

`PlatformRendererDarwin::OnUpdateDisplayList` reads the first `kBegin` item to
update the host frame, stores the display list, and passes it to the renderer.

A masked host uses its own layer mask. Its decorations and an inner content
view share that mask. The inner view keeps its independent overflow clip.
Single and additive masks use the background layer tree directly. Other
operators combine only the mask sources in Core Graphics. Image completion
invalidates the combined mask, and animated sources reuse the background
image frames.

### 5.2 Android

Android exposes two read-only direct byte buffers through
`PlatformRendererContext`:

- `getDisplayListItemsBuffer(id)` for the fixed-size items.
- `getDisplayListDataBuffer(id)` for variable-length trailing data.

The JNI bridge validates the Java-provided item stride against
`sizeof(DisplayListItem)` before returning the items buffer.

`Renderer` passes both buffers to `DisplayListApplier`. The applier:

1. Applies native byte order.
2. Rejects an items buffer whose capacity is smaller than or not divisible by
   the 56-byte item stride.
3. Advances by one item per operation.
4. Reads typed fields at ABI-defined offsets.
5. Resolves gradient colors and stops from the optional data buffer.

The C++ Android renderer reads the first typed `kBegin` item to update the
platform renderer frame.

For masks, `PlatformRendererContext` exposes symmetric read-only direct byte
buffers (`getMaskDisplayListItemsBuffer` and `getMaskDisplayListDataBuffer`).
`Renderer` receives `SUBTREE_OP_MASK` in `applySubtreeProperties`, prepares a
separate mask `DisplayListApplier` on demand, and `Renderer.onDraw` isolates
the host with the same group used for outset opacity. `afterDispatchDraw`
restores content clips and replays the mask `DisplayList` into a destination-in
layer. This includes native child views and the final foreground operations.
Root mask geometry follows the scroll viewport.

### 5.3 Harmony

`LynxDisplayListApplier` records boxes while splitting content lists at native
children. `UIBase` receives `kMask` in `UpdateFragmentLayerSubtreeProperties`,
retains the mask `DisplayList`, isolates the draw node, and reuses its overlay
callback to compose the mask layers with destination-in after all segments and
children. Replacing or detaching the masked layer removes the isolation.

## 6. Update and Lifetime Rules

- A built `DisplayList` is move-only.
- Platform renderers retain non-empty display lists because direct buffers and
  native readers reference their owned storage.
- Content item and trailing-data buffers must remain stable for the duration of
  platform consumption.
- `Clear()` releases image handles and removes recorded content and subtree
  properties while preserving reusable content-buffer capacity.
- `DisplayListItem` or `SubtreeProperty` layout changes must be synchronized
  with every platform reader and covered by ABI tests.

## 7. Validation

Relevant coverage includes:

- C++ `DisplayList` and `DisplayListBuilder` unit tests.
- Fragment drawing tests that inspect typed items with `DisplayListReader`.
- Android `DisplayListApplier` tests that obtain valid item/data buffers from
  the production C++ `DisplayListBuilder` through a test-only JNI wrapper.
- Android native-to-Java ABI tests that compare C++ generated items with Java
  field offsets.
- `FragmentMaskTest` covers layer promotion, stacking and composite updates
  through both styling pipelines.
- Android `ContainerRendererTest` and Darwin `LynxDisplayListApplierUnitTest`
  sample alpha in the same overlapping tiles, gaps and empty sources.

When adding an operation:

1. Add the enum value and typed payload.
2. Add size/offset assertions where needed.
3. Record it once in the builder.
4. Update native, Android, and Darwin readers.
5. Add typed-buffer and behavior tests.
