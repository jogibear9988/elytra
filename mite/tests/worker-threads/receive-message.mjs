/** A synchronous receive and asynchronous listener consume the same native port queue. */
import assert from 'node:assert/strict';
import { once } from 'node:events';
import {
  isMainThread,
  MessageChannel,
  MessagePort,
  parentPort,
  receiveMessageOnPort,
  Worker
} from 'node:worker_threads';

const invalidPort = { name: 'TypeError', code: 'ERR_INVALID_ARG_TYPE' };

if (isMainThread) {
  assert.throws(() => receiveMessageOnPort(), invalidPort);

  assert.throws(() => receiveMessageOnPort(Object.create(MessagePort.prototype)), invalidPort);

  const local = new MessageChannel();
  const closed = Promise.all([once(local.port1, 'close'), once(local.port2, 'close')]);
  const events = [];

  local.port2.on('message', (message) => events.push(message));

  local.port1.postMessage(undefined);
  local.port1.postMessage({ n: 1 });
  local.port1.postMessage({ n: 2 });
  assert.deepEqual(receiveMessageOnPort(local.port2), { message: undefined });
  assert.deepEqual(receiveMessageOnPort(local.port2), { message: { n: 1 } });
  local.port1.close();
  assert.deepEqual(receiveMessageOnPort(local.port2), { message: { n: 2 } });
  assert.equal(receiveMessageOnPort(local.port2), undefined);
  await closed;
  assert.deepEqual(events, []);

  const competing = new MessageChannel();
  competing.port1.postMessage(0);
  competing.port1.postMessage(1);
  competing.port1.postMessage(2);
  const eventValues = [];
  const competingClosed = once(competing.port2, 'close');

  competing.port2.on('message', (message) => {
    eventValues.push(message);
    if (message === 0) {
      assert.deepEqual(receiveMessageOnPort(competing.port2), { message: 1 });
      assert.deepEqual(receiveMessageOnPort(competing.port2), { message: 2 });
      competing.port1.postMessage(3);
      competing.port1.close();
    }
  });

  await competingClosed;
  assert.deepEqual(eventValues, [0, 3]);

  const cutoff = new MessageChannel();
  cutoff.port1.postMessage('queued before close');
  cutoff.port2.close();
  assert.deepEqual(receiveMessageOnPort(cutoff.port2), { message: 'queued before close' });
  assert.equal(receiveMessageOnPort(cutoff.port2), undefined);
  cutoff.port1.close();

  const worker = new Worker(new URL(import.meta.url));
  const finished = once(worker, 'exit');
  const received = once(worker, 'message');
  worker.postMessage({ from: 'parent' });
  worker.postMessage(undefined);
  worker.postMessage('async');
  assert.deepEqual(await received, [
    {
      direct: [{ message: { from: 'parent' } }, { message: undefined }],
      event: 'async'
    }
  ]);
  assert.deepEqual(await finished, [0]);
  console.log(
    'PASS synchronous MessagePort receive preserves FIFO, events and native worker bytes'
  );
} else {
  const direct = [];
  const deadline = Date.now() + 5000;
  while (direct.length < 2 && Date.now() < deadline) {
    const next = receiveMessageOnPort(parentPort);
    if (next !== undefined) {
      direct.push(next);
    }
  }
  assert.equal(direct.length, 2);

  parentPort.once('message', (event) => {
    parentPort.postMessage({ direct, event });
    parentPort.close();
  });
}
