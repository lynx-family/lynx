// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_THIRD_PARTY_TXT_SRC_TXT_FONT_RUN_METRICS_H_
#define CLAY_THIRD_PARTY_TXT_SRC_TXT_FONT_RUN_METRICS_H_

#include <cstdint>
#include <string>

namespace txt {

// Read-only, backend-neutral resolved metrics for the first text run of a
// laid-out paragraph.
//
// Two independent availability bits are reported:
//   - `valid`: the vertical metrics below were resolved from the layout.
//   - `identity_available`: the identity fields below describe an actually
//     resolved typeface. When false, identity fields are left at unset
//     defaults and the requested descriptor is NOT copied into them; a
//     consumer must not interpret those defaults as the requested style.
//
// x_height is read from the font's own metrics. It must never be derived
// from a tight glyph bounding box, because the tight box of a single
// character does not carry the x-height of the typeface.
struct FontRunMetrics {
  // --- Resolved vertical metrics (valid == true when populated) ---

  // Signed ascent: negative, distance above the baseline.
  double ascent = 0;
  // Signed descent: positive, distance below the baseline.
  double descent = 0;
  // Real font x-height (positive); only valid when `x_height_available` is
  // true. When the backend does not expose an x-height this stays 0 and the
  // bit below is false; the 0 must not be read as a real x-height.
  float x_height = 0.f;
  // True when `x_height` was reported by the backend. False means the backend
  // does not expose this metric; the 0 default is unresolved and must not be
  // treated as a resolved value. No line-box or half-font-size heuristic may
  // substitute for it; the alignment keeps its native handling.
  bool x_height_available = false;
  // Greatest extent above the baseline, from font metrics.
  float top = 0.f;
  // Greatest extent below the baseline, from font metrics.
  float bottom = 0.f;

  // --- Resolved typeface identity (identity_available == true when populated)
  // typeface_id is backend-defined and is NOT required to be equal across
  // backends. It stays 0 when the backend does not retain a resolved
  // typeface handle, which means "unavailable" rather than a shared identity.
  uint32_t typeface_id = 0;
  // Family reported by the resolved typeface. Empty means the resolved
  // descriptor did not expose a family name; the bridge never echoes the
  // requested descriptor family. `family_resolved` is false when
  // `font_family` is not backed by a resolved typeface name.
  std::string font_family;
  bool family_resolved = false;
  int font_weight = 0;
  int font_slant = 0;

  // True when the vertical metrics were resolved by the backend.
  bool valid = false;
  // True when the identity fields above come from an actually resolved
  // typeface. False means identity is unavailable on this backend; identity
  // fields are unset defaults and must not be read as the requested style.
  bool identity_available = false;
};

}  // namespace txt

#endif  // CLAY_THIRD_PARTY_TXT_SRC_TXT_FONT_RUN_METRICS_H_
