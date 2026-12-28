# CHANGELOG

## Unreleased

- Tree queries `__GetParent`, `__FirstElement`, `__LastElement` and `__NextElement` can return `null`.
  `__GetElementByUniqueID` also admits `null` while retaining `undefined` for compatibility.
  Check `node != null` before accessing a missing result in strict TypeScript.

## 0.0.13

### Patch Changes

- Add `__AttachShadowRoot` and host-first overloads for `__AdoptStyleSheet`, `__RemoveStyleSheet`, and `__ReplaceStyleSheets`.

## 0.0.12

### Patch Changes

- Add `__RemoveStyleSheet` for removing all adoptions of a loaded stylesheet handle.

## 0.0.11

### Patch Changes

- Add `StyleSheetRef` and declarations for `__LoadStyleSheet`, `__AdoptStyleSheet`, and `__ReplaceStyleSheets`.

## 0.0.10

### Patch Changes

- Add Element event listener and dispatch API declarations.

## 0.0.9

### Patch Changes

- Add `emptyPatch` field in `__FlushElementTree` API.

## 0.0.8

### Patch Changes

- Add ElementInfo for `__CreateComponent` API.

## 0.0.7

### Patch Changes

- Add Element Template options API declarations.

## 0.0.6

### Patch Changes

- Add typed Element Template API declarations.

## 0.0.5

### Patch Changes

- Improve child-related Element API parameter names.

## 0.0.4

### Patch Changes

- Add Element Template APIs.

## 0.0.3

### Patch Changes

- Add `__CreateFrame` API

## 0.0.2

### Patch Changes

- Add `__ElementAnimate` API

## 0.0.1

### Patch Changes

- Add all Element API on this packages.
