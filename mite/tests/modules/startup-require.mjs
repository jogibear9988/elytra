/** Preload modules run before entry and are inherited by native child runtimes. */
import assert from 'node:assert/strict';
import { fork } from 'node:child_process';
import { createRequire } from 'node:module';
import { Worker } from 'node:worker_threads';
import payload from './payload.mjs';

const require = createRequire(import.meta.url);
const expected = ['first', 'package', 'esm'];
assert.deepEqual(globalThis.startupOrder, expected);
assert.equal(payload, 'transformed');
assert.equal(globalThis.sawStartupEntry, true);
assert.equal(require('./late.cjs'), false);
assert.deepEqual(process.execArgv, [
  '-r',
  './first.cjs',
  '--require=preload-package',
  '--require',
  './preload.mjs'
]);

const childURL = new URL('./child.cjs', import.meta.url);

async function outcome(child) {
  const exit = new Promise((resolve) => child.once('exit', resolve));
  const result = await new Promise((resolve, reject) => {
    child.once('message', resolve);
    child.once('error', reject);
  });
  assert.equal(await exit, 0);
  return result;
}

for (const [options, order] of [
  [{}, expected],
  [{ execArgv: [] }, []],
  [{ execArgv: ['--require', 'preload-package'] }, ['package']]
]) {
  assert.deepEqual(await outcome(new Worker(childURL, options)), order);
  assert.deepEqual(await outcome(fork(childURL, { ...options, silent: true })), order);
}
console.log('PASS require preloads before entry, loader hooks and child inheritance');
