# ReactLynx CSS Consumer Type Snapshots

This suite verifies that changes to `@lynx-js/types` (including generated `types/common/csstype.d.ts` output from `tools/css_generator`) remain compatible with real ReactLynx (`@lynx-js/react`) consumer code before changes merge or publish.

## Coverage design

1. **Expanded declaration snapshot (`__snapshots__/css-declarations.snap`)**
   Resolves `@lynx-js/react` against the local `./types` entry points and snapshots the flattened, sorted TypeScript union type and shorthand/longhand classification of every property on `CSSProperties`. Any added or removed property, optionality change, classification change, or union member change produces a deterministic one-line diff.
2. **Per-property consumer usage matrix (`__snapshots__/css-usage.snap`)**
   Reads every property definition directly from `../../tools/css_generator/css_defines/*.json` and merges it with `keyof CSSProperties` (100% coverage asserted). Each property is tested against scalar widened types (`number`, `string`, `undefined`, `boolean`, `null`) and representative CSS literals/keywords across five real ReactLynx JSX patterns:
   - `inline`: `<view style={{ [prop]: value }} />`
   - `typed`: `const s: CSSProperties = { [prop]: value }; <text style={s} />`
   - `var`: `const styles = { card: { width: 100, [prop]: value } }; <view style={styles.card} />`
   - `const`: `const s = { width: 100, [prop]: value } as const; <view style={s} />`
   - `spread`: `const part = { [prop]: value }; <view style={{ width: 100, ...part }} />`
3. **Real-world scenarios & strict compiler flags (`__snapshots__/css-scenarios.snap`)**
   Exercises React unitless numeric properties, `@types/react` CSS fixtures, Lynx linear/relative layout and `-x-*` vendor properties, template literals (`` `${n}px` ``, `` `${n}rpx` ``), CSS custom properties (`--*`), string `style`, multi-element intrinsic tags, main-thread `Element` style methods, `exactOptionalPropertyTypes: true`, and negative typo/type guards.

## Commands

Run from `js_libraries/types` (included in `npm run test` and CI `lynx-types-check`):

```bash
# Run type tests and consumer snapshots
npm run test

# Update snapshots when intentionally changing or tightening CSS types
npx vitest --run -u
```
