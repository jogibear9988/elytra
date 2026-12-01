/** Check Worker environment snapshots and the identity they share with workerData. */
import assert from 'node:assert/strict';
import {
  Worker,
  getEnvironmentData,
  isMainThread,
  parentPort,
  setEnvironmentData,
  workerData
} from 'node:worker_threads';

const entry = new URL(import.meta.url);

function receive(options) {
  const worker = new Worker(entry, options);
  return new Promise((resolve, reject) => {
    let output;

    worker.once('message', (message) => {
      output = message;
    });

    worker.once('error', reject);

    worker.once('exit', (code) => {
      if (code !== 0 || output === undefined) {
        reject(new Error(`Environment worker stopped before its reply (exit ${code})`));
      } else {
        resolve(output);
      }
    });
  });
}

if (isMainThread) {
  const key = { code: 'object key' };
  const shared = { label: 'parent' };
  setEnvironmentData(key, shared);
  setEnvironmentData('named', shared);
  setEnvironmentData('removed', 'old');
  assert.equal(getEnvironmentData(key), shared);
  assert.equal(setEnvironmentData('removed'), undefined);
  assert.equal(getEnvironmentData('removed'), undefined);

  const invalidKey = () => {};

  setEnvironmentData(invalidKey, true);

  assert.throws(() => new Worker(entry), { name: 'DataCloneError' });

  setEnvironmentData(invalidKey, undefined);

  const pending = receive({ workerData: { key, shared, nesting: true } });
  shared.label = 'parent changed';
  setEnvironmentData('named', { label: 'parent replacement' });

  assert.deepEqual(await pending, { first: 'parent', second: 'child changed', removed: true });
  assert.equal(getEnvironmentData(key), shared);
  assert.deepEqual(getEnvironmentData('named'), { label: 'parent replacement' });
  console.log(
    'PASS Worker environment snapshots, cross-field identity, deletion and nested inheritance'
  );
} else {
  const { key, shared, nesting } = workerData;
  assert.equal(getEnvironmentData(key), shared);
  assert.equal(getEnvironmentData('named'), shared);
  const removed = getEnvironmentData('removed') === undefined;
  if (nesting) {
    const first = shared.label;
    shared.label = 'child changed';
    const nested = await receive({ workerData: { key, shared, nesting: false } });
    parentPort.postMessage({ first, second: nested.second, removed: removed && nested.removed });
  } else {
    parentPort.postMessage({ second: shared.label, removed });
  }
}
