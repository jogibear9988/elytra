/** Collection membership and graph identity must survive clone and native transport. */
import assert from 'node:assert/strict';
import { once } from 'node:events';
import {
  isMainThread,
  markAsUncloneable,
  MessageChannel,
  parentPort,
  receiveMessageOnPort,
  Worker,
  workerData
} from 'node:worker_threads';

function verify({ map, set, key }) {
  assert.equal(Object.getPrototypeOf(map), Map.prototype);
  assert.equal(Object.getPrototypeOf(set), Set.prototype);
  assert.deepEqual([...map.keys()], [key, 'self', 'zero']);
  assert.deepEqual([...set], [key, set, map, 0]);
  assert.equal(map.get(key), set);
  assert.equal(map.get('self'), map);
  assert.equal(map.get('zero'), -0);
  assert.equal(map.extra, undefined);
  assert.equal(set.extra, undefined);
}

if (!isMainThread) {
  verify(workerData);

  parentPort.once('message', (message) => {
    verify(message);
    message.key.count++;
    parentPort.postMessage(message);
  });
} else {
  class CustomMap extends Map {}

  const key = { count: 1 };
  const map = new CustomMap();
  const set = new Set([key]);
  map.set(key, set);
  map.set('self', map);
  map.set('zero', -0);
  set.add(set).add(map).add(-0);
  Object.setPrototypeOf(set, null);
  const extra = {
    get() {
      throw new Error('Collection own getters must not run');
    }
  };
  Object.defineProperty(map, 'extra', extra);
  Object.defineProperty(set, 'extra', extra);
  Object.defineProperty(map, Symbol.iterator, extra);
  markAsUncloneable(map);
  const graph = { map, set, key };

  verify(structuredClone(graph));

  const { port1, port2 } = new MessageChannel();
  port1.postMessage(graph);
  verify(receiveMessageOnPort(port2).message);
  const spoof = Object.create(Map.prototype);
  markAsUncloneable(spoof);

  assert.throws(() => port1.postMessage(spoof), { name: 'DataCloneError' });

  assert.throws(() => port1.postMessage(new Proxy(map, {})), { name: 'DataCloneError' });

  const mutableMap = new Map();
  const mutableSet = new Set();
  const mutating = {
    get property() {
      mutableMap.delete('before');
      mutableMap.set('after', 'new');
      mutableSet.delete('before');
      mutableSet.add('after');
      return 1;
    }
  };

  function reset() {
    mutableMap.clear();
    mutableMap.set(mutating, 'first');
    mutableMap.set('before', 'old');
    mutableSet.clear();
    mutableSet.add(mutating).add('before');
  }

  for (const test of [
    (value) => structuredClone(value),
    (value) => {
      port1.postMessage(value);
      return receiveMessageOnPort(port2).message;
    }
  ]) {
    reset();
    assert.deepEqual(
      [...test(mutableMap)],
      [
        [{ property: 1 }, 'first'],
        ['before', 'old']
      ]
    );
    reset();
    assert.deepEqual([...test(mutableSet)], [{ property: 1 }, 'before']);
  }
  if (process.versions.mite) {
    const oversized = new Map();
    for (let i = 0; i <= 65536; i++) {
      oversized.set(i, i);
    }
    const limitError = { name: 'DataCloneError', message: /property budget/ };

    assert.throws(() => port1.postMessage(oversized), limitError);

    assert.throws(() => structuredClone(oversized), limitError);

    assert.equal(receiveMessageOnPort(port2), undefined);
  }
  port1.close();
  port2.close();

  const worker = new Worker(new URL(import.meta.url), { workerData: graph });
  const reply = once(worker, 'message');
  const exit = once(worker, 'exit');
  worker.postMessage(graph);
  const [returned] = await reply;
  verify(returned);
  assert.equal(returned.key.count, 2);
  assert.equal(key.count, 1);
  assert.deepEqual(await exit, [0]);
  console.log('PASS worker Map and Set snapshots preserve internal brands, membership and cycles');
}
