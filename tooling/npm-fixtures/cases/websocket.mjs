/** The published ws server and client exchange opaque bytes over native TCP. */
import assert from 'node:assert/strict';
import { once } from 'node:events';
import { createServer } from 'node:http';
import WebSocket, { WebSocketServer } from 'ws';

const host = '127.0.0.1';
const server = createServer();
const wsServer = new WebSocketServer({ server });
const payload = Buffer.from([0, 255, 13, 10, 128, 65]);
const alarm = setTimeout(() => {
  throw Error('ws echo timed out');
}, 5000).unref();

wsServer.on('connection', (peer) => {
  peer.on('error', (error) => {
    throw error;
  });

  peer.on('message', (message, binary) => peer.send(message, { binary }));
});

server.listen(0, host);
await once(server, 'listening');
const client = new WebSocket(`ws://${host}:${server.address().port}`);
await once(client, 'open');

const message = once(client, 'message');
client.send(payload);
const [received, binary] = await message;
assert.equal(binary, true);
assert.deepEqual(received, payload);

const closed = once(client, 'close');
client.close(1000, 'echo verified');
const [code, reason] = await closed;
assert.equal(code, 1000);
assert.equal(reason.toString(), 'echo verified');

await new Promise((resolve) => wsServer.close(resolve));
await new Promise((resolve) => server.close(resolve));
clearTimeout(alarm);
console.log('ws binary echo and close handshake');
