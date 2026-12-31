import * as fs from 'fs';
import * as path from 'path';
import { fileURLToPath, pathToFileURL } from 'url';
import {
  HeadlessOpenCardManager,
  WindowedOpenCardManager,
} from './open-card-manager';
import {
  encodeRgbaPng,
  FrameWaitOptions,
  HeadlessLynxView,
} from './headless-lynx-view';
import { LynxEnv, LynxLogLevel } from './lynx-env';
import { WindowedLynxView } from './windowed-lynx-view';

type TemplateKind = 'path' | 'url';
type TemplateInput = {
  templateSource: string;
  templateKind: TemplateKind;
};
type LynxView = HeadlessLynxView | WindowedLynxView;

type CliOptions = {
  mode: 'render' | 'preview';
  initialTemplate?: TemplateInput;
  outputPath: string;
  tracePath?: string;
  timingPath?: string;
  frameWait?: FrameWaitOptions;
  width: number;
  height: number;
  devicePixelRatio: number;
  timeoutMs?: number;
  screenshotDelayMs: number;
  title: string;
  debugRouter: boolean;
  debugRouterSchema?: string;
  allowAnyOpenCardSource: boolean;
  logLevel?: LynxLogLevel;
};

const DEFAULT_WIDTH = 390;
const DEFAULT_HEIGHT = 844;
const DEFAULT_DPR = 2;
const DEFAULT_TIMEOUT_MS = 10000;
const DEFAULT_SCREENSHOT_DELAY_MS = 100;
const URL_SCHEME_PATTERN = /^[A-Za-z][A-Za-z0-9+.-]*:/;

function printUsage(): void {
  console.log(`Usage:
  node-lynx [bundle|bundle-url] [--output <screenshot.png>] [--width 390] [--height 844]
  node-lynx --template <bundle> [--output <screenshot.png>] [--width 390] [--height 844]
  node-lynx --url <bundle-url> [--output <screenshot.png>] [--width 390] [--height 844]
  node-lynx render [bundle|bundle-url] [--output <screenshot.png>] [--width 390] [--height 844]
  node-lynx preview [bundle|bundle-url] [--width 390] [--height 844]

Options:
  -t, --template <path>            Local Lynx bundle path.
  -u, --url <url>                  Remote http(s) Lynx bundle URL.
  -o, --output <path>              PNG output path. Defaults to screenshot.png.
  --trace <path>                   Write a Perfetto trace through the screenshot or preview first frame.
                                   Requires a template input. Works with --no-debug-router.
  -w, --width <number>             View width in CSS px. Defaults to ${DEFAULT_WIDTH}.
  --height <number>                View height in CSS px. Defaults to ${DEFAULT_HEIGHT}.
  --dpr, --device-pixel-ratio <n>  Device pixel ratio. Defaults to ${DEFAULT_DPR}.
  --title <text>                   Preview window title.
  --debug-router-schema <schema>   Connect debug-router with the given schema.
  --no-debug-router                Disable preview debug-router startup. Requires a template input.
  --allow-any-open-card-source     Let DebugRouter OpenCard load local files and loopback or private hosts.
                                   By default OpenCard only loads public http(s) URLs.
  --log-level <level>              Lynx log level: verbose, debug, info, warning, error, fatal, or silent.
  --timeout <ms>                   Override load (default ${DEFAULT_TIMEOUT_MS} ms) and readiness (default 3000 ms) deadlines.
  --screenshot-delay <ms>          First-frame delay or readiness window. Defaults to ${DEFAULT_SCREENSHOT_DELAY_MS} ms.
  --timing <path>                  Save engine timing JSON.
  --timing-flag <name>             Wait for this __lynx_timing_flag instead of Actual FMP.
  --timing-policy <policy>         auto (default), required (default with a flag), or ignore.
  --settle-ms <ms>                 Stable pixels and size. Overrides --screenshot-delay, 0 disables.
  Any of the last three enables readiness. SIGINT/SIGTERM captures the latest frame during the wait.
  Partial frames are saved with diagnostics and exit 1. No frame means no PNG.
  -h, --help                       Show this help message.`);
}

