import * as fs from 'fs';
import * as http from 'http';
import * as https from 'https';
import * as path from 'path';
import * as zlib from 'zlib';

export type HeadlessRenderer = 'software';
export type NativeModulesMap = Record<string, object>;
export type NativeModuleThread = 'bts' | 'mts';
export interface NativeModuleOptions {
  /** Defaults to both enabled runtimes. */
  threads?: readonly NativeModuleThread[];
}
export interface CaptureFrameOptions {
  crop?: { x: number; y: number; width: number; height: number };
}
export const LynxResourceType = {
  Generic: 0,
  Image: 1,
  Font: 2,
  Lottie: 3,
  Video: 4,
  SVG: 5,
  Template: 6,
  LynxCoreJS: 7,
  LazyBundle: 8,
  I18NText: 9,
  Theme: 10,
  ExternalJSSource: 11,
  ExternalByteCode: 12,
  Assets: 13,
} as const;

export interface HeadlessLynxViewOptions {
  /** Enable the background JavaScript runtime. Defaults to true. */
  enableJSRuntime?: boolean;
  /**
   * Defaults to enabled on builds with Canvas and an active JS runtime.
   * Set to false for untrusted templates. Canvas can load local files
   * independently of the view's resource fetcher.
   */
  enableCanvas?: boolean;
  /** A fixed logical width, or 'auto' to measure the page. */
  width?: number | 'auto';
  /** A fixed logical height, or 'auto' to measure the page. */
  height?: number | 'auto';
  /** Logical width constraint. Requires width: 'auto'. */
  maxWidth?: number;
  /** Logical height constraint. Requires height: 'auto'. */
  maxHeight?: number;
  devicePixelRatio?: number;
  timeoutMs?: number;
  renderer?: HeadlessRenderer;
  resourcesPath?: string;
  resourceFetcher?: ResourceFetcher;
  /**
   * Local roots searched synchronously by the native resource loader before it
   * falls back to the asynchronous JavaScript fetcher. This is required by
   * bundles that use synchronous `lynx.loadScript` calls.
   */
  resourceRootPaths?: string[];
  /** Create the Lynx view in a shared BTS runtime group. */
  groupName?: string;
  /**
   * Host objects available to MTS and, when enabled, BTS. Methods can return
   * a value synchronously and invoke one-shot callbacks inline or later.
   * Rejected promises and conversion errors are reported via onErrorOccurred.
   * Each reload installs fresh modules and invalidates outstanding callbacks.
   */
  nativeModules?: NativeModulesMap;
  /** Optional per-module runtime selection for nativeModules. */
  modules?: Record<string, NativeModuleOptions>;
  onErrorOccurred?: NativeErrorHandler;
}

export interface LoadTemplateOptions {
  url?: string;
  initialData?: object | string;
  globalProps?: object | string;
  processor?: string;
  readOnly?: boolean;
  enableRecycleTemplateBundle?: boolean;
}

export interface UpdateDataOptions {
  globalProps?: object | string;
  processor?: string;
  readOnly?: boolean;
}

export interface ScreenshotOptions<Metadata extends boolean = false> {
  settleMs?: number;
  withMetadata?: Metadata;
}

export interface ScreenshotWithMetadataOptions extends ScreenshotOptions<true> {
  withMetadata: true;
}

export interface ScreenshotResult {
  /** PNG bytes and physical pixel dimensions from the same frame. */
  data: Buffer;
  width: number;
  height: number;
  layoutSize: { width: number; height: number };
  devicePixelRatio: number;
}

export type NativeFrame = {
  width: number;
  height: number;
  data: Buffer;
};

export type NativeTemplateLoader = {
  _loadTemplate(
    url: string,
    buffer: Buffer,
    initialData: string,
    globalProps: string,
    processor: string,
    readOnly: boolean,
    enableRecycleTemplateBundle: boolean,
    requestId: number
  ): Promise<void>;
  _cancelTemplateFetch?: (requestId: number, error: Error) => void;
};

