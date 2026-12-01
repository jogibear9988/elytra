/** Byte views keep their class, bounds and shared private backing across realms. */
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

const viewTypes = [
  Int8Array,
  Uint8Array,
  Uint8ClampedArray,
  Int16Array,
  Uint16Array,
  Int32Array,
  Uint32Array,
  Float32Array,
  Float64Array,
  BigInt64Array,
  BigUint64Array
];
if (typeof Float16Array === 'function') {
  viewTypes.push(Float16Array);
}

function check({ backing, views, data, empty, alias, buffer }, byte) {
  assert.equal(views.length, viewTypes.length);
  for (const [index, Type] of viewTypes.entries()) {
    const view = views[index];
    assert.equal(Object.getPrototypeOf(view), Type.prototype);
    assert.equal(view.buffer, backing);
    assert.equal(view.byteOffset, 8);
    assert.equal(view.length, 2);
    assert.equal(view.extra, undefined);
  }

  assert.equal(Object.getPrototypeOf(data), DataView.prototype);
  assert.equal(data.buffer, backing);
  assert.equal(data.byteOffset, 9);
  assert.equal(data.byteLength, 5);
  assert.equal(data.getUint8(0), byte);
  assert.equal(empty.length, 0);
  assert.equal(empty.byteOffset, 32);
  assert.equal(empty.buffer, backing);
  assert.equal(alias, views[0]);
  assert.equal(Object.getPrototypeOf(buffer), Uint8Array.prototype);
  assert.equal(buffer.buffer, backing);
  assert.equal(buffer[1], byte);
}

function checkBinaryQueue() {
  const { port1, port2 } = new MessageChannel();
  const payload = new Uint8Array(1024 * 1024).fill(255);
  const capacityError = { code: 'ERR_WORKER_MESSAGING_FAILED' };

  // Fifteen raw MiB plus framing fit the 16 MiB queue. Decimal JSON
  // expansion previously filled it after just three of these messages.
  for (let i = 0; i < 15; i++) {
    payload[0] = i;
    port1.postMessage(payload);
  }

  assert.throws(() => port1.postMessage(payload), capacityError);

  const first = receiveMessageOnPort(port2).message;
  assert.equal(first[0], 0);
  assert.equal(first.byteLength, payload.byteLength);
  assert.equal(first.at(-1), 255);
  payload[0] = 15;
  port1.postMessage(payload);
  for (let i = 1; i <= 15; i++) {
    const message = receiveMessageOnPort(port2).message;
    assert.equal(message[0], i);
    assert.equal(message.at(-1), 255);
  }
  assert.equal(receiveMessageOnPort(port2), undefined);
  port1.close();
  port2.close();
}

if (!isMainThread) {
  check(workerData, 0x7f);

  parentPort.once('message', (message) => {
    check(message, 0x7f);
    message.data.setUint8(0, 0x52);
    parentPort.postMessage(message);
  });
} else {
  const backing = new ArrayBuffer(32);
  new Uint8Array(backing)[9] = 0x7f;
  const views = viewTypes.map((Type) => new Type(backing, 8, 2));
  Object.setPrototypeOf(views[0], null);
  const spoofedSlot = {
    get() {
      throw new Error('Public view properties must not be read');
    }
  };
  Object.defineProperty(views[1], 'buffer', spoofedSlot);
  Object.defineProperty(views[2], Symbol.toStringTag, spoofedSlot);
  const data = new DataView(backing, 9, 5);
  Object.defineProperty(data, 'byteLength', spoofedSlot);
  markAsUncloneable(data);

  const graph = {
    backing,
    views,
    data,
    empty: new Uint16Array(backing, 32, 0),
    alias: views[0],
    buffer: Buffer.from(backing, 8, 4)
  };
  check(structuredClone(graph), 0x7f);
  const { port1, port2 } = new MessageChannel();
  port1.postMessage(graph);
  check(receiveMessageOnPort(port2).message, 0x7f);

  const first = new Uint8Array([0x00, 0xff, 0xc3]);
  const last = new Uint8Array([0x80, 0x0a]);
  port1.postMessage({
    first,
    empty: new ArrayBuffer(0),

    get mutate() {
      first[0] = 0x55;
      return true;
    },

    last
  });
  const copied = receiveMessageOnPort(port2).message;
  assert.deepEqual(copied.first, new Uint8Array([0x00, 0xff, 0xc3]));
  assert.equal(copied.empty.byteLength, 0);
  assert.equal(copied.mutate, true);
  assert.deepEqual(copied.last, last);
  assert.notEqual(copied.first.buffer, copied.last.buffer);

  if (typeof ArrayBuffer.prototype.transfer === 'function') {
    const detached = new ArrayBuffer(8);
    const badViews = [new Int16Array(detached), new DataView(detached)];
    detached.transfer();
    for (const value of [detached, ...badViews]) {
      assert.throws(() => port1.postMessage(value), { name: 'DataCloneError' });
    }
  }

  if (process.versions.mite) {
    checkBinaryQueue();
    const oversized = new ArrayBuffer(1024 * 1024 + 8);

    assert.throws(() => port1.postMessage(new Float64Array(oversized, 0, 1)), {
      name: 'DataCloneError',
      message: /exceeds 1 MiB/
    });

    const resizable = new ArrayBuffer(8, { maxByteLength: 16 });
    assert.equal(resizable.resizable, true);

    assert.throws(() => port1.postMessage(new Uint8Array(resizable)), {
      name: 'DataCloneError',
      message: /Resizable/
    });
  }
  assert.equal(receiveMessageOnPort(port2), undefined);
  port1.close();
  port2.close();

  const worker = new Worker(new URL(import.meta.url), { workerData: graph });
  const reply = once(worker, 'message');
  const exit = once(worker, 'exit');
  worker.postMessage(graph);
  const [returned] = await reply;
  check(returned, 0x52);
  assert.equal(new Uint8Array(backing)[9], 0x7f);
  assert.deepEqual(await exit, [0]);
  console.log(
    'PASS worker typed arrays and DataView preserve bounds, exact kinds and backing aliases'
  );
}
