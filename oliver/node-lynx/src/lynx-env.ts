import { release } from 'os';
import { resolve } from 'path';
import { loadNodeLynxNativeBinding } from './headless-lynx-view';

// eslint-disable-next-line @typescript-eslint/no-require-imports
const packageJson = require('../package.json');

export type OpenCardCallback = (url: string) => void;
export type ClosePageCallback = () => void;
export type LynxLogLevel =
  | 'verbose'
  | 'debug'
  | 'info'
  | 'warning'
  | 'error'
  | 'fatal'
  | 'silent';

const LOG_LEVEL_VALUES: Record<LynxLogLevel, number> = {
  verbose: 0,
  debug: 1,
  info: 2,
  warning: 3,
  error: 4,
  fatal: 5,
  silent: 6,
};

export interface LynxEnvOptions {
  /** Opt into DevTools before creating the first view. Defaults to false. */
  enableDevtool?: boolean;
  /** Allow startTrace to record a process-wide trace. Defaults to false. */
  enableTrace?: boolean;
}

export interface LynxTraceOptions {
  /** Output file in an existing directory. Existing contents are replaced. */
  filePath: string;
}

export class LynxEnv {
  private static traceEnabled = false;

  static init({
    enableDevtool = false,
    enableTrace = false,
  }: LynxEnvOptions = {}): void {
    if (
      typeof enableDevtool !== 'boolean' ||
      typeof enableTrace !== 'boolean'
    ) {
      throw new TypeError('enableDevtool and enableTrace must be booleans');
    }
    const lynx = loadNodeLynxNativeBinding();
    if (!enableDevtool) {
      lynx.initGlobalEnv(false);
      LynxEnv.traceEnabled = enableTrace;
      return;
    }
    // Set default clientInfo for debug router
    const defaultKeys = [
      'App',
      'deviceModel',
      'osType',
      'osVersion',
      'sdkVersion',
    ];
    const defaultValues = [
      'node-lynx',
      `nodejs-${process.version}`,
      process.platform,
      release(),
      packageJson.version ?? '0.0.0',
    ];
    lynx.initGlobalEnv(true, defaultKeys, defaultValues);
    LynxEnv.traceEnabled = enableTrace;
    lynx.LynxEnv.setDevtoolSwitch('enable_devtool', true);
    lynx.LynxEnv.setDevtoolSwitch('enable_quickjs_debug', true);
  }

  /** Start a process-wide Perfetto recording without connecting DevTools. */
  static async startTrace({ filePath }: LynxTraceOptions): Promise<void> {
    if (!LynxEnv.traceEnabled) {
      throw new Error(
        'Call LynxEnv.init({ enableTrace: true }) before recording'
      );
    }
    if (
      typeof filePath !== 'string' ||
      !filePath.trim() ||
      filePath.includes('\0')
    ) {
      throw new TypeError(
        'filePath must be a non-empty path without null bytes'
      );
    }
    await loadNodeLynxNativeBinding().LynxEnv.startTrace(resolve(filePath));
  }

  /** Resolve once the recording is stopped and the file is closed. */
  static async stopTrace(): Promise<void> {
    await loadNodeLynxNativeBinding().LynxEnv.stopTrace();
  }

  static setAppInfo(
    optionKeys: Array<string>,
    optionValues: Array<string>
  ): void {
    loadNodeLynxNativeBinding().LynxEnv.setAppInfo(optionKeys, optionValues);
  }

  static setLogLevel(level: LynxLogLevel): void {
    if (!Object.prototype.hasOwnProperty.call(LOG_LEVEL_VALUES, level)) {
      throw new Error(`unsupported Lynx log level: ${String(level)}`);
    }
    loadNodeLynxNativeBinding().LynxEnv.setLogLevel(LOG_LEVEL_VALUES[level]);
  }

  static connectDevtools(schema: string): boolean {
    return loadNodeLynxNativeBinding().LynxEnv.connectDevtools(schema);
  }

  static setOpenCardCallback(callback?: OpenCardCallback | null): void {
    loadNodeLynxNativeBinding().LynxEnv.setOpenCardCallback(callback);
  }

  static clearOpenCardCallback(): void {
    loadNodeLynxNativeBinding().LynxEnv.setOpenCardCallback(null);
  }

  static setClosePageCallback(callback?: ClosePageCallback | null): void {
    loadNodeLynxNativeBinding().LynxEnv.setClosePageCallback(callback);
  }

  static clearClosePageCallback(): void {
    loadNodeLynxNativeBinding().LynxEnv.setClosePageCallback(null);
  }
}