type NativeHeadlessLynxView = NativeTemplateLoader & {
  _updateData(
    data: string,
    globalProps: string,
    processor: string,
    readOnly: boolean
  ): void;
  _updateGlobalProps(globalProps: string): void;
  _invokeCDPFromSDK(cdpMsg: string): Promise<string>;
  _evaluateScript(url: string, script: string): void;
  _sendGlobalEvent(name: string, paramsJson: string): void;
  _sendTouchEvent(eventName: string, tag: number): void;
  _setErrorHandler(handler?: NativeErrorHandler): void;
  _waitForFrame(): Promise<void>;
  _waitForCanvasStartup?(): Promise<void> | undefined;
  _forceFrame(): void;
  _captureFrame(
    metadata?: boolean
  ): NativeFrame & { layoutSize?: ScreenshotResult['layoutSize'] };
  _getViewId(): string;
  _destroy(): void;
};

export type NativeErrorHandler = (
  errorLevel: string,
  errorCode: number,
  message: string,
  fixSuggestion: string,
  customInfo: Record<string, string>,
  logboxOnly: boolean
) => void;

export type NativeBinding = {
  supportsCanvas?: boolean;
  HeadlessLynxViewNative: new (
    resourcesPath: string,
    width: number | 'auto',
    height: number | 'auto',
    devicePixelRatio: number,
    resourceFetcher: ResourceFetcher,
    resourceRootPaths: string[],
    groupName: string,
    enableJSRuntime?: boolean,
    nativeModules?: NativeModulesMap,
    nativeModuleMethods?: string[][],
    mtsModuleMethods?: string[][],
    maxWidth?: number,
    maxHeight?: number,
    enableCanvas?: boolean
  ) => NativeHeadlessLynxView;
  initGlobalEnv(
    enableDevtool: boolean,
    defaultKeys?: string[],
    defaultValues?: string[]
  ): void;
  LynxEnv: {
    startTrace(filePath: string): Promise<void>;
    stopTrace(): Promise<void>;
    connectDevtools(schema: string): boolean;
    setAppInfo(optionKeys: string[], optionValues: string[]): void;
    setClosePageCallback(callback?: (() => void) | null): void;
    setDevtoolSwitch(key: string, value: boolean): void;
    setLogLevel(level: number): void;
    setOpenCardCallback(callback?: ((url: string) => void) | null): void;
  };
  LynxHostScript: {
    install(resourceRoot: string): void;
    isInstalled(): boolean;
    loadScript(
      source: string,
      url: string,
      thread: number,
      timeoutMs: number
    ): Promise<void> & { cancel?(error?: Error): boolean };
    evaluate(
      expression: string,
      url: string,
      thread: number,
      debug: boolean,
      timeoutMs?: number
    ): Promise<{ hasValue: boolean; valueJson?: string }> & {
      cancel?(error?: Error): boolean;
    };
  };
};

export type ResourceFetcher = (
  url: string,
  type: number,
  callback: (
    error: Error | null,
    data: ArrayBuffer | Uint8Array | Buffer | null
  ) => void
) => void;

const DEFAULT_WIDTH = 390;
const DEFAULT_HEIGHT = 844;
const DEFAULT_DPR = 2;
const DEFAULT_TIMEOUT_MS = 10000;
const DEFAULT_SCREENSHOT_SETTLE_MS = 100;

const PNG_SIGNATURE = Buffer.from([
  0x89,
  0x50,
  0x4e,
  0x47,
  0x0d,
  0x0a,
  0x1a,
  0x0a,
]);

let crcTable: number[] | undefined;

function makeCrcTable(): number[] {
  if (crcTable) {
    return crcTable;
  }
  crcTable = [];
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) {
      c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    }
    crcTable[n] = c >>> 0;
  }
  return crcTable;
}

