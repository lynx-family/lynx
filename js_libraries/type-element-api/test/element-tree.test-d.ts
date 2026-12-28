// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { expectTypeOf, it } from 'vitest';
import type { ComposeElementRef, ElementRef } from '../types';

it('requires missing tree results to be handled before dereferencing', () => {
  const read = (node: ElementRef) => {
    // @ts-expect-error Detached nodes have no parent.
    __GetTag(__GetParent(node));
    // @ts-expect-error An empty node has no first child.
    __GetTag(__FirstElement(node));
    // @ts-expect-error An empty node has no last child.
    __GetTag(__LastElement(node));
    // @ts-expect-error The last sibling has no successor.
    __GetTag(__NextElement(node));
    const found = __GetElementByUniqueID(42);
    // @ts-expect-error A check for undefined alone still admits null.
    if (found !== undefined) __GetTag(found);
    if (found != null) return __GetTag(found);
  };
  expectTypeOf(read).returns.toEqualTypeOf<string | undefined>();
  expectTypeOf<typeof __GetElementByUniqueID>().returns.toEqualTypeOf<ElementRef | null | undefined>();
});

it('accepts both node representations for indexed edits', () => {
  const edit = (parent: ElementRef, child: ComposeElementRef) => {
    __InsertElementAt(parent, child, 0);
    __MoveElements(child, 1, 4, 2);
    __RemoveElementsAt(child, 1, 2);
    // @ts-expect-error The destination and count are distinct arguments.
    __MoveElements(child, 1, 4);
    // @ts-expect-error A script string is not an index.
    __InsertElementAt(child, parent, '0');
  };
  expectTypeOf(edit).returns.toBeVoid();
});
