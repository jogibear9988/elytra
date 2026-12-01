/** Removing the last listener drops the real event-loop reference. */
import assert from 'node:assert/strict';
import { MessageChannel } from 'node:worker_threads';

const { port1, port2 } = new MessageChannel();
port2.unref();

const listener = () => {
  throw new Error('Removed MessagePort listener fired');
};

port2.on('message', listener);
assert.equal(port2.hasRef(), true);
port2.off('message', listener);
assert.equal(port2.hasRef(), false);
port1.postMessage('no receiver');

process.once('exit', () => console.log('PASS idle MessageChannel releases owner-loop liveness'));
