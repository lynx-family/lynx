// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

export class TemplateBundleOption {
  private contextPoolSize: number = 0;
  private enableContextAutoRefill: boolean = false;
  private predecodeExternalStyleSheets: boolean = false;

  constructor(contextPoolSize: number, enableContextAutoRefill: boolean) {
    this.contextPoolSize = contextPoolSize;
    this.enableContextAutoRefill = enableContextAutoRefill;
  }

  /**
   * Predecode external stylesheets when building the bundle. Defaults to false.
   * Sheets with variable references can reuse the prepared result only when
   * the consuming page enables inline CSS variables.
   */
  public setPredecodeExternalStyleSheets(enable: boolean): void {
    this.predecodeExternalStyleSheets = enable;
  }

  public getPredecodeExternalStyleSheets(): boolean {
    return this.predecodeExternalStyleSheets;
  }

  public getContextPoolSize(): number {
    return this.contextPoolSize;
  }

  public getEnableContextAutoRefill(): boolean {
    return this.enableContextAutoRefill;
  }
}