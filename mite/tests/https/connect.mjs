/** Verify the CONNECT socket handoff over a real, authenticated TLS transport. */
import assert from 'node:assert/strict';
import { once } from 'node:events';
import { readFileSync } from 'node:fs';
import { request } from 'node:https';
import { TLSSocket } from 'node:tls';

const [port, directory] = process.argv.slice(2);
const pending = request({
  host: '127.0.0.1',
  port: Number(port),
  agent: false,
  ca: readFileSync(directory + '/ca.pem'),
  method: 'CONNECT',
  path: 'destination.test:443'
});
let assigned;

pending.once('socket', (socket) => {
  assigned = socket;
});

pending.once('response', () => assert.fail('CONNECT emitted an HTTP response'));

const connected = once(pending, 'connect');
pending.end();
const [response, socket, head] = await connected;

assert.equal(response.statusCode, 200);
assert.equal(socket, assigned);
assert.ok(socket instanceof TLSSocket);
assert.equal(socket.authorized, true);
assert.deepEqual(head, Buffer.from([0, 255, 128]));

pending.destroy();
await new Promise((resolve, reject) => {
  let reply = '';
  socket.once('error', reject);

  socket.once('end', () => {
    assert.equal(reply, 'reply');
    resolve();
  });

  socket.on('data', (bytes) => {
    reply += bytes;
    if (reply.length >= 5) {
      socket.end();
    }
  });

  socket.write('ping');
});
console.log('raw connect true true');
