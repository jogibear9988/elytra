/** Compare the same-realm message channel and its real EventEmitter ports with Node. */
import assert from 'node:assert/strict';
import { once } from 'node:events';
import { MessageChannel, MessagePort, markAsUncloneable } from 'node:worker_threads';

assert.equal(globalThis.MessageChannel, MessageChannel);
const { port1, port2 } = new MessageChannel();
assert.ok(port1 instanceof MessagePort);
assert.ok(port2 instanceof MessagePort);
assert.notEqual(port1, port2);
assert.equal(port1.hasRef(), false);
assert.equal(port2.hasRef(), false);

assert.throws(() => port2.postMessage(), { code: 'ERR_MISSING_ARGS' });

const marked = {};
markAsUncloneable(marked);

assert.throws(() => port1.postMessage({ marked }), { name: 'DataCloneError' });

const bytes = new Uint8Array([5, 6, 7]).subarray(1);
const value = { bytes, alias: bytes };
value.self = value;
port1.postMessage(value);
bytes[0] = 255;

const first = once(port2, 'message');
assert.equal(port2.hasRef(), true);
const [received] = await first;
assert.equal(port2.hasRef(), false);
assert.equal(received.self, received);
assert.equal(received.bytes, received.alias);
assert.equal(received.bytes.byteOffset, 1);
assert.deepEqual(Array.from(received.bytes), [6, 7]);

const reply = once(port1, 'message');
port2.postMessage('reply');
assert.deepEqual(await reply, ['reply']);

const delivered = [];

port2.on('message', (message) => delivered.push(message));

const close = Promise.all([once(port1, 'close'), once(port2, 'close')]);
port1.postMessage(1);
port1.postMessage(2);
port1.close();
await close;
assert.deepEqual(delivered, [1, 2]);
assert.equal(port1.hasRef(), false);
assert.equal(port2.hasRef(), false);

const deferred = new MessageChannel();
const firstClose = once(deferred.port1, 'close');
deferred.port1.postMessage('delayed listener');
deferred.port1.close();
await firstClose;
const deferredClosed = once(deferred.port2, 'close');
assert.deepEqual(await once(deferred.port2, 'message'), ['delayed listener']);
await deferredClosed;

if (process.versions.mite) {
  const backlog = new MessageChannel();
  for (let index = 0; index < 64; ++index) {
    backlog.port1.postMessage(index);
  }

  assert.throws(() => backlog.port1.postMessage(64), { code: 'ERR_WORKER_MESSAGING_FAILED' });

  const result = [];
  const deliveredAll = new Promise((resolve) => {
    backlog.port2.on('message', (item) => {
      result.push(item);
      if (item === 0) {
        backlog.port1.postMessage(64);
      }
      if (result.length === 65) {
        resolve();
      }
    });
  });
  await deliveredAll;
  assert.deepEqual(
    result,
    Array.from({ length: 65 }, (_, index) => index)
  );
  backlog.port1.close();
}

console.log('PASS local MessageChannel snapshots, bidirectional delivery, refs and ordered close');
