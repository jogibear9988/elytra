/** Adapt the native FSWatcher lifecycle to the fs.promises async iterator. */
export default function createPromiseWatcher(host, openWatcher, path) {
  const { abort, Buffer, process } = host;

  const error = (code, message, Type = TypeError) => Object.assign(new Type(message), { code });

  return async function* watch(filename, options = {}) {
    const name = path(filename);
    if (!options || typeof options !== 'object' || Array.isArray(options)) {
      throw error('ERR_INVALID_ARG_TYPE', 'Filesystem watch options must be an object');
    }
    const {
      persistent = true,
      recursive = false,
      encoding = 'utf8',
      maxQueue = 2048,
      overflow = 'ignore',
      signal,
      ignore
    } = options;
    if (typeof persistent !== 'boolean' || typeof recursive !== 'boolean') {
      throw error('ERR_INVALID_ARG_TYPE', 'Filesystem watch flags must be booleans');
    }
    if (typeof maxQueue !== 'number') {
      throw error('ERR_INVALID_ARG_TYPE', 'maxQueue must be a number');
    }
    if (!Number.isSafeInteger(maxQueue)) {
      throw error('ERR_OUT_OF_RANGE', 'maxQueue must be a safe integer', RangeError);
    }
    if (overflow !== 'ignore' && overflow !== 'error') {
      throw error('ERR_INVALID_ARG_VALUE', 'Filesystem watch overflow must be ignore or error');
    }
    if (signal !== undefined && !abort.isSignal(signal)) {
      throw error('ERR_INVALID_ARG_TYPE', 'Filesystem watch signal must be an AbortSignal');
    }
    if (encoding && !Buffer.isEncoding(encoding)) {
      throw error('ERR_INVALID_ARG_VALUE', 'Invalid filesystem watch encoding');
    }

    const queue = [];
    let watcher;
    let pending;
    let failure;
    let unsubscribe;

    const wake = () => {
      const notify = pending;
      pending = undefined;
      notify?.();
    };

    const stop = (cause) => {
      if (!failure) {
        failure = cause;
        unsubscribe?.();
        unsubscribe = undefined;
        watcher?.close();
        wake();
      }
    };

    unsubscribe =
      signal === undefined
        ? undefined
        : abort.subscribe(signal, () => {
            const reason = new Error('The operation was aborted', { cause: abort.reason(signal) });
            reason.name = 'AbortError';
            reason.code = 'ABORT_ERR';
            stop(reason);
          });

    try {
      if (failure) {
        throw failure;
      }
      watcher = openWatcher(
        name,
        { persistent, recursive, encoding, ignore },
        (eventType, filename) => {
          if (queue.length < maxQueue) {
            queue.push({ __proto__: null, eventType, filename });
            wake();
          } else if (overflow === 'error') {
            queue.length = 0;
            stop(error('ERR_FS_WATCH_QUEUE_OVERFLOW', 'fs.watch maxQueue exceeded', Error));
          } else {
            process.emitWarning('fs.watch maxQueue exceeded');
          }
        }
      );
      watcher.on('error', stop);

      for (;;) {
        if (queue.length > 0) {
          yield queue.shift();
        } else if (failure) {
          throw failure;
        } else {
          await new Promise((resolve) => {
            pending = resolve;
          });
        }
      }
    } finally {
      unsubscribe?.();
      watcher?.close();
    }
  };
}