function writeStdoutLine(message: string): Promise<void> {
  fs.writeSync(process.stdout.fd, `${message}\n`);
  return Promise.resolve();
}

function readValue(args: string[], index: number, name: string): string {
  const value = args[index + 1];
  if (!value || value.startsWith('-')) {
    throw new Error(`missing value for ${name}`);
  }
  return value;
}

function readOptionValue(
  args: string[],
  index: number,
  name: string
): { value: string; consumed: boolean } {
  const equalsIndex = name.indexOf('=');
  if (equalsIndex >= 0) {
    const optionName = name.slice(0, equalsIndex);
    const value = name.slice(equalsIndex + 1);
    if (!value || value.startsWith('-')) {
      throw new Error(`missing value for ${optionName}`);
    }
    return { value, consumed: false };
  }
  return { value: readValue(args, index, name), consumed: true };
}

function parsePositiveNumber(value: string, name: string): number {
  const parsed = Number(value);
  if (!Number.isFinite(parsed) || parsed <= 0) {
    throw new Error(`${name} must be a positive number`);
  }
  return parsed;
}

function parseNonNegativeNumber(value: string, name: string): number {
  const parsed = Number(value);
  if (!Number.isFinite(parsed) || parsed < 0) {
    throw new Error(`${name} must be a non-negative number`);
  }
  return parsed;
}

function parseLogLevel(value: string): LynxLogLevel {
  const levels: LynxLogLevel[] = [
    'verbose',
    'debug',
    'info',
    'warning',
    'error',
    'fatal',
    'silent',
  ];
  if (!levels.includes(value as LynxLogLevel)) {
    throw new Error(`logLevel must be one of: ${levels.join(', ')}`);
  }
  return value as LynxLogLevel;
}

function isHttpUrl(value: string): boolean {
  return value.startsWith('http://') || value.startsWith('https://');
}

