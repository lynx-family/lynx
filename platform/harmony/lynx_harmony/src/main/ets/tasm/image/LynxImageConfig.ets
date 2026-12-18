// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

export interface LynxImageConfig {
  /**
   * Whether to enable image load callback.
   */
  enableImageLoadCallback?: boolean;

  enableRedirectUrl?: boolean;

  /**
   * Whether to enable image downsampling by default. Defaults to false.
   * An explicit `downsampling` attribute on the image overrides this setting.
   */
  enableDownsampling?: boolean;
}
