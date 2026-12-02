/**
 * ChildProcess streams and process lifecycle. Native hosts own handles while this layer
 * coordinates exit/close, output limits and callback completion.
 *
 * Native dependencies are supplied by the embedding loader. One factory call
 * constructs the shared builtin instance for one runtime/realm.
 */
import createIpcChannel from './ipc-channel.mjs';

export default function createChildProcessModule(host) {
  const native = host.native;
  const abort = host.abort;
  const Buffer = host.Buffer;
  const tick = host.process.nextTick;
  const { Readable, Writable } = host.stream;
  const { EventEmitter } = host.events;
  const children = new WeakMap();
  const pipes = new WeakMap();
  const token = {};

  function fail(Type, code, message) {
    const e = new Type(message);
    e.code = code;
    throw e;
  }

  function unsupported(name) {
    fail(Error, 'ERR_MITE_UNSUPPORTED_API', `${name} is not implemented`);
  }

  function text(value, name) {
    if (typeof value !== 'string') {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', `${name} must be a string`);
    }
    if (value.includes('\0')) {
      fail(TypeError, 'ERR_INVALID_ARG_VALUE', `${name} must not contain null bytes`);
    }
    return value;
  }

  function systemError(status, syscall) {
    const info = native.error(status);
    const e = new Error(`${syscall} ${info.code}: ${info.message}`);
    e.code = info.code;
    e.errno = status;
    e.syscall = syscall;
    return e;
  }

  function signal(value = 'SIGTERM') {
    if (typeof value === 'string') {
      const name = value.toUpperCase();
      if (Object.hasOwn(host.signals, name)) {
        return host.signals[name];
      }
    } else if (
      typeof value === 'number' &&
      Number.isInteger(value) &&
      value >= 0 &&
      value <= 0x7fffffff
    ) {
      return value;
    }
    fail(TypeError, 'ERR_UNKNOWN_SIGNAL', 'Unknown signal');
  }

  function signalName(value) {
    for (const [name, number] of Object.entries(host.signals)) {
      if (number === value) {
        return name;
      }
    }
    return String(value);
  }

  function pipeDestroy(stream, error, callback) {
    const state = pipes.get(stream);
    state.error = error;
    if (state.closed) {
      callback(error);
      return;
    }
    state.closeCallback = callback;
    native.closePipe(state.child.id, state.index);
  }

  function pipeRef(stream, value) {
    const s = pipes.get(stream);
    if (!s.closed) {
      native.ref(s.child.id, s.index, value);
    }
    return stream;
  }

  class Input extends Writable {
    constructor(child) {
      super({ autoDestroy: true });
      pipes.set(this, { child, index: 0, closed: false, closeCallback: null, error: null });
    }

    _write(chunk, encoding, callback) {
      const s = pipes.get(this);
      const status = native.write(s.child.id, chunk, (status) =>
        callback(status ? systemError(status, 'write') : undefined)
      );
      if (status) {
        callback(systemError(status, 'write'));
      }
    }

    _final(callback) {
      const s = pipes.get(this);
      if (s.child.failed || s.closed) {
        callback();
        return;
      }
      // Node's net.Socket finalizer treats an already disconnected peer as a
      // completed half-close. Its asynchronous shutdown completion also succeeds;
      // write failures are reported separately by _write, never swallowed here.
      const status = native.shutdown(s.child.id, () => callback());
      if (status) {
        const error = systemError(status, 'shutdown');
        callback(error.code === 'ENOTCONN' ? undefined : error);
      }
    }

    _destroy(error, callback) {
      pipeDestroy(this, error, callback);
    }

    ref() {
      return pipeRef(this, true);
    }

    unref() {
      return pipeRef(this, false);
    }
  }
  class Output extends Readable {
    constructor(child, index) {
      super({ autoDestroy: true });
      pipes.set(this, {
        child,
        index,
        closed: false,
        ended: false,
        closeCallback: null,
        error: null
      });
    }

    _read() {
      const s = pipes.get(this);
      if (s.closed || s.ended || s.child.failed) {
        return;
      }
      const status = native.read(s.child.id, s.index, true);
      if (status) {
        this.destroy(systemError(status, 'read'));
      }
    }

    _destroy(error, callback) {
      pipeDestroy(this, error, callback);
    }

    ref() {
      return pipeRef(this, true);
    }

    unref() {
      return pipeRef(this, false);
    }
  }
  /** Coordinate native process and pipe completion; exit and close are distinct notifications. */
  class ChildProcess extends EventEmitter {
    constructor(key) {
      super();
      if (key !== token) {
        unsupported('Direct ChildProcess construction');
      }
      this.pid = undefined;
      this.spawnfile = undefined;
      this.spawnargs = [];
      this.exitCode = null;
      this.signalCode = null;
      this.killed = false;
      this.connected = false;
      this.stdin = null;
      this.stdout = null;
      this.stderr = null;
      this.stdio = [];
    }

    kill(value) {
      const number = signal(value);
      const c = children.get(this);
      const status = native.kill(c.id, number);
      if (!status) {
        this.killed = true;
        return true;
      }
      const e = systemError(status, 'kill');
      if (e.code !== 'ESRCH') {
        this.emit('error', e);
      }
      return false;
    }

    ref() {
      native.ref(children.get(this).id, -1, true);
    }

    unref() {
      native.ref(children.get(this).id, -1, false);
    }

    send(...args) {
      const channel = children.get(this)?.ipc;
      if (!channel) {
        unsupported('ChildProcess IPC without a fork channel');
      }
      return channel.send(...args);
    }

    disconnect() {
      const channel = children.get(this)?.ipc;
      if (!channel) {
        unsupported('ChildProcess IPC without a fork channel');
      }
      return channel.disconnect();
    }

    [Symbol.dispose]() {
      if (!this.killed) {
        this.kill();
      }
    }
  }

  function modes(value, ipc = false) {
    if (value === undefined) {
      value = 'pipe';
    }
    if (typeof value === 'string') {
      if (!['pipe', 'ignore', 'inherit'].includes(value)) {
        unsupported(`stdio ${value}`);
      }
      value = [value, value, value];
    }
    if (!Array.isArray(value)) {
      fail(TypeError, 'ERR_INVALID_ARG_VALUE', 'stdio must be an array or string');
    }
    if (value.length > (ipc ? 4 : 3)) {
      unsupported('Additional stdio descriptors or IPC');
    }
    return Array.from({ length: ipc ? 4 : 3 }, (_, index) => {
      const mode = value[index] ?? 'pipe';
      if (ipc && index === 3 && mode === 'ipc') {
        return -3;
      }
      if (mode === 'pipe') {
        return -1;
      }
      if (mode === 'ignore') {
        return -2;
      }
      if (mode === 'inherit') {
        return index;
      }
      if (typeof mode === 'number' && Number.isInteger(mode) && mode >= 0 && mode <= 0x7fffffff) {
        return mode;
      }
      unsupported('stdio streams, IPC and nonstandard descriptors');
    });
  }

  function options(file, args, opts, ipc = false) {
    text(file, 'file');
    if (!file) {
      fail(TypeError, 'ERR_INVALID_ARG_VALUE', 'file must not be empty');
    }
    if (args !== undefined && !Array.isArray(args)) {
      opts = args;
      args = [];
    }
    args = args ?? [];
    if (opts === undefined || opts === null) {
      opts = {};
    }
    if (typeof opts !== 'object' || Array.isArray(opts)) {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'options must be an object');
    }
    opts = { ...opts };
    for (const key of ['uid', 'gid', 'serialization']) {
      if (opts[key] !== undefined) {
        unsupported(`spawn option ${key}`);
      }
    }
    if (opts.shell) {
      unsupported('Shell execution');
    }
    for (const key of ['detached', 'windowsHide', 'windowsVerbatimArguments']) {
      if (opts[key] !== undefined && typeof opts[key] !== 'boolean') {
        fail(TypeError, 'ERR_INVALID_ARG_TYPE', `${key} must be a boolean`);
      }
    }
    let cwd = opts.cwd ?? '';
    if (cwd instanceof host.URL) {
      cwd = host.fileURLToPath(cwd);
    }
    text(cwd, 'cwd');
    const argv0 = opts.argv0 === undefined ? file : text(opts.argv0, 'argv0');
    const publicArgs = [argv0, ...args];
    const normalized = publicArgs.map((value) =>
      text(typeof value === 'symbol' ? '' : String(value), 'args')
    );
    const env = opts.env ?? host.process.env;
    if (typeof env !== 'object') {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'env must be an object');
    }
    const entries = [];
    const seen = new Set();
    const keys = [];
    for (const key in env) {
      keys.push(key);
    }
    if (host.platform === 'win32') {
      keys.sort();
    }
    for (const key of keys) {
      const name = host.platform === 'win32' ? key.toLowerCase() : key;
      if (seen.has(name)) {
        continue;
      }
      seen.add(name);
      const value = env[key];
      if (value === undefined) {
        continue;
      }
      text(key, 'env key');
      const encoded = text(`${value}`, 'env value');
      entries.push(`${key}=${encoded}`);
    }
    const timeout = opts.timeout ?? 0;
    if (typeof timeout !== 'number' || !Number.isInteger(timeout) || timeout < 0) {
      fail(RangeError, 'ERR_OUT_OF_RANGE', 'Invalid timeout');
    }
    if (timeout > 0x7fffffff) {
      unsupported('Spawn timeouts above the timer limit');
    }
    if (opts.signal !== undefined && !abort.isSignal(opts.signal)) {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'options.signal must be an AbortSignal');
    }
    const killSignal = signal(opts.killSignal);
    return {
      file,
      args: normalized,
      publicArgs,
      env: entries,
      cwd,
      stdio: modes(opts.stdio, ipc),
      detached: !!opts.detached,
      windowsHide: !!opts.windowsHide,
      windowsVerbatimArguments: !!opts.windowsVerbatimArguments,
      timeout,
      killSignal,
      abortSignal: opts.signal
    };
  }

  function spawn(file, args, opts) {
    return spawnImpl(file, args, opts, false);
  }

  function spawnImpl(file, args, opts, ipc) {
    const spec = options(file, args, opts, ipc);
    const child = new ChildProcess(token);
    const c = {
      id: null,
      child,
      processClosed: false,
      settled: false,
      closed: false,
      streams: [],
      timer: null,
      unsubscribeAbort: null,
      ipc: null,
      ipcClosed: !ipc
    };
    children.set(child, c);

    const maybeClose = () => {
      if (
        c.processClosed &&
        c.settled &&
        c.ipcClosed &&
        !c.closed &&
        c.streams.every((stream) => stream === null || stream.closed)
      ) {
        c.closed = true;
        if (c.timer) {
          clearTimeout(c.timer);
        }
        child.emit('close', child.exitCode, child.signalCode);
      }
    };

    const result = native.spawn(spec, (kind, index, value, termination) => {
      if (kind === 'exit') {
        c.settled = true;
        c.unsubscribeAbort?.();
        c.unsubscribeAbort = null;
        if (c.timer) {
          clearTimeout(c.timer);
        }
        child.exitCode = termination ? null : value;
        child.signalCode = termination ? signalName(termination) : null;
        child.emit('exit', child.exitCode, child.signalCode);

        tick(() => {
          for (const stream of [child.stdout, child.stderr]) {
            if (stream && stream.readableFlowing === null) {
              stream.resume();
            }
          }
        });
      } else if (kind === 'processClose') {
        c.processClosed = true;
        maybeClose();
      } else if (index === 3) {
        if (c.ipc) {
          c.ipc.receive(kind, value);
        } else if (kind === 'pipeClose') {
          c.ipcClosed = true;
          maybeClose();
        }
      } else {
        const stream = c.streams[index];
        if (!stream) {
          return;
        }
        const s = pipes.get(stream);
        if (kind === 'data') {
          if (
            !stream.destroyed &&
            !stream.push(Buffer.from(value.buffer, value.byteOffset, value.byteLength))
          ) {
            native.read(c.id, index, false);
          }
        } else if (kind === 'end') {
          s.ended = true;
          stream.push(null);
        } else if (kind === 'pipeError') {
          stream.destroy(systemError(value, 'read'));
        } else if (kind === 'pipeClose') {
          s.closed = true;
          if (s.closeCallback) {
            const callback = s.closeCallback;
            s.closeCallback = null;
            callback(s.error);
          } else if (!stream.destroyed) {
            stream.destroy();
          }
        }
      }
    });
    c.id = result.id;
    child.pid = result.pid;
    child.spawnfile = file;
    child.spawnargs = spec.publicArgs;
    c.failed = !!result.status;
    c.processClosed = !(result.handles & 8);
    // Even failed launches expose a fork channel until its close notification is delivered.
    c.ipcClosed = !ipc;
    c.streams = spec.stdio.map((mode, index) =>
      mode === -1 ? (index === 0 ? new Input(c) : new Output(c, index)) : null
    );
    child.stdio = c.streams;
    [child.stdin, child.stdout, child.stderr] = c.streams;
    for (const stream of c.streams) {
      if (stream) {
        stream.once('close', maybeClose);
      }
    }
    if (ipc) {
      c.ipc = createIpcChannel({
        target: child,
        Buffer,
        tick,
        systemError,
        native: {
          write: (bytes, callback) => native.ipcWrite(c.id, bytes, callback),

          shutdown: (callback) => native.ipcShutdown(c.id, callback),

          close: () => native.closePipe(c.id, 3),

          ref: (value) => native.ref(c.id, 3, value)
        },

        onClosed() {
          c.ipcClosed = true;
          maybeClose();
        }
      });
      if (result.status === 0) {
        const status = native.read(c.id, 3, true);
        if (status) {
          tick(() => c.ipc.receive('pipeError', status));
        }
      } else if (result.handles & 16) {
        native.closePipe(c.id, 3);
      } else {
        // Pipe initialization itself can fail before a native close callback exists.
        tick(() => c.ipc.receive('pipeClose'));
      }
    }
    if (result.status) {
      child.exitCode = result.status;
      c.settled = true;

      tick(() => {
        const e = systemError(result.status, `spawn ${file}`);
        e.path = file;
        e.spawnargs = spec.publicArgs.slice(1);
        child.emit('error', e);
        for (let i = 0; i < 3; i++) {
          if (c.streams[i] && !(result.handles & (1 << i))) {
            pipes.get(c.streams[i]).closed = true;
            c.streams[i].destroy();
          }
        }
        maybeClose();
      });
    } else {
      tick(() => child.emit('spawn'));

      if (spec.abortSignal !== undefined) {
        const cancel = () => {
          c.unsubscribeAbort?.();
          c.unsubscribeAbort = null;
          if (!c.settled && child.kill(spec.killSignal)) {
            const error = new Error('The operation was aborted', {
              cause: abort.reason(spec.abortSignal)
            });
            error.name = 'AbortError';
            error.code = 'ABORT_ERR';
            child.emit('error', error);
          }
        };
        // The private hook calls back immediately for a pre-aborted signal.
        // Defer that case until the caller can attach listeners after spawn().
        let subscribed = false;
        c.unsubscribeAbort = abort.subscribe(spec.abortSignal, () => {
          if (subscribed) {
            cancel();
          } else {
            tick(cancel);
          }
        });
        subscribed = true;
      }

      for (const stream of [child.stdout, child.stderr]) {
        if (stream) {
          stream.read(0);
        }
      }
      if (spec.timeout) {
        c.timer = setTimeout(() => {
          if (!c.settled) {
            child.kill(spec.killSignal);
          }
        }, spec.timeout).unref();
      }
    }
    return child;
  }

  /** Launch another LibJS runtime with one inherited JSON IPC descriptor, never Node/V8. */
  function fork(modulePath, args, value) {
    if (modulePath instanceof host.URL) {
      modulePath = host.fileURLToPath(modulePath);
    }
    text(modulePath, 'modulePath');
    if (!modulePath) {
      fail(TypeError, 'ERR_INVALID_ARG_VALUE', 'modulePath must not be empty');
    }
    if (!Array.isArray(args)) {
      if (args !== undefined && args !== null) {
        value = args;
      }
      args = [];
    }
    if (value === undefined || value === null) {
      value = {};
    }
    if (typeof value !== 'object' || Array.isArray(value)) {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'fork options must be an object');
    }
    const opts = { ...value };
    const supported = new Set([
      'cwd',
      'env',
      'execPath',
      'execArgv',
      'serialization',
      'silent',
      'stdio',
      'detached',
      'windowsHide',
      'windowsVerbatimArguments',
      'timeout',
      'killSignal',
      'signal'
    ]);
    for (const name of Reflect.ownKeys(opts)) {
      if (!supported.has(name)) {
        unsupported('fork option ' + String(name));
      }
    }
    if (opts.execPath !== undefined && opts.execPath !== host.process.execPath) {
      unsupported('Foreign fork execPath');
    }
    const inheritFlags = opts.execArgv === undefined;
    const sourceFlags = inheritFlags ? host.process.execArgv : opts.execArgv;
    if (!Array.isArray(sourceFlags)) {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'fork execArgv must be an array');
    }
    const flags = [];
    // Inherit only supported loader flags. Eval input belongs to the parent.
    for (let i = 0; i < sourceFlags.length; i++) {
      const flag = sourceFlags[i];
      if (!inheritFlags) {
        text(flag, 'execArgv');
      }
      if (
        flag === '--experimental-require-module' ||
        flag === '--no-experimental-require-module' ||
        (typeof flag === 'string' &&
          ((flag.startsWith('--require=') && flag.length > 10) ||
            (flag.startsWith('--import=') && flag.length > 9)))
      ) {
        flags.push(flag);
      } else if (flag === '--require' || flag === '-r' || flag === '--import') {
        const request = sourceFlags[++i];
        if (typeof request !== 'string' || !request || request.startsWith('-')) {
          fail(TypeError, 'ERR_INVALID_ARG_VALUE', 'fork preload flag must name a module');
        }
        flags.push(flag, request);
      } else if (!inheritFlags) {
        unsupported('fork engine flags');
      }
    }
    if (opts.serialization !== undefined && opts.serialization !== 'json') {
      unsupported('fork advanced serialization');
    }
    if (opts.silent !== undefined && typeof opts.silent !== 'boolean') {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'fork silent must be a boolean');
    }
    let stdio = opts.stdio;
    if (stdio === undefined) {
      stdio = opts.silent ? 'pipe' : 'inherit';
    }
    if (typeof stdio === 'string') {
      if (!['pipe', 'ignore', 'inherit'].includes(stdio)) {
        unsupported('fork stdio ' + stdio);
      }
      stdio = [stdio, stdio, stdio, 'ipc'];
    } else if (Array.isArray(stdio)) {
      stdio = stdio.slice();
      if (stdio.length !== 4 || stdio[3] !== 'ipc' || stdio.slice(0, 3).includes('ipc')) {
        unsupported('fork requires exactly one IPC descriptor at fd 3');
      }
    } else {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'fork stdio must be an array or string');
    }
    const selected = opts.env ?? host.process.env;
    if (!selected || typeof selected !== 'object') {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'fork env must be an object');
    }
    const env = Object.create(null);
    for (const key in selected) {
      if ((host.platform === 'win32' ? key.toUpperCase() : key) !== 'MITE_FORK_CHANNEL') {
        env[key] = selected[key];
      }
    }
    env.MITE_FORK_CHANNEL = '3';
    delete opts.execPath;
    delete opts.execArgv;
    delete opts.serialization;
    delete opts.silent;
    return spawnImpl(
      host.process.execPath,
      ['--mite-fork-child', ...flags, modulePath, ...args],
      { ...opts, stdio, env },
      true
    );
  }

  /** Collect bounded output while the native spawn/pipe lifecycle remains authoritative. */
  function execFileImpl(file, args, opts, callback, displayCommand) {
    if (Array.isArray(args)) {
      args = args.slice();
    } else if (args !== null && typeof args === 'object') {
      callback = opts;
      opts = args;
      args = [];
    } else if (typeof args === 'function') {
      callback = args;
      opts = undefined;
      args = [];
    }
    args = args ?? [];
    if (typeof opts === 'function') {
      callback = opts;
      opts = undefined;
    } else if (opts != null && (typeof opts !== 'object' || Array.isArray(opts))) {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'options must be an object');
    }
    if (callback != null && typeof callback !== 'function') {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'callback must be a function');
    }
    const config = { encoding: 'utf8', maxBuffer: 1024 * 1024, timeout: 0, ...opts };
    if (
      config.timeout != null &&
      (typeof config.timeout !== 'number' ||
        !Number.isInteger(config.timeout) ||
        config.timeout < 0)
    ) {
      fail(RangeError, 'ERR_OUT_OF_RANGE', 'Invalid timeout');
    }
    if (config.timeout > 0x7fffffff) {
      unsupported('ExecFile timeouts above the timer limit');
    }
    if (
      config.maxBuffer != null &&
      (typeof config.maxBuffer !== 'number' || !(config.maxBuffer >= 0))
    ) {
      fail(RangeError, 'ERR_OUT_OF_RANGE', 'Invalid maxBuffer');
    }
    if (config.argv0 != null) {
      text(config.argv0, 'argv0');
    }
    const killSignal = config.killSignal ?? 'SIGTERM';
    signal(killSignal);
    const child = spawn(file, args, {
      cwd: config.cwd,
      env: config.env,
      uid: config.uid,
      gid: config.gid,
      signal: config.signal,
      shell: config.shell,
      windowsHide: !!config.windowsHide,
      windowsVerbatimArguments: !!config.windowsVerbatimArguments
    });
    const output = [[], []];
    const streams = [child.stdout, child.stderr];
    const counts = [0, 0];
    let failure = null;
    let settled = false;
    let timer = null;
    let terminated = false;

    function finish(code, termination) {
      if (settled) {
        return;
      }
      settled = true;
      if (timer) {
        clearTimeout(timer);
      }
      if (!callback) {
        return;
      }
      const values = output.map((chunks, index) =>
        streams[index]?.readableEncoding ? chunks.join('') : Buffer.concat(chunks)
      );
      if (!failure && code === 0 && termination === null) {
        callback(null, ...values);
        return;
      }
      const command = displayCommand ?? (args.length ? file + ' ' + args.join(' ') : file);
      if (!failure) {
        failure = new Error(`Command failed: ${command}\n${values[1]}`);
        failure.code = code;
        failure.killed = child.killed || terminated;
        failure.signal = termination;
      }
      failure.cmd = command;
      callback(failure, ...values);
    }

    function stop() {
      for (const stream of streams) {
        stream?.destroy();
      }
      terminated = true;
      try {
        child.kill(killSignal);
      } catch (error) {
        failure = error;
        finish();
      }
    }

    const encoding = Buffer.isEncoding(config.encoding) ? config.encoding : null;
    for (const [index, stream] of streams.entries()) {
      if (stream) {
        if (encoding) {
          stream.setEncoding(encoding);
        }

        stream.on('data', (chunk) => {
          if (failure) {
            return;
          }
          if (config.maxBuffer === Infinity) {
            output[index].push(chunk);
            return;
          }
          const length = stream.readableEncoding
            ? Buffer.byteLength(chunk, stream.readableEncoding)
            : chunk.length;
          const previous = counts[index];
          counts[index] += length;
          if (counts[index] > config.maxBuffer) {
            // Node's decoded mode slices string code units with the
            // remaining byte budget. Preserve that observable boundary.
            output[index].push(chunk.slice(0, config.maxBuffer - previous));
            failure = new RangeError(
              `${index === 0 ? 'stdout' : 'stderr'} maxBuffer length exceeded`
            );
            failure.code = 'ERR_CHILD_PROCESS_STDIO_MAXBUFFER';
            stop();
          } else {
            output[index].push(chunk);
          }
        });
      }
    }

    child.on('error', (error) => {
      failure = error;
      for (const stream of streams) {
        stream?.destroy();
      }
      finish();
    });

    child.on('close', finish);
    if (config.timeout > 0) {
      timer = setTimeout(stop, config.timeout);
    }
    return child;
  }

  function execFile(file, args, opts, callback) {
    return execFileImpl(file, args, opts, callback);
  }

  function shellCommand(command, config) {
    const windows = host.platform === 'win32';
    const shell =
      typeof config.shell === 'string'
        ? config.shell
        : windows
          ? host.process.env.comspec || 'cmd.exe'
          : '/bin/sh';
    // cmd.exe parses the entire quoted command itself. libuv must not add another
    // argv quoting layer; other shells receive an unchanged single -c argument.
    const cmd = windows && /(?:^|[\\/])cmd(?:\.exe)?$/i.test(shell);
    const args = shell === '' ? [] : cmd ? ['/d', '/s', '/c', `"${command}"`] : ['-c', command];
    config.shell = false;
    if (cmd) {
      config.windowsVerbatimArguments = true;
    }
    return { file: shell || command, args };
  }

  /** Execute the original command through a real OS shell. */
  function exec(command, opts, callback) {
    text(command, 'command');
    if (!command) {
      fail(TypeError, 'ERR_INVALID_ARG_VALUE', 'command must not be empty');
    }
    if (typeof opts === 'function') {
      callback = opts;
      opts = undefined;
    }
    if (opts != null && (typeof opts !== 'object' || Array.isArray(opts))) {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'options must be an object');
    }
    const config = { ...opts };
    const { file, args } = shellCommand(command, config);
    return execFileImpl(file, args, config, callback, command);
  }

  function syncOptions(args, opts) {
    if (args != null && !Array.isArray(args)) {
      opts = args;
      args = [];
    }
    if (opts != null && (typeof opts !== 'object' || Array.isArray(opts))) {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'options must be an object');
    }
    return [args ?? [], { ...opts }];
  }

  function spawnSync(file, args, opts) {
    [args, opts] = syncOptions(args, opts);
    text(file, 'file');
    if (!file) {
      fail(TypeError, 'ERR_INVALID_ARG_VALUE', 'file must not be empty');
    }
    if (opts.signal !== undefined) {
      unsupported('Synchronous process AbortSignal');
    }
    if (opts.shell) {
      ({ file, args } = shellCommand([file, ...args.map(String)].join(' '), opts));
    }
    const spec = options(file, args, opts);
    const encoding = opts.encoding || 'buffer';
    if (encoding !== 'buffer' && !Buffer.isEncoding(encoding)) {
      fail(TypeError, 'ERR_UNKNOWN_ENCODING', 'Unknown encoding: ' + encoding);
    }
    const maximum = 64 * 1024 * 1024;
    const maxBuffer = opts.maxBuffer ?? 1024 * 1024;
    if (typeof maxBuffer !== 'number' || !(maxBuffer >= 0)) {
      fail(RangeError, 'ERR_OUT_OF_RANGE', 'Invalid maxBuffer');
    }
    if (!Object.values(host.signals).includes(spec.killSignal)) {
      fail(TypeError, 'ERR_UNKNOWN_SIGNAL', 'Synchronous process requires a terminating signal');
    }
    let input = opts.input;
    if (typeof input === 'string') {
      input = Buffer.from(input, encoding === 'buffer' ? undefined : encoding);
    } else if (ArrayBuffer.isView(input)) {
      if (input.byteLength > maximum) {
        fail(RangeError, 'ERR_OUT_OF_RANGE', 'Process input exceeds the 64 MiB limit');
      }
      input = new Uint8Array(new Uint8Array(input.buffer, input.byteOffset, input.byteLength));
    } else if (input != null) {
      fail(TypeError, 'ERR_INVALID_ARG_TYPE', 'input must be a string or an ArrayBuffer view');
    }
    if (input && input.byteLength > maximum) {
      fail(RangeError, 'ERR_OUT_OF_RANGE', 'Process input exceeds the 64 MiB limit');
    }

    const record = native.spawnSync(
      spec,
      spec.timeout,
      Math.floor(Math.min(maxBuffer || maximum, maximum)),
      spec.killSignal,
      input ?? undefined
    );

    function convert(bytes) {
      if (!bytes) {
        return null;
      }
      const result = Buffer.from(bytes);
      return encoding === 'buffer' ? result : result.toString(encoding);
    }

    const stdout = record.pid ? convert(record.stdout) : undefined;
    const stderr = record.pid ? convert(record.stderr) : undefined;
    const result = {
      status: record.status,
      signal: record.signal ? signalName(record.signal) : null,
      output: record.pid ? [null, stdout, stderr] : null,
      pid: record.pid,
      stdout,
      stderr
    };
    if (record.error) {
      result.error = systemError(record.error, 'spawnSync ' + spec.file);
      result.error.message = `${result.error.syscall} ${result.error.code}`;
      result.error.path = spec.file;
      result.error.spawnargs = spec.args.slice(1);
    }
    return result;
  }

  function checkedSync(file, args, opts, command) {
    const result = spawnSync(file, args, opts);
    if (opts.stdio === undefined && result.stderr?.length) {
      host.process.stderr.write(result.stderr);
    }
    if (result.error || result.status !== 0) {
      const suffix = result.stderr?.length ? '\n' + result.stderr : '';
      const error = result.error ?? new Error('Command failed: ' + command + suffix);
      throw Object.assign(error, result);
    }
    return result.stdout;
  }

  function execFileSync(file, args, opts) {
    [args, opts] = syncOptions(args, opts);
    const command = [file, ...args].join(' ');
    return checkedSync(file, args, opts, command);
  }

  function execSync(command, opts) {
    text(command, 'command');
    if (!command) {
      fail(TypeError, 'ERR_INVALID_ARG_VALUE', 'command must not be empty');
    }
    const [, config] = syncOptions([], opts);
    const { file, args } = shellCommand(command, config);
    return checkedSync(file, args, config, command);
  }

  function attachPromisify(operation) {
    Object.defineProperty(operation, Symbol.for('nodejs.util.promisify.custom'), {
      value: function (...args) {
        let child;
        const promise = new Promise((resolve, reject) => {
          child = operation(...args, (error, stdout, stderr) => {
            if (error) {
              error.stdout = stdout;
              error.stderr = stderr;
              reject(error);
            } else {
              resolve({ stdout, stderr });
            }
          });
        });
        // Expose the actual native child immediately for kill/events during capture.
        promise.child = child;
        return promise;
      }
    });
  }

  attachPromisify(execFile);
  attachPromisify(exec);
  if (host.childIpc) {
    let channel;
    const status = native.childIpcAttach(3, (kind, index, value) => channel.receive(kind, value));
    if (status) {
      throw systemError(status, 'IPC attach');
    }
    channel = createIpcChannel({
      target: host.process,
      Buffer,
      tick,
      systemError,
      childMode: true,
      native: {
        write: (bytes, callback) => native.childIpcWrite(bytes, callback),

        shutdown: (callback) => native.childIpcShutdown(callback),

        close: () => native.childIpcClose(),

        ref: (value) => native.childIpcRef(value)
      }
    });
    const reading = native.childIpcRead(true);
    if (reading) {
      channel.close();
      throw systemError(reading, 'IPC read');
    }
  }
  return { spawn, spawnSync, fork, execFile, execFileSync, exec, execSync, ChildProcess };
}
