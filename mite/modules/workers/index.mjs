/** Native threads own independent LibJS VMs; this facade owns realm-local events and snapshots. */
import createClone from './clone.mjs';
import createMessagePorts from './message-port.mjs';

export default function createWorkers(host) {
  const { native, events, types, path, fileURLToPath, URL, process, clonePolicy } = host;
  const { EventEmitter } = events;
  const tick = process.nextTick.bind(process);
  const { transfers } = clonePolicy;
  const clone = createClone(types, clonePolicy.isMarkedUncloneable);
  const startupFrame = native.isMainThread ? undefined : native.takeStartupData();
  const [initialWorkerData, inheritedEnvironment] =
    startupFrame === undefined ? [] : clone.decode(startupFrame);
  const environmentData = new Map(inheritedEnvironment);
  const workers = new WeakMap();

  function getEnvironmentData(key) {
    return environmentData.get(key);
  }

  function setEnvironmentData(key, value) {
    if (value === undefined) {
      environmentData.delete(key);
    } else {
      environmentData.set(key, value);
    }
  }

  function unsupported(name) {
    throw Object.assign(new Error(`${name} is not implemented`), {
      code: 'ERR_MITE_UNSUPPORTED_API'
    });
  }

  function invalid(message) {
    throw Object.assign(new TypeError(message), { code: 'ERR_INVALID_ARG_TYPE' });
  }

  function status(result) {
    if (result !== 0) {
      throw Object.assign(new Error('Worker channel cannot admit this message'), {
        code: result === native.queueFull ? 'ERR_WORKER_MESSAGING_FAILED' : 'ERR_WORKER_NOT_RUNNING'
      });
    }
  }

  function workerState(value) {
    const state = workers.get(value);
    if (!state) {
      invalid('Invalid Worker receiver');
    }
    return state;
  }

  const { MessagePort, MessageChannel, receiveMessageOnPort, parentPort } = createMessagePorts({
    native,
    EventEmitter,
    tick,
    immediate: host.immediate,
    clone,
    clonePolicy,
    transfers,
    status
  });

  class Worker extends EventEmitter {
    constructor(filename, options = {}) {
      super();
      if (typeof filename !== 'string') {
        if (filename instanceof URL) {
          filename = fileURLToPath(filename);
        } else {
          invalid('Worker filename must be a path or file URL');
        }
      }
      if (
        !filename ||
        filename.includes('\0') ||
        /[\uD800-\uDFFF]/u.test(filename.replace(/[\uD800-\uDBFF][\uDC00-\uDFFF]/gu, ''))
      ) {
        invalid('Worker filename must be valid Unicode without NUL');
      }
      if (!options || typeof options !== 'object' || Array.isArray(options)) {
        invalid('Worker options must be an object');
      }
      let name = '';
      let execArgv;
      for (const key of Object.keys(options)) {
        if (key === 'workerData' || key === 'transferList') {
          continue;
        }
        const value = options[key];
        if (key === 'name') {
          if (typeof value !== 'string') {
            invalid('Worker name must be a string');
          }
          if (value.includes('\0') || value.length > 256) {
            invalid('Invalid Worker name');
          }
          name = value;
        } else if (key === 'execArgv' && Array.isArray(value)) {
          execArgv = [...value];
          for (let i = 0; i < execArgv.length; i++) {
            const flag = execArgv[i];
            if (
              flag === '--experimental-require-module' ||
              flag === '--no-experimental-require-module'
            ) {
              continue;
            }
            if (
              typeof flag === 'string' &&
              ((flag.startsWith('--require=') && flag.length > 10) ||
                (flag.startsWith('--import=') && flag.length > 9))
            ) {
              continue;
            }
            if (flag === '--require' || flag === '-r' || flag === '--import') {
              const request = execArgv[++i];
              if (typeof request === 'string' && request && !request.startsWith('-')) {
                continue;
              }
            }
            unsupported('Worker option execArgv');
          }
        } else {
          unsupported(`Worker option ${key}`);
        }
      }
      if (!path.isAbsolute(filename) && !filename.startsWith('./') && !filename.startsWith('../')) {
        throw Object.assign(
          new TypeError('Worker filename must be absolute or start with ./ or ../'),
          { code: 'ERR_WORKER_PATH' }
        );
      }
      const buffers = transfers.prepare(options.transferList);
      const data = options.workerData;
      const startup =
        data === undefined && environmentData.size === 0
          ? undefined
          : clone.encode([data, [...environmentData]], buffers);
      const state = {
        id: 0,
        exited: false,
        code: undefined,
        resolve: null,
        termination: null,
        name
      };
      workers.set(this, state);

      const handleEvent = (kind, value) => {
        if (state.exited) {
          return;
        }
        if (kind === 'message') {
          this.emit('message', clone.decode(value));
        } else if (kind === 'error') {
          const error = new Error(value.message);
          if (typeof value.name === 'string') {
            error.name = value.name;
          }
          if (typeof value.code === 'string') {
            error.code = value.code;
          }
          if (typeof value.stack === 'string') {
            error.stack = value.stack;
          }
          this.emit('error', error);
        } else if (kind === 'online') {
          this.emit('online');
        } else if (kind === 'exit') {
          state.exited = true;
          state.code = value;
          if (state.resolve) {
            state.resolve(value);
          }
          this.emit('exit', value);
        }
      };

      const entry = path.resolve(filename);
      transfers.validate(buffers);
      state.id = native.create(entry, name, handleEvent, startup, execArgv);
      transfers.finish(buffers);
    }

    postMessage(value, transferList) {
      const state = workerState(this);
      if (state.exited) {
        return;
      }
      const buffers = transfers.prepare(transferList);
      const wire = clone.encode(value, buffers);
      transfers.validate(buffers);
      status(native.post(state.id, wire));
      transfers.finish(buffers);
    }

    ref() {
      const state = workerState(this);
      if (!state.exited) {
        native.ref(state.id, true);
      }
      return this;
    }

    unref() {
      const state = workerState(this);
      if (!state.exited) {
        native.ref(state.id, false);
      }
      return this;
    }

    terminate() {
      const state = workerState(this);
      if (state.exited) {
        return Promise.resolve(state.code);
      }
      // Node keeps termination observable even after explicit unref. Repeat
      // calls re-reference too, while retaining our existing completion promise.
      native.ref(state.id, true);
      if (!state.termination) {
        state.termination = new Promise((resolve) => {
          state.resolve = resolve;
        });
        native.terminate(state.id);
      }
      return state.termination;
    }

    get threadId() {
      const state = workerState(this);
      return state.exited ? -1 : state.id;
    }

    get threadName() {
      const state = workerState(this);
      return state.exited ? null : state.name;
    }
  }
  for (const name of ['stdin', 'stdout', 'stderr', 'performance', 'resourceLimits']) {
    Object.defineProperty(Worker.prototype, name, {
      get() {
        workerState(this);
        return unsupported(`Worker.${name}`);
      }
    });
  }
  return {
    Worker,
    MessagePort,
    MessageChannel,
    receiveMessageOnPort,
    markAsUncloneable: clonePolicy.markAsUncloneable,
    markAsUntransferable: transfers.markAsUntransferable,
    isMarkedAsUntransferable: transfers.isMarkedAsUntransferable,
    isMainThread: native.isMainThread,
    isInternalThread: false,
    parentPort,
    workerData: native.isMainThread ? null : initialWorkerData,
    getEnvironmentData,
    setEnvironmentData,
    threadId: native.threadId,
    threadName: native.isMainThread ? 'main' : native.name
  };
}
