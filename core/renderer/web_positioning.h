// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_WEB_POSITIONING_H_
#define CORE_RENDERER_WEB_POSITIONING_H_

namespace lynx {

// Small hooks in shared code are folded away when GN omits the positioning
// translation units. This capability is independent of the template flag.
#if LYNX_ENABLE_WEB_POSITIONING
inline constexpr bool kSupportsWebPositioning = true;
#else
inline constexpr bool kSupportsWebPositioning = false;
#endif

}  // namespace lynx

#endif  // CORE_RENDERER_WEB_POSITIONING_H_
