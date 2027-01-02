// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef EXPLORER_DARWIN_MACOS_LYNX_EXPLORER_LYNXEXPLORER_EXPLORERMAPVIEW_H_
#define EXPLORER_DARWIN_MACOS_LYNX_EXPLORER_LYNXEXPLORER_EXPLORERMAPVIEW_H_

#import <AppKit/AppKit.h>

#include "lynx_view.h"

void RegisterExplorerMap(lynx::pub::LynxView::Builder &builder, NSView *parent);

#endif  // EXPLORER_DARWIN_MACOS_LYNX_EXPLORER_LYNXEXPLORER_EXPLORERMAPVIEW_H_
