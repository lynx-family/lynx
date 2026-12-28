# Fiber global bindings

Each entry in [the IDL directory](../../core/runtime/element_api/idl/) declares
a script name, a native method, a registration position, runtime visibility
and a callable signature. The same position can carry several overloads of
the same method. Keep overloads together in one file and in declaration order.

From the Lynx root, run the following commands after installing dependencies.

```sh
tools/env.sh python3 -B tools/element_api/generate.py generate
tools/env.sh python3 -B tools/element_api/test_contract.py
tools/env.sh pnpm --dir js_libraries/type-element-api test
```

The ordinary build reads the checked-in registry, declaration macro and name
constants. The generator also owns the marked part of the TypeScript package.
Keep complex script types outside the generated region. Lines starting with
`///` directly above an operation become its JSDoc.

## Adding an operation

1. Add a WebIDL operation and its implementation. Use the next unused position
   for a new global. Existing bytecode depends on registration order after VM
   filtering. A slot is the one-based position **before** runtime filtering.
2. Set `Runtime` to `"lepus,lepusng"` or `"lepusng"`. Explicitly select
   `Exposure=TypeScript` for a package declaration or `Exposure=Runtime` for
   an operation that stays outside that package.
3. Choose the parameter roles and result. `optional` permits omission and
   `?` permits null. Use separate overloads for parameter combinations, as
   in [custom layout](../../core/runtime/element_api/idl/layout.idl).
4. Run generation and tests. Add independent behavior tests for the native
   method. Include missing results, ordering, ownership and error cases where
   applicable.

## Compatibility review

`generate.py check` compares in memory and never updates checked-in files.
`generate.py review` prints the normalized surface for review against
[fiber.api](fiber.api). Normal generation never changes this snapshot.
The snapshot contains the slot, global name, exposure, native count check
and ordered signatures. `GE` and `EQ` capture direct minimum and exact counts.
A dash indicates that the source check found no supported direct count guard.
Native code may check further constraints. Review intentional differences
separately before changing the snapshot.

The checks cover the existing registry, fast path and direct handler guards.
They do not infer arbitrary native code semantics or detect all writes to a
global object. Keep the VM tests and review new registration paths.