function crc32(buffer: Buffer): number {
  const table = makeCrcTable();
  let c = 0xffffffff;
  for (const byte of buffer) {
    c = table[(c ^ byte) & 0xff] ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) >>> 0;
}

function pngChunk(type: string, data: Buffer): Buffer {
  const typeBuffer = Buffer.from(type, 'ascii');
  const length = Buffer.allocUnsafe(4);
  length.writeUInt32BE(data.length, 0);
  const crc = Buffer.allocUnsafe(4);
  crc.writeUInt32BE(crc32(Buffer.concat([typeBuffer, data])), 0);
  return Buffer.concat([length, typeBuffer, data, crc]);
}

export function encodeRgbaPng(
  width: number,
  height: number,
  rgba: Buffer
): Buffer {
  const expectedLength = width * height * 4;
  if (rgba.length !== expectedLength) {
    throw new Error(
      `invalid frame size: expected ${expectedLength}, got ${rgba.length}`
    );
  }

  const pngHeader = Buffer.allocUnsafe(13);
  pngHeader.writeUInt32BE(width, 0);
  pngHeader.writeUInt32BE(height, 4);
  pngHeader[8] = 8;
  pngHeader[9] = 6;
  pngHeader[10] = 0;
  pngHeader[11] = 0;
  pngHeader[12] = 0;

  const stride = width * 4;
  const pngData = Buffer.allocUnsafe((stride + 1) * height);
  for (let y = 0; y < height; y++) {
    const outOffset = y * (stride + 1);
    pngData[outOffset] = 0;
    for (let x = 0; x < width; x++) {
      const sourceOffset = y * stride + x * 4;
      const targetOffset = outOffset + 1 + x * 4;
      const alpha = rgba[sourceOffset + 3];
      if (alpha === 255) {
        pngData[targetOffset] = rgba[sourceOffset];
        pngData[targetOffset + 1] = rgba[sourceOffset + 1];
        pngData[targetOffset + 2] = rgba[sourceOffset + 2];
      } else {
        const inverseAlpha = 255 - alpha;
        pngData[targetOffset] = Math.round(
          (rgba[sourceOffset] * alpha + 255 * inverseAlpha) / 255
        );
        pngData[targetOffset + 1] = Math.round(
          (rgba[sourceOffset + 1] * alpha + 255 * inverseAlpha) / 255
        );
        pngData[targetOffset + 2] = Math.round(
          (rgba[sourceOffset + 2] * alpha + 255 * inverseAlpha) / 255
        );
      }
      pngData[targetOffset + 3] = 255;
    }
  }

  return Buffer.concat([
    PNG_SIGNATURE,
    pngChunk('IHDR', pngHeader),
    pngChunk('IDAT', zlib.deflateSync(pngData)),
    pngChunk('IEND', Buffer.alloc(0)),
  ]);
}

export function normalizeJson(value: object | string | undefined): string {
  if (value === undefined) {
    return '';
  }
  return typeof value === 'string' ? value : JSON.stringify(value);
}

export function normalizeBuffer(
  input: ArrayBuffer | Uint8Array | Buffer
): Buffer {
  if (Buffer.isBuffer(input)) {
    return input;
  }
  if (input instanceof Uint8Array) {
    return Buffer.from(input.buffer, input.byteOffset, input.byteLength);
  }
  return Buffer.from(input);
}

export function withTimeout<T>(
  promise: Promise<T>,
  timeoutMs: number,
  action: string,
  shouldReject?: (error: Error) => boolean
): Promise<T> {
  let timer: NodeJS.Timeout | undefined;
  const timeout = new Promise<never>((_, reject) => {
    timer = setTimeout(() => {
      const error = new Error(`${action} timed out after ${timeoutMs}ms`);
      let rejectTimeout = true;
      if (shouldReject) {
        try {
          rejectTimeout = shouldReject(error);
        } catch {
          rejectTimeout = true;
        }
      }
      if (rejectTimeout) {
        reject(error);
      }
    }, timeoutMs);
  });
  return Promise.race([promise, timeout]).finally(() => {
    if (timer) {
      clearTimeout(timer);
    }
  });
}

