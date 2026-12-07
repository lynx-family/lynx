// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type { Intrinsics } from './intrinsics.js';
import { ErrorCode } from './protocol.js';

export interface ResourceBackend {
  read(
    path: string,
    asText: boolean,
    callback: (error: string | null, result?: unknown) => void
  ): void;
}

export function installResourcesWithBackend(
  backend: ResourceBackend,
  intrinsics: Intrinsics
): { teardown: () => void } {
  let active = true;

  const read = (text: boolean) =>
    function readResource(...args: unknown[]): Promise<string | ArrayBuffer> {
      return new intrinsics.Promise<string | ArrayBuffer>((resolve, reject) => {
        if (!active) {
          reject(
            intrinsics.makeError(ErrorCode.InvalidState, ErrorCode.InvalidState)
          );
          return;
        }
        if (args.length !== 1 || typeof args[0] !== 'string') {
          reject(
            intrinsics.makeError(
              ErrorCode.InvalidArgument,
              ErrorCode.InvalidArgument
            )
          );
          return;
        }
        backend.read(args[0], text, (error, result) => {
          if (error) {
            reject(intrinsics.makeError(error, error));
          } else {
            resolve(result as string | ArrayBuffer);
          }
        });
      });
    };

  const api = {
    readText: read(true),
    readBytes: read(false),
  };

  const globalObj = globalThis as Record<string, unknown>;
  globalObj.resources = api;

  return {
    teardown() {
      active = false;
      if (globalObj.resources === api) {
        delete globalObj.resources;
      }
    },
  };
}
