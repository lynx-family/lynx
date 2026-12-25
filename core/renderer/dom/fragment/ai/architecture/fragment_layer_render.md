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
| `kBegin` | fragment id/type and frame |
| `kEnd` | no payload |
| `kFill` | color and clip-box index |
| `kDrawView` | view id and final local offset |
| `kText` | text id and box index |
| `kImage` | image id and box index |
| `kBackgroundImage` | image, tiling/clip indices, repeat modes, and size mode and percentage-position metadata |
| `kBorder` | box indices, four colors, and four styles |
| `kClipRect` | rectangle and optional eight radii |
| `kRecordBox` | rectangle and optional eight radii |
| `kLinearGradient` | data offsets/counts and gradient parameters |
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

### 5.3 Optional Web positioning

The GN argument `enable_web_positioning` selects the renderer implementation.
SDK builds default to `false`. Native unit test builds default to `true` and
accept an explicit override to exercise the smaller build.

| Build entry point | Include Web positioning |
| --- | --- |
| GN | `enable_web_positioning = true` |
| Android Gradle | `-Penable_web_positioning=true` |
| iOS podspec generator | `--enable-web-positioning true` |
| HarmonyOS Explorer build script | `--enable_web_positioning` |

To change the SDK default, set `web_positioning_default` in
`renderer_defaults.gni` at the Lynx root. GN and Android Gradle share this
value. Gradle passes the same setting to native code and the Java compiler.
Android instrumentation builds default to enabled. Explicit build arguments
take precedence over both defaults.

The template codec always preserves `enableWebPositioning`. The renderer
checks `LayoutConfigs::UsesWebPositioning()` before applying the template
request. With either switch off, the initial position remains relative and
fixed layers paint at the page level. With both on, the initial position
is static. Layout resolves offsets against the containing block, while the
stacking context determines paint order. When a layer crosses a scroll
boundary, the display list carries its scroll ancestors and clips so that
drawing and hit testing follow the same viewport.

### 5.4 Cross-scroll clipping

A scroll host can move with an outer viewport and scroll its own content
at the same time. `PlatformRendererState::scroll_offset` describes the
host's content. Coordinate conversion applies it when crossing from the
host into its descendants. `ScrollProjection` describes the layer's motion
and clipping relative to its native parent. For example, if an outer
scroller moves a reparented host up by 15 and the host scrolls by 20, the
host moves up by 15 and a child in its content moves up by 35.

`PlatformEventTarget` reads the renderer's current projection for hit
testing, so a cached event tree follows scrolling without a second copy of
the projection. The host origin includes layout, sticky displacement and
projection exactly once. The projected clip is tested in the parent's
coordinate space, relative to the host's untransformed border box. With a
shared viewport clip, child hits fall within the host's padding box and the
host can still receive hits on its border.

The display list records scroll parents from the inner viewport to the
outermost one. Each platform-thread binding keeps the viewport sizes and
corner radii separate from the origins in layer coordinates. A scroll tick
visits only the bound layers, updates the origins and intersects the bounding
rectangles. It preserves the paint order, containing block and native parent.
A rectangular chain needs no rounded geometry.

On Android the JNI buffer starts with one (x, y) pair per rounded viewport.
Geometry updates append width, height and four clockwise (rx, ry) pairs per
viewport, starting at the top left. A recreated host can request the full
geometry before applying its first offset. Adjacent layers can share the
same local paths while keeping independent origins. The renderer clips in
the viewport space before applying the layer transform. Only corners that
can overlap the visible bounds require paths. Hit testing checks each
original elliptical edge. A very wide border can leave less space than the
opposite radius. Fitting the path to the padding box for drawing must not
enlarge the input region.

The iOS and HarmonyOS adapters need one mask. They request the convex
contour on demand and reuse it while the clip chain translates as a unit.
Hit testing also checks that mask when present. On iOS the projected
viewport stays underneath the renderer's overflow and clip-path masks.
Refreshing those masks preserves the projection and the geometry of any
native mask. Production Android builds omit the contour builder.

## 6. Update and Lifetime Rules

- A built `DisplayList` is move-only.
- Platform renderers retain non-empty display lists because direct buffers and
  native readers reference their owned storage.
- Content item and trailing-data buffers must remain stable for the duration of
  platform consumption.
- `Clear()` removes recorded content and subtree properties while preserving
  reusable content-buffer capacity.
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
- Run `dom_unittest_exec` with `enable_web_positioning` set to both values.
  `FragmentPositionTest.TemplateOptInRequiresRuntimeSupport` exercises
  the same template request in both builds.

When adding an operation:

1. Add the enum value and typed payload.
2. Add size/offset assertions where needed.
3. Record it once in the builder.
4. Update native, Android, and Darwin readers.
5. Add typed-buffer and behavior tests.
