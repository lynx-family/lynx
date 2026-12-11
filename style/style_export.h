// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef STYLE_STYLE_EXPORT_H_
#define STYLE_STYLE_EXPORT_H_

#if defined(_WIN32)
#define STYLE_EXPORT
#else  // _WIN32
#define STYLE_EXPORT __attribute__((visibility("default")))
#endif  // _WIN32

#endif  // STYLE_STYLE_EXPORT_H_
