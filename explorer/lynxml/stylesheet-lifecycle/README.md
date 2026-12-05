# Stylesheet lifecycle in LynxML

This example attaches a shadow style scope and switches themes on its preview.
A page preview uses the same classes so you can compare the two scopes. The page
base styles live in the LynxML `<style>` block. The shadow preview's base and
theme stylesheets come from a separately fetched bundle.

## Run

Use Node.js 18+, npm, Python 3, and an Android host that supports native
`.lynxml` loading and `__AttachShadowRoot`. For example,
build [Lynx Explorer](../../android/README.md) with an SDK containing these APIs.
The `engine-version="4.2"` value in the XML is a parsing target, not a guarantee
that a released SDK has the new APIs. The page reports missing APIs explicitly.

From this directory:

```sh
npm ci --registry=https://registry.npmjs.org
npm run build
npm run serve
```

The build uses the public `@lynx-js/tasm` package's WebAssembly encoder. It emits
`dist/index.lynxml` and `dist/themes.bundle`; generated files are not checked in.

The encoder must match the host's bundle codec. If your host uses a different
codec, set `TASM_MODULE` to the absolute path of its compatible TASM package's
`index.js` when running `npm run build`. That module must expose
`getEncodeMode('wasm')`. Do not mix a custom host codec with the default public
bundle; the host will reject it before loading the CSS sections.

For an Android device connected over USB, in another terminal:

```sh
adb devices
DEVICE=your-device-serial
adb -s "$DEVICE" reverse tcp:3078 tcp:3078
adb -s "$DEVICE" shell am start -a android.intent.action.VIEW \
  -d 'lynx://open?url=http%3A%2F%2F127.0.0.1%3A3078%2Findex.lynxml' \
  com.lynx.explorer
```

You can also open `http://127.0.0.1:3078/index.lynxml` through the host's URL
launcher after setting up port forwarding. Keep the server running.

For a network-accessible server, set the bundle URL when building and open the
generated XML from that server:

```sh
STYLESHEET_BUNDLE_URL=https://example.com/demo/themes.bundle npm run build
```

Upload both generated files to the corresponding locations. Refresh the page
after rebuilding; this example does not require changes to the host app.

## Try it

Wait for **Ready - base styles**, then use the theme buttons. The page preview
stays white with gray 16px text throughout.

| Action                                  | Expected result                                                                        |
| --------------------------------------- | -------------------------------------------------------------------------------------- |
| Initial load                            | White shadow card, gray 16px text, opacity 1.                                        |
| Set Theme A                             | Pink card, red 30px text, card opacity 0.45.                                           |
| Set Theme B                             | Blue card and text. Theme B omits font size and opacity, so they return to 16px and 1. |
| Clear Themes                            | White card and gray text again. The adopted shadow base stylesheet remains active.    |
| Repeat the current theme or clear       | Returns false because the ordered adopted set is unchanged.                           |
| Set Theme A after clearing              | The original handle can be reused.                                                    |

The status shows the current theme and whether the action changed the shadow
scope's adopted set.

## Source and API flow

- `index.lynxml`: base CSS, main-thread script, preview elements, and buttons.
- `themes.json`: selector/property definitions for the shadow base and two themes.
- `build.mjs`: encodes those sections and substitutes the configured bundle URL.

The main-thread script creates both previews on `__RenderPage`, attaches a CSS
scope to the shadow preview's parent, and fetches the stylesheet bundle.

```js
__AttachShadowRoot(shadowHost);
// After the bundle loads:
const base = __LoadStyleSheet('shadow-base.css', response.url);
const a = __LoadStyleSheet('theme-a.css', response.url);
const b = __LoadStyleSheet('theme-b.css', response.url);
__AdoptStyleSheet(shadowHost, base);
```

The theme buttons call `__ReplaceStyleSheets(shadowHost, [base, a])` or its alias
`__ReplaceStyleSheet(shadowHost, [base, b])`. Clear calls
`__RemoveStyleSheet(shadowHost, activeSheet)` when a theme is active. The script
flushes the element tree after each action. Each replacement array supplies the
complete adopted set in cascade order. Loaded handles remain reusable.

The `.css` names identify compiled bundle sections, not standalone CSS files.
The replacement API also accepts raw CSS strings mixed with handles, validates
the complete array before updating, and returns false for invalid input or an
unchanged handle array. To update the page scope, call the stylesheet APIs with
only the handle or replacement array.
