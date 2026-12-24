// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

export interface HostScriptResources {
  /** Read UTF-8 text from a path relative to the platform's HSR resource root (up to 128 MiB per file). */
  readText(path: string): Promise<string>;
  /** Read unchanged binary data, up to 128 MiB per file. */
  readBytes(path: string): Promise<ArrayBuffer>;
}

function nativeResources(): HostScriptResources {
  const api = ((globalThis as unknown) as { resources?: HostScriptResources })
    .resources;
  if (!api) throw new Error('Host Script resource reading is unavailable');
  return api;
}

export const resources: HostScriptResources = {
  async readText(path) {
    return nativeResources().readText(path);
  },
  async readBytes(path) {
    return nativeResources().readBytes(path);
  },
};