let nextTemplateLoadId = 0;

export function loadTemplateWithTimeout(
  native: NativeTemplateLoader,
  input: ArrayBuffer | Uint8Array | Buffer,
  options: LoadTemplateOptions,
  timeoutMs: number
): Promise<void> {
  const requestId = ++nextTemplateLoadId;
  return withTimeout(
    native._loadTemplate(
      options.url ?? '',
      normalizeBuffer(input),
      normalizeJson(options.initialData),
      normalizeJson(options.globalProps),
      options.processor ?? '',
      options.readOnly ?? false,
      options.enableRecycleTemplateBundle ?? false,
      requestId
    ),
    timeoutMs,
    'loadTemplate',
    (error) => {
      if (typeof native._cancelTemplateFetch === 'function') {
        native._cancelTemplateFetch(requestId, error);
      }
      return true;
    }
  );
}

function delay(ms: number): Promise<void> {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

function resolveScreenshotSettleMs(settleMs: number | undefined): number {
  const resolved =
    settleMs === undefined ? DEFAULT_SCREENSHOT_SETTLE_MS : settleMs;
  if (!Number.isFinite(resolved) || resolved < 0) {
    throw new Error('settleMs must be a non-negative number');
  }
  return resolved;
}

function resolvePackageRoot(): string {
  return path.resolve(__dirname, '..');
}

function resolvePackageName(): string {
  const override = process.env.LYNX_NODE_LYNX_NATIVE_PACKAGE_NAME;
  if (override) {
    return override;
  }
  const packageJsonPath = path.join(resolvePackageRoot(), 'package.json');
  try {
    const packageJson = JSON.parse(fs.readFileSync(packageJsonPath, 'utf8'));
    if (typeof packageJson.name === 'string' && packageJson.name.length > 0) {
      return packageJson.name;
    }
  } catch {
    // Fall through to the public package name when running from a partial build tree.
  }
  return '@lynx-js/node-lynx';
}

function resolveNativeAddonPathOverride(): string | undefined {
  const override = process.env.LYNX_NODE_LYNX_NATIVE_ADDON_PATH;
  return override ? path.resolve(override) : undefined;
}

export function defaultResourcesPath(): string {
  const override = process.env.LYNX_NODE_LYNX_RESOURCES_PATH;
  if (override) {
    return path.resolve(override);
  }
  return path.join(resolvePackageRoot(), 'resources');
}

export function loadNodeLynxNativeBinding(): NativeBinding {
  const nativeAddonPath = resolveNativeAddonPathOverride();
  if (nativeAddonPath) {
    try {
      return require(nativeAddonPath);
    } catch (error) {
      const message = error instanceof Error ? error.message : String(error);
      throw new Error(
        `Unable to load native addon from LYNX_NODE_LYNX_NATIVE_ADDON_PATH=${nativeAddonPath}: ${message}`
      );
    }
  }

  const packageName = `${resolvePackageName()}-${process.platform}-${
    process.arch
  }`;
  try {
    return require(packageName);
  } catch (packageError) {
    const packageRoot = resolvePackageRoot();
    const localPaths = [
      path.join(
        packageRoot,
        'platform',
        `${process.platform}-${process.arch}`,
        'node_lynx.node'
      ),
      path.join(
        packageRoot,
        'build',
        process.platform,
        'Release',
        'node_lynx.node'
      ),
      path.join(
        packageRoot,
        'build',
        process.platform,
        'Debug',
        'node_lynx.node'
      ),
    ];
    let localError: unknown;
    for (const localPath of localPaths) {
      if (!fs.existsSync(localPath)) {
        continue;
      }
      try {
        return require(localPath);
      } catch (error) {
        localError = error;
      }
    }
    if (localError) {
      throw localError;
    }
    throw packageError;
  }
}

function createAbortError(signal?: AbortSignal): Error {
  const reason = (signal as { reason?: unknown } | undefined)?.reason;
  if (reason instanceof Error) {
    return reason;
  }
  const error = new Error(
    typeof reason === 'string' && reason.length > 0 ? reason : 'Request aborted'
  );
  error.name = 'AbortError';
  return error;
}

function readHttpUrl(
  url: string,
  redirects = 5,
  signal?: AbortSignal
): Promise<Buffer> {
  return new Promise((resolve, reject) => {
    if (signal?.aborted) {
      reject(createAbortError(signal));
      return;
    }
    let completed = false;
    let activeResponse: http.IncomingMessage | undefined;
    let request: http.ClientRequest | undefined;
    const cleanup = (): void => {
      if (signal) {
        signal.removeEventListener('abort', onAbort);
      }
    };
    const resolveOnce = (value: Buffer): void => {
      if (completed) {
        return;
      }
      completed = true;
      cleanup();
      resolve(value);
    };
    const rejectOnce = (error: unknown): void => {
      if (completed) {
        return;
      }
      completed = true;
      cleanup();
      reject(error instanceof Error ? error : new Error(String(error)));
    };
    const onAbort = (): void => {
      const error = createAbortError(signal);
      activeResponse?.destroy(error);
      request?.destroy(error);
      rejectOnce(error);
    };
    if (signal) {
      signal.addEventListener('abort', onAbort, { once: true });
    }

    const client = url.startsWith('https:') ? https : http;
    request = client.get(url, (response) => {
      activeResponse = response;
      if (signal?.aborted) {
        response.destroy(createAbortError(signal));
        return;
      }
      response.on('error', rejectOnce);
      const statusCode = response.statusCode ?? 0;
      const location = response.headers.location;
      if (statusCode >= 300 && statusCode < 400 && location && redirects > 0) {
        response.resume();
        const next = new URL(location, url).toString();
        readHttpUrl(next, redirects - 1, signal).then(resolveOnce, rejectOnce);
        return;
      }
      if (statusCode < 200 || statusCode >= 300) {
        response.resume();
        rejectOnce(
          new Error(`request failed with status ${statusCode}: ${url}`)
        );
        return;
      }
      const chunks: Buffer[] = [];
      response.on('data', (chunk) =>
        chunks.push(Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk))
      );
      response.on('end', () => resolveOnce(Buffer.concat(chunks)));
    });
    request.on('error', rejectOnce);
  });
}

