# AGENTS.md

## Scope

This directory contains the renderer-side list mediators in `mediator/`. Shared renderer and platform definitions live in `core/list/decoupled_list_types.h`.

## Edit Rules

- Keep element integration in the mediators. List adapters, layout managers, anchors, and animation logic live in `core/list/`.
- Check renderer and platform consumers when changing shared properties or enums.

## Common Regression Symptoms

- Incremental list updates duplicate, drop, or reorder children after adapter or children-helper changes.
- Scroll anchoring or insert/remove positioning regresses after anchor-manager changes.
- List item lifecycle events are lost or reordered during binding and recycling.

## Validate

Use `lynx-cpp-test` and start with:

- `dom_unittest_exec` for renderer integration
- `list_container_testset_exec` for container behavior