function parseArgs(argv: string[]): CliOptions | undefined {
  const args = [...argv];
  if (args.includes('-h') || args.includes('--help')) {
    printUsage();
    return undefined;
  }

  let mode: 'render' | 'preview' = 'render';
  if (args[0] === 'render' || args[0] === 'preview') {
    mode = args[0];
    args.shift();
  }

  let initialTemplate: TemplateInput | undefined;
  let outputPath = 'screenshot.png';
  let tracePath: string | undefined;
  let timingPath: string | undefined;
  let frameWait: FrameWaitOptions | undefined;
  let width = DEFAULT_WIDTH;
  let height = DEFAULT_HEIGHT;
  let devicePixelRatio = DEFAULT_DPR;
  let timeoutMs: number | undefined;
  let screenshotDelayMs = DEFAULT_SCREENSHOT_DELAY_MS;
  let title = 'Node Lynx Preview';
  let debugRouter = true;
  let debugRouterSchema: string | undefined;
  let allowAnyOpenCardSource = false;
  let logLevel: LynxLogLevel | undefined;

  const setTemplate = (value: string, kind: TemplateKind): void => {
    if (initialTemplate) {
      throw new Error('template input was provided more than once');
    }
    initialTemplate = { templateSource: value, templateKind: kind };
  };

  for (let index = 0; index < args.length; index++) {
    const arg = args[index];
    if (arg === '-t' || arg === '--template' || arg.startsWith('--template=')) {
      const result = readOptionValue(args, index, arg);
      setTemplate(result.value, isHttpUrl(result.value) ? 'url' : 'path');
      if (result.consumed) {
        index++;
      }
    } else if (arg === '-u' || arg === '--url' || arg.startsWith('--url=')) {
      const result = readOptionValue(args, index, arg);
      if (!isHttpUrl(result.value)) {
        throw new Error('--url must be an http(s) URL');
      }
      setTemplate(result.value, 'url');
      if (result.consumed) {
        index++;
      }
    } else if (
      arg === '-o' ||
      arg === '--output' ||
      arg.startsWith('--output=')
    ) {
      const result = readOptionValue(args, index, arg);
      outputPath = result.value;
      if (result.consumed) {
        index++;
      }
    } else if (
      arg === '-w' ||
      arg === '--width' ||
      arg.startsWith('--width=')
    ) {
      const result = readOptionValue(args, index, arg);
      width = parsePositiveNumber(result.value, 'width');
      if (result.consumed) {
        index++;
      }
    } else if (/^--(timing(-policy|-flag)?|settle-ms)(=|$)/.test(arg)) {
      const { value, consumed } = readOptionValue(args, index, arg);
      if (consumed) index++;
      if (arg === '--timing' || arg.startsWith('--timing=')) {
        timingPath = path.resolve(value);
        continue;
      }
      frameWait ??= {};
      if (arg.startsWith('--settle-ms')) {
        frameWait.settleMs = parseNonNegativeNumber(value, 'settle-ms');
      } else if (arg.startsWith('--timing-flag')) {
        if (!value.trim()) throw new Error('--timing-flag must be non-empty');
        frameWait.timingFlag = value;
      } else {
        if (!['auto', 'required', 'ignore'].includes(value))
          throw new Error('Invalid --timing-policy');
        frameWait.timingPolicy = value as FrameWaitOptions['timingPolicy'];
      }
    } else if (arg === '--trace' || arg.startsWith('--trace=')) {
      const result = readOptionValue(args, index, arg);
      tracePath = path.resolve(result.value);
      if (result.consumed) {
        index++;
      }
    } else if (arg === '--height' || arg.startsWith('--height=')) {
      const result = readOptionValue(args, index, arg);
      height = parsePositiveNumber(result.value, 'height');
      if (result.consumed) {
        index++;
      }
    } else if (
      arg === '--dpr' ||
      arg === '--device-pixel-ratio' ||
      arg.startsWith('--dpr=') ||
      arg.startsWith('--device-pixel-ratio=')
    ) {
      const result = readOptionValue(args, index, arg);
      devicePixelRatio = parsePositiveNumber(result.value, 'devicePixelRatio');
      if (result.consumed) {
        index++;
      }
    } else if (arg === '--title' || arg.startsWith('--title=')) {
      const result = readOptionValue(args, index, arg);
      title = result.value;
      if (result.consumed) {
        index++;
      }
    } else if (
      arg === '--debug-router-schema' ||
      arg.startsWith('--debug-router-schema=')
    ) {
      const result = readOptionValue(args, index, arg);
      debugRouterSchema = result.value;
      if (result.consumed) {
        index++;
      }
    } else if (arg === '--no-debug-router') {
      debugRouter = false;
    } else if (arg === '--allow-any-open-card-source') {
      allowAnyOpenCardSource = true;
    } else if (arg === '--log-level' || arg.startsWith('--log-level=')) {
      const result = readOptionValue(args, index, arg);
      logLevel = parseLogLevel(result.value);
      if (result.consumed) {
        index++;
      }
    } else if (arg === '--timeout' || arg.startsWith('--timeout=')) {
      const result = readOptionValue(args, index, arg);
      timeoutMs = parsePositiveNumber(result.value, 'timeoutMs');
      if (result.consumed) {
        index++;
      }
    } else if (
      arg === '--screenshot-delay' ||
      arg.startsWith('--screenshot-delay=')
    ) {
      const result = readOptionValue(args, index, arg);
      screenshotDelayMs = parseNonNegativeNumber(
        result.value,
        'screenshotDelayMs'
      );
      if (result.consumed) {
        index++;
      }
    } else if (arg.startsWith('-')) {
      throw new Error(`unknown option: ${arg}`);
    } else if (!initialTemplate) {
      setTemplate(arg, isHttpUrl(arg) ? 'url' : 'path');
    } else {
      throw new Error(`unexpected argument: ${arg}`);
    }
  }

  if (frameWait || timingPath) {
    if (mode !== 'render' || !initialTemplate)
      throw new Error('Frame options require render with a bundle');
    const paths = [path.resolve(outputPath), tracePath];
    if (initialTemplate.templateKind === 'path')
      paths.push(path.resolve(initialTemplate.templateSource));
    if (timingPath && paths.includes(timingPath))
      throw new Error('--timing must differ from the bundle, PNG and trace');
  }
  if (tracePath) {
    if (!initialTemplate) {
      throw new Error('--trace requires a Lynx bundle path or URL');
    }
    if (
      (mode === 'render' && tracePath === path.resolve(outputPath)) ||
      (initialTemplate.templateKind === 'path' &&
        tracePath === path.resolve(initialTemplate.templateSource))
    ) {
      throw new Error(
        '--trace must use a different path from the bundle and PNG'
      );
    }
  }
  if (!initialTemplate && !debugRouter) {
    throw new Error('missing Lynx bundle path or URL');
  }

  return {
    mode,
    initialTemplate,
    outputPath,
    tracePath,
    frameWait,
    timingPath,
    width,
    height,
    devicePixelRatio,
    timeoutMs,
    screenshotDelayMs,
    title,
    debugRouter,
    debugRouterSchema,
    allowAnyOpenCardSource,
    logLevel,
  };
}

