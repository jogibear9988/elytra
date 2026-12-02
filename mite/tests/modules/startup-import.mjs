import assert from 'node:assert/strict';
import { fork } from 'node:child_process';
import { once } from 'node:events';
import { Worker } from 'node:worker_threads';
import payload from './payload.mjs';

const expected = ['require', 'asynchronous', 'package', 'inline'];
clearInterval(globalThis.startupInterval);
assert.deepEqual(globalThis.startupOrder, expected);
assert.equal(payload, 'transformed');
assert.equal(import.meta.main, true);

for (const options of [undefined, { execArgv: [] }, { execArgv: ['--import=preload-package'] }]) {
  const values = options?.execArgv.length ? ['package'] : options ? [] : expected;
  const file = new URL('./child.cjs', import.meta.url);

  const worker = new Worker(file, options);
  const workerExit = once(worker, 'exit');
  assert.deepEqual(await once(worker, 'message'), [values]);
  assert.deepEqual(await workerExit, [0]);

  const child = fork(file, [], options);
  const childExit = once(child, 'exit');
  assert.deepEqual((await once(child, 'message'))[0], values);
  assert.deepEqual(await childExit, [0, null]);
}

console.log('PASS asynchronous startup imports before entry and in children');
