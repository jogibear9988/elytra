/** Exercise the fs.promises iterator with real filesystem events and a bounded queue. */
import assert from 'node:assert/strict';
import { promises } from 'node:fs';
import { resolve } from 'node:path';
import promiseFs, { watch, mkdir, writeFile } from 'node:fs/promises';

assert.equal(watch, promises.watch);
assert.equal(watch, promiseFs.watch);
const directory = 'watch-promises';
const filename = 'entry.txt';
await mkdir(directory);
const file = resolve(directory, filename);
await writeFile(file, 'initial');

const settle = () => new Promise((resolve) => setTimeout(resolve, 50));

const files = watch(Buffer.from(file), { encoding: 'utf8' });
assert.equal(files[Symbol.asyncIterator](), files);
const next = files.next();
await settle();
await writeFile(file, 'changed');
const item = await next;
assert.equal(item.done, false);
assert.equal(Object.getPrototypeOf(item.value), null);
assert.ok(['rename', 'change'].includes(item.value.eventType));
assert.ok(item.value.filename === filename || item.value.filename === null);
assert.deepEqual(await files.return('closed'), { done: true, value: 'closed' });
assert.equal((await files.next()).done, true);

const abortError = (reason) => (error) =>
  error.name === 'AbortError' && error.code === 'ABORT_ERR' && error.cause === reason;

const prior = { message: 'prior cancellation' };
await assert.rejects(
  watch(directory, { signal: AbortSignal.abort(prior) }).next(),
  abortError(prior)
);

const controller = new AbortController();
const cancellation = { message: 'cancel a pending read' };

controller.signal.addEventListener('abort', (event) => event.stopImmediatePropagation());

const aborting = watch(directory, { signal: controller.signal });
const rejecting = assert.rejects(aborting.next(), abortError(cancellation));
controller.abort(cancellation);
await rejecting;
assert.equal((await aborting.next()).done, true);
await assert.rejects(watch('absent').next(), { code: 'ENOENT' });

const overflowing = watch(directory, { maxQueue: 0, overflow: 'error' });
const overflow = assert.rejects(overflowing.next(), { code: 'ERR_FS_WATCH_QUEUE_OVERFLOW' });
await settle();
await writeFile(directory + '/overflow.txt', 'exceed the zero-event capacity');
await overflow;
assert.equal((await overflowing.next()).done, true);

const dropped = new AbortController();
const signal = dropped.signal;
const exception = { message: 'after dropping the event' };
const originalWarning = process.emitWarning;
let message;
try {
  const warned = new Promise((resolve) => {
    process.emitWarning = (warning) => {
      message = warning;
      resolve();
    };
  });
  const result = assert.rejects(
    watch(directory, { maxQueue: 0, overflow: 'ignore', signal }).next(),
    abortError(exception)
  );
  await settle();
  await writeFile(directory + '/dropped.txt', 'discard this event');
  await warned;
  dropped.abort(exception);
  await result;
} finally {
  process.emitWarning = originalWarning;
}
assert.equal(message, 'fs.watch maxQueue exceeded');

for (const [options, code] of [
  ['utf8', 'ERR_INVALID_ARG_TYPE'],
  [{ persistent: 1 }, 'ERR_INVALID_ARG_TYPE'],
  [{ maxQueue: 1.5 }, 'ERR_OUT_OF_RANGE'],
  [{ overflow: 'throw' }, 'ERR_INVALID_ARG_VALUE'],
  [{ encoding: 'buffer' }, 'ERR_INVALID_ARG_VALUE'],
  [{ signal: {} }, 'ERR_INVALID_ARG_TYPE']
]) {
  const lazy = watch(directory, options);
  await assert.rejects(lazy.next(), { code });
  assert.equal((await lazy.next()).done, true);
}
console.log('PASS fs.promises.watch events, disposal, abort and overflow');
