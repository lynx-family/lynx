// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

/* eslint-disable */
export function encode(code: any, enableTrace?: boolean): EncodeResult;
export function encode_napi(code: any, enableTrace?: boolean): EncodeResult;
/**
 * Encode on a native thread pool. Concurrent calls run in parallel without
 * worker threads. Parallelism is bounded by the libuv thread pool
 * (UV_THREADPOOL_SIZE, default 4).
 */
export function encodeAsync(code: any, enableTrace?: boolean): Promise<EncodeResult>;
export function encode_wasm(code: any, enableTrace?: boolean): Promise<EncodeResult>;
export function lepusCheck(
  code: string,
  targetSdkVersion?: string,
  execute?: number
): Promise<any>;
export interface EncodeResult {
  status: number;
  buffer: Buffer;
  lepus_code: string;
  lepus_debug: string;
  error_msg: string;
  section_size: string;
  /** JSON-serialized encode phase durations, or an empty string when disabled. */
  trace: string;
}
export function supportNapi(binary?: string): boolean;
export function getEncodeMode(binary?: string): (
  options: any,
  enableTrace?: boolean
) => EncodeResult | Promise<EncodeResult>;
export function encrypt(token: string): string;
export function decrypt(token: string): string;
export function encrypt_wasm(token: string): Promise<string>;
export function decrypt_wasm(token: string): Promise<string>;
export function decode_napi(template: Uint8Array): any;
export function decode_wasm(template: Uint8Array): Promise<any>;