function initDebugRouter(options: CliOptions): void {
  const schema = options.debugRouterSchema;
  if (schema) {
    const connected = LynxEnv.connectDevtools(schema);
    if (!connected) {
      throw new Error(`failed to connect debug-router schema: ${schema}`);
    }
  }
  console.log(
    'Node Lynx debug-router initialized. It listens on port 8901, which may be reachable from other hosts.'
  );
  if (options.allowAnyOpenCardSource) {
    console.warn(
      'Node Lynx debug-router OpenCard accepts any source, including local files and loopback or private hosts.'
    );
  }
}

function waitForExitSignal(extraExitSignal?: Promise<void>): Promise<void> {
  return new Promise((resolve) => {
    const keepAlive = setInterval(() => undefined, 1000);
    let settled = false;
    const cleanup = (): void => {
      clearInterval(keepAlive);
      process.off('SIGINT', onSignal);
      process.off('SIGTERM', onSignal);
    };
    const finish = (message?: string): void => {
      if (settled) {
        return;
      }
      settled = true;
      cleanup();
      if (message) {
        console.log(message);
      }
      resolve();
    };
    const onSignal = (signal: NodeJS.Signals): void => {
      finish(`Node Lynx received ${signal}; exiting.`);
    };
    process.once('SIGINT', onSignal);
    process.once('SIGTERM', onSignal);
    if (extraExitSignal) {
      extraExitSignal.then(
        () => finish('Node Lynx debug-router close requested; exiting.'),
        (error: unknown) =>
          finish(`Node Lynx debug-router close failed: ${formatError(error)}`)
      );
    }
  });
}

function formatError(error: unknown): string {
  return error instanceof Error ? error.message : String(error);
}

function normalizeDebugRouterTemplateInput(
  input: string
): TemplateInput | undefined {
  const source = input.trim();
  if (!source) {
    return undefined;
  }
  if (isHttpUrl(source)) {
    return { templateKind: 'url', templateSource: source };
  }
  if (source.startsWith('file://')) {
    try {
      return { templateKind: 'path', templateSource: fileURLToPath(source) };
    } catch {
      return undefined;
    }
  }
  if (URL_SCHEME_PATTERN.test(source)) {
    return undefined;
  }
  return { templateKind: 'path', templateSource: source };
}

async function loadTemplateSourceIntoView(
  view: LynxView,
  kind: TemplateKind,
  source: string
): Promise<void> {
  if (kind === 'url') {
    await view.loadTemplateFromUrl(source);
    return;
  }
  const templatePath = path.resolve(source);
  const template = await fs.promises.readFile(templatePath);
  await view.loadTemplate(template, {
    url: pathToFileURL(templatePath).toString(),
  });
}

async function loadTemplateIntoView(
  view: LynxView,
  options: CliOptions
): Promise<void> {
  if (!options.initialTemplate) {
    throw new Error('missing Lynx bundle path or URL');
  }
  await loadTemplateSourceIntoView(
    view,
    options.initialTemplate.templateKind,
    options.initialTemplate.templateSource
  );
}

