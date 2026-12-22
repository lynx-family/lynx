// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_SHELL_COMMON_SHARED_GL_CONTEXT_H_
#define CLAY_SHELL_COMMON_SHARED_GL_CONTEXT_H_

#include "clay/gfx/gpu_object.h"

namespace clay {

// The lease owns this provider. Only the immutable queue may be requested
// from the platform thread; all native GL operations run on the group Raster.
class SharedGLContext {
 public:
  virtual ~SharedGLContext() = default;
  virtual bool MakeCurrent() = 0;
  virtual bool ClearCurrent() = 0;
  virtual GPUUnrefQueue* GetQueue() const = 0;
};

}  // namespace clay

#endif  // CLAY_SHELL_COMMON_SHARED_GL_CONTEXT_H_