export async function fetchBuffer(
  url: string,
  options?: { signal?: AbortSignal }
): Promise<Buffer> {
  const signal = options?.signal;
  if (signal?.aborted) {
    throw createAbortError(signal);
  }
  if (url.startsWith('file://')) {
    return fs.promises.readFile(new URL(url), signal ? { signal } : undefined);
  }
  if (path.isAbsolute(url)) {
    return fs.promises.readFile(url, signal ? { signal } : undefined);
  }
  if (url.startsWith('http://') || url.startsWith('https://')) {
    if (typeof fetch === 'function') {
      const response = await fetch(url, signal ? { signal } : undefined);
      if (!response.ok) {
        throw new Error(
          `request failed with status ${response.status}: ${url}`
        );
      }
      return Buffer.from(await response.arrayBuffer());
    }
    return readHttpUrl(url, 5, signal);
  }
  throw new Error(`unsupported resource url: ${url}`);
}

export const defaultResourceFetcher: ResourceFetcher = (
  url,
  _type,
  callback
) => {
  fetchBuffer(url)
    .then((buffer) => callback(null, buffer))
    .catch((error) =>
      callback(error instanceof Error ? error : new Error(String(error)), null)
    );
};

/** List callable methods, including inherited ones, as [module, ...methods]. */
function listNativeModuleMethods(input?: NativeModulesMap): string[][] {
  const modules = input ?? {};
  return Object.keys(modules)
    .map((name) => {
      const module = modules[name] as Record<string, unknown>;
      const methods = new Set<string>();
      let owner = module && typeof module === 'object' ? module : null;
      for (; owner; owner = Object.getPrototypeOf(owner)) {
        for (const key of Object.getOwnPropertyNames(owner)) {
          if (key in Object.prototype) continue;
          try {
            if (typeof module[key] === 'function') methods.add(key);
          } catch {
            // A throwing getter is not a callable method.
          }
        }
      }
      return [name, ...Array.from(methods)];
    })
    .filter((row) => row[0] && row.length > 1);
}