function registerDebugRouterWindowedOpenCardHandlers(
  options: CliOptions,
  closeView: () => void
): () => void {
  const openCards = new WindowedOpenCardManager({
    view: {
      width: options.width,
      height: options.height,
      devicePixelRatio: options.devicePixelRatio,
      timeoutMs: options.timeoutMs,
      title: options.title,
    },
    onCardLoaded(card) {
      console.log(`Node Lynx debug-router opened windowed card: ${card.url}`);
    },
    onCardError(error, card) {
      console.error(
        `Node Lynx debug-router windowed OpenCard failed: ${
          card.url
        }: ${formatError(error)}`
      );
    },
  });
  const clearOpenCardCallback = installDebugRouterOpenCardCallback(
    openCards,
    options
  );
  LynxEnv.setClosePageCallback(() => {
    try {
      openCards.closeAll();
      closeView();
    } catch (error: unknown) {
      console.error(
        `Node Lynx debug-router closePage failed: ${formatError(error)}`
      );
    }
  });
  return () => {
    openCards.dispose();
    clearOpenCardCallback();
    LynxEnv.clearClosePageCallback();
  };
}

function toOpenCardLoadUrl(input: TemplateInput): string {
  if (input.templateKind === 'url') {
    return input.templateSource;
  }
  return pathToFileURL(path.resolve(input.templateSource)).toString();
}

function installDebugRouterOpenCardCallback(
  openCards: HeadlessOpenCardManager | WindowedOpenCardManager,
  options: CliOptions
): () => void {
  if (!options.allowAnyOpenCardSource) {
    // install() only opens public http(s) URLs; dispose() uninstalls it.
    openCards.install();
    return () => undefined;
  }
  LynxEnv.setOpenCardCallback((url) => {
    const input = normalizeDebugRouterTemplateInput(url);
    if (!input) {
      console.warn(
        `Node Lynx debug-router OpenCard ignored unsupported URL: ${url}`
      );
      return;
    }
    void openCards.open(toOpenCardLoadUrl(input)).catch(() => undefined);
  });
  return () => LynxEnv.clearOpenCardCallback();
}

function registerDebugRouterHeadlessOpenCardHandlers(
  options: CliOptions,
  closeView: () => void
): () => void {
  const openCards = new HeadlessOpenCardManager({
    view: {
      width: options.width,
      height: options.height,
      devicePixelRatio: options.devicePixelRatio,
      timeoutMs: options.timeoutMs,
    },
    onCardLoaded(card) {
      console.log(`Node Lynx debug-router opened card: ${card.url}`);
    },
    onCardError(error, card) {
      console.error(
        `Node Lynx debug-router OpenCard failed: ${card.url}: ${formatError(
          error
        )}`
      );
    },
  });
  const clearOpenCardCallback = installDebugRouterOpenCardCallback(
    openCards,
    options
  );
  LynxEnv.setClosePageCallback(() => {
    try {
      openCards.closeAll();
      closeView();
    } catch (error: unknown) {
      console.error(
        `Node Lynx debug-router closePage failed: ${formatError(error)}`
      );
    }
  });
  return () => {
    openCards.dispose();
    clearOpenCardCallback();
    LynxEnv.clearClosePageCallback();
  };
}

function createDebugRouterCloseHandle(): {
  close: () => void;
  promise: Promise<void>;
} {
  let close: (() => void) | undefined;
  const promise = new Promise<void>((resolve) => {
    close = resolve;
  });
  return {
    close: () => close?.(),
    promise,
  };
}

export async function runNodeLynxCli(): Promise<void> {
  const options = parseArgs(process.argv.slice(2));
  if (!options) {
    return;
  }

  if (options.logLevel) {
    LynxEnv.setLogLevel(options.logLevel);
  }

  const filePath = options.tracePath;
  if (options.debugRouter || filePath) {
    LynxEnv.init({
      enableDevtool: options.debugRouter,
      enableTrace: !!filePath,
    });
  }
  if (options.debugRouter) {
    initDebugRouter(options);
  }
  if (!filePath) {
    return runCommand(options);
  }

  await fs.promises.mkdir(path.dirname(filePath), { recursive: true });
  await LynxEnv.startTrace({ filePath });
  let recording = true;
  const stopTrace = async () => {
    if (recording) {
      recording = false;
      await LynxEnv.stopTrace();
    }
  };
  try {
    await runCommand(options, stopTrace);
  } finally {
    // Flush even if view creation, template loading or capture fails.
    await stopTrace();
  }
}

