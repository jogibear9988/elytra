/** Native Error graphs retain diagnostics and causes across copies and real workers. */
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

const types = [Error, EvalError, RangeError, ReferenceError, SyntaxError, TypeError, URIError];

function verify({ errors, primary, cause, renamed, noMessage, accessor }) {
  for (const [i, Type] of types.entries()) {
    assert.equal(Object.getPrototypeOf(errors[i]), Type.prototype);
    assert.equal(errors[i].message, 'failure');
    assert.equal(errors[i].stack, 'synthetic diagnostic stack');
    assert.equal(errors[i].code, undefined);
  }

  assert.equal(primary, errors[5]);
  assert.equal(primary.cause, cause);
  assert.equal(cause.failure, primary);
  assert.equal(errors[0].cause, errors[0]);
  const causeDescriptor = Object.getOwnPropertyDescriptor(primary, 'cause');
  assert.equal(causeDescriptor.value, cause);
  assert.equal(causeDescriptor.writable, true);
  assert.equal(causeDescriptor.configurable, true);
  assert.equal(causeDescriptor.enumerable, false);
  assert.equal(Object.hasOwn(errors[1], 'cause'), true);
  assert.equal(errors[1].cause, undefined);
  assert.equal(Object.getPrototypeOf(renamed), SyntaxError.prototype);
  assert.equal(Object.hasOwn(noMessage, 'message'), false);
  assert.equal(Object.hasOwn(accessor, 'message'), false);
  assert.equal(Object.hasOwn(accessor, 'cause'), false);
  assert.equal(accessor.stack, 'explicit stack');
}

if (!isMainThread) {
  verify(workerData);

  parentPort.once('message', (payload) => {
    verify(payload);
    parentPort.postMessage(payload);
  });
} else {
  const errors = types.map((Type) => {
    const error = new Type('failure');
    error.stack = 'synthetic diagnostic stack';
    error.code = 'not-serialized';
    return error;
  });
  errors[0].cause = errors[0];
  errors[1].cause = undefined;
  const primary = errors[5];
  const cause = { failure: primary };
  primary.cause = cause;

  const renamed = new TypeError('renamed');
  renamed.name = 'SyntaxError';
  const noMessage = new Error();
  const accessor = new Error();
  const property = {
    get() {
      throw Error('Own message and cause accessors must not run directly');
    }
  };
  Object.defineProperty(accessor, 'message', property);
  Object.defineProperty(accessor, 'cause', property);
  Object.defineProperty(accessor, 'stack', { value: 'explicit stack' });

  const graph = { errors, primary, cause, renamed, noMessage, accessor };
  verify(structuredClone(graph));

  const marked = new Error('private');
  markAsUncloneable(marked);

  assert.throws(() => structuredClone(marked), { name: 'DataCloneError' });

  assert.throws(() => structuredClone(new Proxy(primary, {})), { name: 'DataCloneError' });

  const { port1, port2 } = new MessageChannel();
  port1.postMessage(graph);
  verify(receiveMessageOnPort(port2).message);

  assert.throws(() => port1.postMessage(marked), { name: 'DataCloneError' });

  assert.throws(() => port1.postMessage(new Error('bad cause', { cause() {} })), {
    name: 'DataCloneError'
  });

  assert.equal(receiveMessageOnPort(port2), undefined);
  port1.close();
  port2.close();

  const worker = new Worker(new URL(import.meta.url), { workerData: graph });
  const reply = once(worker, 'message');
  const exit = once(worker, 'exit');
  worker.postMessage(graph);
  verify((await reply)[0]);
  assert.deepEqual(await exit, [0]);
  console.log('PASS Error types, stacks, cause graph and marks survive native Worker snapshots');
}
