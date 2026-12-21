// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import type { Intrinsics } from './intrinsics.js';
import type { HostScriptDomain } from './protocol.js';

export type HsrDebugScriptOp =
  | 'loadScript'
  | 'evaluate'
  | 'runOnThread'
  | 'bootstrap';

export interface HsrDebugScriptEntry {
  entryId: number;
  op: HsrDebugScriptOp;
  toolId: number;
  prevToolId: number;
  committed: boolean;
  status: 'running' | 'ok' | 'failed';
  error: string | null;
  timestamp: number;
  durationMs: number;
  url: string;
  sourceLength: number;
  sourcePreview: string;
}

export interface DebugLedgerDeps {
  domain: HostScriptDomain;
  getActiveToolId: () => number;
}

interface StoredScript {
  entry: HsrDebugScriptEntry;
  fullSource: string;
}

const MAX_SCRIPTS = 1000;
const MAX_SOURCE_PREVIEW = 200;

const str = (v: unknown) => (typeof v === 'string' ? v : undefined);
const num = (v: unknown) => (typeof v === 'number' ? v : 0);

export function createDebugLedger(
  deps: DebugLedgerDeps,
  intrinsics: Intrinsics
) {
  let nextScriptId = 1;
  let scriptsDropped = 0;

  const scripts: StoredScript[] = [];
  const activeFrames: StoredScript[] = [];
  const scriptOps = new intrinsics.Set<string>([
    'loadScript',
    'evaluate',
    'runOnThread',
    'bootstrap',
  ]);

  const nonNegInt = (v: unknown) =>
    typeof v === 'number' &&
    intrinsics.NumberIsFinite(v) &&
    intrinsics.MathFloor(v) === v &&
    v >= 0
      ? v
      : undefined;

  return {
    beginScript(payload: Record<string, unknown>): void {
      const rawOp = str(payload.op);
      const op: HsrDebugScriptOp =
        rawOp && scriptOps.has(rawOp)
          ? (rawOp as HsrDebugScriptOp)
          : 'evaluate';
      const source = str(payload.source) ?? '';
      const compact = source.replace(/\s+/g, ' ').trim();
      const record: StoredScript = {
        entry: {
          entryId: nextScriptId++,
          op,
          toolId: num(payload.toolId),
          prevToolId: num(payload.prevToolId),
          committed: op === 'evaluate' || op === 'runOnThread',
          status: 'running',
          error: null,
          timestamp: intrinsics.DateNow(),
          durationMs: 0,
          url: str(payload.url) ?? '',
          sourceLength: source.length,
          sourcePreview:
            compact.length <= MAX_SOURCE_PREVIEW
              ? compact
              : compact.slice(0, MAX_SOURCE_PREVIEW) + '...',
        },
        fullSource: source,
      };
      scripts.push(record);
      activeFrames.push(record);
    },

    endScript(payload: Record<string, unknown>): void {
      const toolId = num(payload.toolId);
      let idx = activeFrames.length;
      while (--idx >= 0 && activeFrames[idx].entry.toolId !== toolId) {}
      if (idx < 0) return;
      const [record] = activeFrames.splice(idx, 1);
      const entry = record.entry;
      entry.status = payload.status === 'failed' ? 'failed' : 'ok';
      entry.committed = Boolean(payload.committed);
      entry.error = str(payload.error) || null;
      entry.durationMs = Math.max(0, intrinsics.DateNow() - entry.timestamp);
      while (scripts.length > MAX_SCRIPTS) {
        scripts.shift();
        scriptsDropped++;
      }
    },

    inspect(
      kind: string,
      options: Record<string, unknown>,
      entryIdRaw?: unknown
    ): Record<string, unknown> {
      if (kind === 'scriptSource') {
        const entryId = num(entryIdRaw);
        const rec = scripts.find((r) => r.entry.entryId === entryId);
        return rec
          ? {
              found: true,
              entryId,
              op: rec.entry.op,
              url: rec.entry.url,
              toolId: rec.entry.toolId,
              sourceLength: rec.entry.sourceLength,
              source: rec.fullSource,
            }
          : { found: false, entryId };
      }

      const op = str(options.op);
      const status = str(options.status);
      const limit = Math.min(
        nonNegInt(options.limit) ?? MAX_SCRIPTS,
        MAX_SCRIPTS
      );
      const matched = scripts
        .filter(
          ({ entry: e }) =>
            (op === undefined || e.op === op) &&
            (status === undefined || e.status === status)
        )
        .map(({ entry: e }) => ({ ...e }));
      return {
        domain: deps.domain,
        activeToolId: deps.getActiveToolId(),
        total: scripts.length,
        dropped: scriptsDropped,
        items: limit === 0 ? [] : matched.slice(-limit),
      };
    },

    clear(): void {
      scripts.length = 0;
      activeFrames.length = 0;
      scriptsDropped = 0;
    },
  };
}
