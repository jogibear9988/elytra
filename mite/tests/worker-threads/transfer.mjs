/** Real transfer-list detachment happens only after a successful admission. */
import assert from 'node:assert/strict';
import { once } from 'node:events';
import {
  isMainThread,
  isMarkedAsUntransferable,
  markAsUntransferable,
  MessageChannel,
  parentPort,
  receiveMessageOnPort,
  Worker,
  workerData
} from 'node:worker_threads';

function verify({ backing, view }, byte) {
  assert.equal(backing.byteLength, 8);
  assert.equal(view.buffer, backing);
  assert.equal(view.byteOffset, 2);
  assert.equal(view[0], byte);
}

function message(byte) {
  const backing = new ArrayBuffer(8);
  const view = new Uint8Array(backing, 2, 4);
  view[0] = byte;
  return { backing, view };
}

if (!isMainThread) {
  verify(workerData, 70);

  parentPort.once('message', (payload) => {
    verify(payload, 80);
    payload.view[0] = 90;
    parentPort.postMessage(payload, [payload.backing]);
    assert.equal(payload.backing.byteLength, 0);
    assert.equal(payload.view.byteLength, 0);
  });
} else {
  const { port1, port2 } = new MessageChannel();
  const local = message(10);
  port1.postMessage(
    {
      ...local,

      get lateWrite() {
        local.view[0] = 20;
        return 'done';
      }
    },
    new Set([local.backing])
  );
  assert.equal(local.backing.byteLength, 0);
  assert.equal(local.view.byteLength, 0);
  const received = receiveMessageOnPort(port2).message;
  assert.equal(received.lateWrite, 'done');
  verify(received, 20);

  const first = new ArrayBuffer(8);
  const marked = new Uint8Array(8).buffer;
  markAsUntransferable(marked);
  assert.equal(isMarkedAsUntransferable(marked), true);
  assert.equal(isMarkedAsUntransferable(first), false);
  assert.equal(isMarkedAsUntransferable(1), false);

  assert.throws(() => markAsUntransferable(new Proxy({}, {})), TypeError);

  const cloneError = { name: 'DataCloneError' };

  assert.throws(() => port1.postMessage(null, [first, first]), cloneError);

  assert.throws(() => port1.postMessage(null, [first, {}]), cloneError);

  assert.throws(() => port1.postMessage(null, [first, marked]), cloneError);

  assert.throws(() => port1.postMessage(() => {}, [first]), cloneError);

  assert.throws(() => port1.postMessage(null, [local.backing]), cloneError);

  assert.throws(() => port1.postMessage(null, 42), { code: 'ERR_INVALID_ARG_TYPE' });

  assert.equal(first.byteLength, 8);
  assert.equal(marked.byteLength, 8);
  assert.equal(receiveMessageOnPort(port2), undefined);

  if (process.versions.mite) {
    for (let i = 0; i < 64; i++) {
      port1.postMessage(i);
    }

    assert.throws(() => port1.postMessage(first, [first]), {
      code: 'ERR_WORKER_MESSAGING_FAILED'
    });

    assert.equal(first.byteLength, 8);
    for (let i = 0; i < 64; i++) {
      assert.equal(receiveMessageOnPort(port2).message, i);
    }
  }

  port1.postMessage(marked);
  assert.equal(receiveMessageOnPort(port2).message.byteLength, 8);
  port1.postMessage('unreferenced transfer', [first]);
  assert.equal(first.byteLength, 0);
  assert.equal(receiveMessageOnPort(port2).message, 'unreferenced transfer');
  port1.close();
  port2.close();

  const startup = message(70);
  const worker = new Worker(new URL(import.meta.url), {
    workerData: startup,
    transferList: [startup.backing]
  });
  assert.equal(startup.backing.byteLength, 0);
  const reply = once(worker, 'message');
  const exit = once(worker, 'exit');
  const outgoing = message(80);
  worker.postMessage(outgoing, [outgoing.backing]);
  assert.equal(outgoing.backing.byteLength, 0);
  const [returned] = await reply;
  verify(returned, 90);
  assert.deepEqual(await exit, [0]);
  console.log('PASS Worker and port ArrayBuffer transfers detach only after admission');
}