async function runCommand(
  options: CliOptions,
  stopTrace?: () => Promise<void>
): Promise<void> {
  if (options.mode === 'preview') {
    let cleanupDebugRouter = (): void => undefined;
    if (!options.initialTemplate) {
      const debugRouterClose = createDebugRouterCloseHandle();
      try {
        cleanupDebugRouter = registerDebugRouterWindowedOpenCardHandlers(
          options,
          debugRouterClose.close
        );
        await writeStdoutLine(
          'Node Lynx preview is waiting for DebugRouter OpenCard.'
        );
        await waitForExitSignal(debugRouterClose.promise);
      } finally {
        cleanupDebugRouter();
      }
      return;
    }

    const view = new WindowedLynxView({
      width: options.width,
      height: options.height,
      devicePixelRatio: options.devicePixelRatio,
      timeoutMs: options.timeoutMs,
      title: options.title,
    });
    try {
      if (options.debugRouter) {
        cleanupDebugRouter = registerDebugRouterWindowedOpenCardHandlers(
          options,
          () => view.close()
        );
      }
      await loadTemplateIntoView(view, options);
      await view.waitForFrame();
      await stopTrace?.();
      console.log('Node Lynx preview window opened. Close the window to exit.');
      await view.waitUntilClosed();
    } finally {
      cleanupDebugRouter();
      view.destroy();
    }
    return;
  }

  let cleanupDebugRouter = (): void => undefined;
  let debugRouterClose:
    | ReturnType<typeof createDebugRouterCloseHandle>
    | undefined;
  if (options.debugRouter) {
    debugRouterClose = createDebugRouterCloseHandle();
    cleanupDebugRouter = registerDebugRouterHeadlessOpenCardHandlers(
      options,
      debugRouterClose.close
    );
  }

  if (!options.initialTemplate) {
    try {
      await writeStdoutLine(
        'Headless Lynx is waiting for DebugRouter OpenCard.'
      );
      await waitForExitSignal(debugRouterClose?.promise);
    } finally {
      cleanupDebugRouter();
    }
    return;
  }

  const outputPath = path.resolve(options.outputPath);
  const view = new HeadlessLynxView({
    width: options.width,
    height: options.height,
    devicePixelRatio: options.devicePixelRatio,
    timeoutMs: options.timeoutMs,
  });
  try {
    await loadTemplateIntoView(view, options);
    const { frameWait, timingPath, screenshotDelayMs: settleMs } = options;
    let png: Buffer;
    let incomplete: string | undefined;
    if (frameWait) {
      const controller = new AbortController();
      const { signal } = controller;
      const abort = () => controller.abort();
      process.once('SIGINT', abort);
      process.once('SIGTERM', abort);
      try {
        const wait = { settleMs, ...frameWait, signal };
        const { frame, ...status } = await view.waitForFrame(wait);
        png = encodeRgbaPng(frame.width, frame.height, frame.data);
        if (status.ready) console.log(JSON.stringify(status));
        else incomplete = JSON.stringify(status);
      } finally {
        process.off('SIGINT', abort);
        process.off('SIGTERM', abort);
      }
    } else {
      png = await view.screenshot({ settleMs });
    }
    if (timingPath) {
      const timing = JSON.stringify(view.getAllTimingInfo(), null, 2);
      await fs.promises.mkdir(path.dirname(timingPath), { recursive: true });
      await fs.promises.writeFile(timingPath, timing);
    }
    await stopTrace?.();
    await fs.promises.mkdir(path.dirname(outputPath), { recursive: true });
    await fs.promises.writeFile(outputPath, png);
    console.log(`Headless Lynx screenshot written to: ${outputPath}`);
    if (incomplete) throw new Error(incomplete);
    if (options.debugRouter) {
      console.log('Headless Lynx is waiting for SIGINT or SIGTERM to exit.');
      await waitForExitSignal(debugRouterClose?.promise);
    }
  } finally {
    cleanupDebugRouter();
    view.destroy();
  }
}
