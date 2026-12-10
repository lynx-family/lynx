// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.tasm.element;

import java.util.List;
import java.util.Objects;
import org.json.JSONArray;

/** Immutable subtree export options. Computed styles are omitted by default. */
public final class LynxElementJSONOptions {
  final String argument;

  private LynxElementJSONOptions(Builder builder) {
    argument = builder.computedStyles == null
        ? null
        : "{\"computedStyles\":" + builder.computedStyles + "}";
  }

  public static final class Builder {
    private String computedStyles;

    public Builder includeComputedStyles() {
      computedStyles = "true";
      return this;
    }

    public Builder includeComputedStyles(List<String> properties) {
      computedStyles = new JSONArray(Objects.requireNonNull(properties)).toString();
      return this;
    }

    public LynxElementJSONOptions build() {
      return new LynxElementJSONOptions(this);
    }
  }
}