function selectModuleMethods(options: HeadlessLynxViewOptions) {
  const bts: string[][] = [];
  const mts: string[][] = [];
  for (const row of listNativeModuleMethods(options.nativeModules)) {
    const threads = options.modules?.[row[0]]?.threads;
    if (
      threads !== undefined &&
      (!Array.isArray(threads) ||
        !threads.length ||
        threads.some((thread) => thread !== 'mts' && thread !== 'bts'))
    ) {
      throw new TypeError('Module threads must contain mts, bts, or both');
    }
    if (
      options.enableJSRuntime !== false &&
      (!threads || threads.includes('bts'))
    ) {
      bts.push(row);
    }
    if (!threads || threads.includes('mts')) mts.push(row);
  }
  return { bts, mts };
}

export class HeadlessLynxView {
  private readonly native: NativeHeadlessLynxView;
  private readonly timeoutMs: number;
  private readonly adaptive: boolean;
  private readonly enableCanvas: boolean;
  private readonly devicePixelRatio: number;
  private readonly resourceFetcher: ResourceFetcher;
  private destroyed = false;

  constructor(options: HeadlessLynxViewOptions = {}) {
    const renderer = options.renderer ?? 'software';
    if (renderer !== 'software') {
      throw new Error(`unsupported headless renderer: ${renderer}`);
    }
    const width = options.width ?? DEFAULT_WIDTH;
    const height = options.height ?? DEFAULT_HEIGHT;
    const devicePixelRatio = options.devicePixelRatio ?? DEFAULT_DPR;
    for (const [name, value, limitName, limit] of [
      ['width', width, 'maxWidth', options.maxWidth],
      ['height', height, 'maxHeight', options.maxHeight],
    ] as const) {
      if (value !== 'auto' && (!Number.isFinite(value) || value <= 0)) {
        throw new TypeError(`${name} must be a positive number or 'auto'`);
      }
      if (limit !== undefined) {
        if (value !== 'auto') {
          throw new TypeError(`${limitName} requires ${name}: 'auto'`);
        }
        if (!Number.isFinite(limit) || limit <= 0) {
          throw new TypeError(`${limitName} must be a positive number`);
        }
      }
    }
    if (!Number.isFinite(devicePixelRatio) || devicePixelRatio <= 0) {
      throw new TypeError('devicePixelRatio must be a positive number');
    }
    this.adaptive = width === 'auto' || height === 'auto';
    this.devicePixelRatio = devicePixelRatio;
    if (this.adaptive) {
      // Budget the initial drawing surface, keeping the reference screen intact.
      const initialPixels = (size: number, limit?: number) => {
        const pixels = size * devicePixelRatio;
        if (limit === undefined) return pixels;
        return Math.min(pixels, Math.max(1, limit * devicePixelRatio));
      };
      const w = initialPixels(
        width === 'auto' ? DEFAULT_WIDTH : width,
        options.maxWidth
      );
      const h = initialPixels(
        height === 'auto' ? DEFAULT_HEIGHT : height,
        options.maxHeight
      );
      if (w < 1 || h < 1 || w * h > 32 * 1024 * 1024) {
        throw new RangeError('invalid or oversized initial screen');
      }
    }

    const { bts, mts } = selectModuleMethods(options);
    const binding = loadNodeLynxNativeBinding();
    const enableJSRuntime = options.enableJSRuntime ?? true;
    const {
      enableCanvas = binding.supportsCanvas === true && enableJSRuntime,
    } = options;
    if (typeof enableCanvas !== 'boolean') {
      throw new TypeError('enableCanvas must be a boolean');
    }
    if (enableCanvas) {
      if (!binding.supportsCanvas) {
        throw new Error('This node-lynx build does not support Canvas');
      }
      if (!enableJSRuntime) {
        throw new Error('Canvas requires enableJSRuntime');
      }
      if (
        options.nativeModules &&
        'CanvasNativeModule' in options.nativeModules
      ) {
        throw new Error(
          'CanvasNativeModule is reserved when Canvas is enabled'
        );
      }
    }
    this.enableCanvas = enableCanvas;
    this.timeoutMs = options.timeoutMs ?? DEFAULT_TIMEOUT_MS;
    this.resourceFetcher = options.resourceFetcher ?? defaultResourceFetcher;
    this.native = new binding.HeadlessLynxViewNative(
      options.resourcesPath ?? defaultResourcesPath(),
      width,
      height,
      devicePixelRatio,
      this.resourceFetcher,
      options.resourceRootPaths ?? [],
      options.groupName ?? '',
      enableJSRuntime,
      options.nativeModules,
      bts,
      mts,
      options.maxWidth ?? 0,
      options.maxHeight ?? 0,
      enableCanvas
    );
    if (options.onErrorOccurred) {
      this.native._setErrorHandler(options.onErrorOccurred);
    }
  }

