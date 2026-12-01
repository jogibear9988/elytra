/** Compare real process abortion and cleanup with Node using owned child processes. */
import assert from 'node:assert/strict';
import { exec, execFile, fork, spawn } from 'node:child_process';

const wait = 'setTimeout(() => {}, 4000)';
const self = process.execPath;
const killSignal = process.platform === 'win32' ? 'SIGTERM' : 'SIGKILL';
const waitingShell = process.platform === 'win32' ? 'set /p MITE_WAIT=' : 'IFS= read -r MITE_WAIT';

function recordError(error, reason) {
  return [error.name, error.code, error.cause === reason];
}

async function observe(launch, signal, { timing = 'spawn', callback = false } = {}) {
  const controller = new AbortController();
  const reason = { detail: 'test cancellation' };
  const expectedError = ['AbortError', 'ABORT_ERR', true];
  const errors = [];
  const callbacks = [];
  const events = [];

  controller.signal.addEventListener('abort', (event) => event.stopImmediatePropagation());

  if (timing === 'pre-aborted') {
    controller.abort(reason);
  }

  const child = launch(
    controller.signal,
    callback
      ? (error) => {
          callbacks.push(recordError(error, reason));
        }
      : undefined
  );
  const closed = new Promise((resolve) => child.once('close', resolve));

  child.on('spawn', () => {
    events.push('spawn');
    if (timing === 'spawn') {
      controller.abort(reason);
    }
  });

  child.on('error', (error) => {
    events.push('error');
    errors.push(recordError(error, reason));
  });

  child.on('exit', () => events.push('exit'));

  child.on('close', () => events.push('close'));

  if (timing === 'immediate') {
    controller.abort(reason);
  }

  assert.equal(await closed, null);
  assert.equal(child.signalCode, signal);
  assert.equal(child.killed, true);
  assert.deepEqual(errors, [expectedError]);
  assert.deepEqual(callbacks, callback ? [expectedError] : []);
  assert.deepEqual(
    events,
    timing === 'immediate'
      ? ['error', 'spawn', 'exit', 'close']
      : ['spawn', 'error', 'exit', 'close']
  );
}

async function main() {
  for (const signal of [null, 1, {}]) {
    assert.throws(() => spawn(self, ['-e', wait], { signal }), { code: 'ERR_INVALID_ARG_TYPE' });

    assert.throws(() => execFile(self, ['-e', wait], { signal }), { code: 'ERR_INVALID_ARG_TYPE' });
  }

  const start = (signal) => spawn(self, ['-e', wait], { signal, killSignal, stdio: 'ignore' });

  await observe(start, killSignal, { timing: 'pre-aborted' });
  await observe(start, killSignal, { timing: 'immediate' });
  await observe(start, killSignal);
  await observe(
    (signal) =>
      fork(new URL(import.meta.url), ['fork-child'], { signal, killSignal, silent: true }),
    killSignal
  );
  await observe(
    (signal, callback) => execFile(self, ['-e', wait], { signal, killSignal }, callback),
    'SIGTERM',
    { callback: true }
  );
  await observe((signal, callback) => exec(waitingShell, { signal }, callback), 'SIGTERM', {
    callback: true
  });

  const controller = new AbortController();
  const finished = spawn(self, ['-e', ''], { signal: controller.signal, stdio: 'ignore' });

  finished.on('error', (error) => {
    throw error;
  });

  finished.on('exit', () => controller.abort('already exited'));

  assert.equal(await new Promise((resolve) => finished.once('close', resolve)), 0);
  assert.equal(finished.killed, false);
  console.log('PASS child process AbortSignal ordering, cause, callbacks and exit cleanup');
}

if (process.argv[2] === 'fork-child') {
  setTimeout(() => {}, 4000);
} else {
  await main();
}