  async loadTemplate(
    input: ArrayBuffer | Uint8Array | Buffer,
    options: LoadTemplateOptions = {}
  ): Promise<void> {
    this.assertAlive();
    await loadTemplateWithTimeout(this.native, input, options, this.timeoutMs);
  }

  async loadTemplateFromUrl(
    url: string,
    options: Omit<LoadTemplateOptions, 'url'> = {}
  ): Promise<void> {
    this.assertAlive();
    const buffer = await withTimeout(
      new Promise<Buffer>((resolve, reject) =>
        this.resourceFetcher(url, LynxResourceType.Template, (err, data) => {
          if (err) return reject(err);
          const buf = data ? normalizeBuffer(data) : null;
          if (!buf?.length) return reject(new Error(`empty resource: ${url}`));
          resolve(buf);
        })
      ),
      this.timeoutMs,
      `download ${url}`
    );
    await this.loadTemplate(buffer, { ...options, url });
  }

  updateData(data: object | string, options: UpdateDataOptions = {}): void {
    this.assertAlive();
    this.native._updateData(
      normalizeJson(data),
      normalizeJson(options.globalProps),
      options.processor ?? '',
      options.readOnly ?? false
    );
  }

  updateGlobalProps(globalProps: object | string): void {
    this.assertAlive();
    this.native._updateGlobalProps(normalizeJson(globalProps));
  }

  invokeCDPFromSDK(cdpMsg: string): Promise<string> {
    this.assertAlive();
    return withTimeout(
      this.native._invokeCDPFromSDK(cdpMsg),
      this.timeoutMs,
      'invokeCDPFromSDK'
    );
  }

  /**
   * Schedule JavaScript in this view's BTS runtime. Evaluation failures are
   * reported through `onErrorOccurred`.
   */
  evaluateScript(url: string, script: string): void {
    this.assertAlive();
    if (!url || !script) {
      throw new Error('evaluateScript requires a URL and script');
    }
    this.native._evaluateScript(url, script);
  }

  sendGlobalEvent(name: string, params: unknown[] = []): void {
    this.assertAlive();
    if (!name || typeof name !== 'string' || !Array.isArray(params)) {
      throw new Error(
        'sendGlobalEvent requires a non-empty name and params array'
      );
    }
    this.native._sendGlobalEvent(name, JSON.stringify(params));
  }

  sendTouchEvent(eventName: string, tag: number): void {
    this.assertAlive();
    this.native._sendTouchEvent(eventName, tag);
  }

  private readFrame(metadata: boolean) {
    this.assertAlive();
    const frame = this.native._captureFrame(metadata);
    const expectedLength = frame.width * frame.height * 4;
    if (frame.data.length !== expectedLength) {
      throw new Error(
        `invalid frame size: expected ${expectedLength}, got ${frame.data.length}`
      );
    }
    return frame;
  }

  /** Capture the latest rendered RGBA8888 frame; optional `crop` uses physical pixels. */
  captureFrame(options?: CaptureFrameOptions): NativeFrame {
    const frame = this.readFrame(false);
    const crop = options?.crop;
    if (!crop) return frame;
    const raw = [crop.x, crop.y, crop.width, crop.height];
    const [ix, iy, iw, ih] = raw.map(Math.trunc);
    if (
      !raw.every(Number.isFinite) ||
      ix < 0 ||
      iy < 0 ||
      iw <= 0 ||
      ih <= 0 ||
      ix + iw > frame.width ||
      iy + ih > frame.height
    ) {
      throw new Error(
        `invalid crop rect for frame ${frame.width}x${frame.height}`
      );
    }
    const rowBytes = iw * 4;
    const srcStride = frame.width * 4;
    const dst = Buffer.allocUnsafe(rowBytes * ih);
    for (let row = 0; row < ih; row++) {
      const src = (iy + row) * srcStride + ix * 4;
      frame.data.copy(dst, row * rowBytes, src, src + rowBytes);
    }
    return { width: iw, height: ih, data: dst };
  }

  async waitForFrame(timeoutMs = this.timeoutMs): Promise<void> {
    this.assertAlive();
    await withTimeout(this.native._waitForFrame(), timeoutMs, 'waitForFrame');
  }

  async flushFrame(settleMs = DEFAULT_SCREENSHOT_SETTLE_MS): Promise<void> {
    this.assertAlive();
    settleMs = resolveScreenshotSettleMs(settleMs);
    this.native._forceFrame();
    await delay(settleMs);
  }

  screenshot(options: ScreenshotWithMetadataOptions): Promise<ScreenshotResult>;
  screenshot(options?: ScreenshotOptions): Promise<Buffer>;
  screenshot(
    options: ScreenshotOptions<boolean>
  ): Promise<Buffer | ScreenshotResult>;
  async screenshot(
    options: ScreenshotOptions<boolean> = {}
  ): Promise<Buffer | ScreenshotResult> {
    this.assertAlive();
    const settleMs = resolveScreenshotSettleMs(options.settleMs);
    await this.waitForFrame();
    // The page background can arrive while the initial JS is still creating
    // the first Canvas context. Start settling after that work has finished.
    if (this.enableCanvas && settleMs > 0) {
      const ready = this.native._waitForCanvasStartup?.();
      if (ready) await withTimeout(ready, this.timeoutMs, 'Canvas startup');
    }
    if (this.adaptive) {
      await delay(settleMs);
      await this.waitForFrame();
    } else {
      await this.flushFrame(settleMs);
    }
    if (options.withMetadata !== true) {
      const { width, height, data } = this.captureFrame();
      return encodeRgbaPng(width, height, data);
    }
    const { width, height, data, layoutSize } = this.readFrame(true);
    if (!layoutSize) throw new Error('missing frame layout size');
    return {
      data: encodeRgbaPng(width, height, data),
      width,
      height,
      layoutSize,
      devicePixelRatio: this.devicePixelRatio,
    };
  }

  get viewId(): string {
    this.assertAlive();
    return this.native._getViewId();
  }

  destroy(): void {
    if (this.destroyed) {
      return;
    }
    this.destroyed = true;
    this.native._destroy();
  }

  private assertAlive(): void {
    if (this.destroyed) {
      throw new Error('HeadlessLynxView has been destroyed');
    }
  }
}

export default HeadlessLynxView;
