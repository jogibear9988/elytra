/** Compare production server upgrade admission, framing and detached TCP ownership. */
import assert from 'node:assert/strict';
import { once } from 'node:events';
import { createServer } from 'node:http';
import { connect } from 'node:net';

const timeout = setTimeout(() => {
  throw Error('HTTP server upgrade fixture timed out');
}, 8000).unref();
const host = '127.0.0.1';
const switchResponse =
  'HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: owned\r\n\r\n';
const tunnelResponse = 'HTTP/1.1 200 Connection Established\r\n\r\n';
const payload = Buffer.from([0, 255, 13, 10, 128, 65]);

function upgradeHeaders(target, extra = '') {
  return `GET ${target} HTTP/1.1\r\nHost: local\r\nConnection: Upgrade\r\nUpgrade: owned\r\n${extra}\r\n`;
}

async function start(server) {
  server.listen(0, host);
  await once(server, 'listening');
}

function close(server) {
  return new Promise((resolve, reject) =>
    server.close((error) => (error ? reject(error) : resolve()))
  );
}

async function exchange(server, bytes, remaining) {
  const socket = connect(server.address().port, host);
  await once(socket, 'connect');
  socket.write(bytes);
  if (remaining) {
    await new Promise((resolve) => setTimeout(resolve, 25));
    socket.write(remaining);
  }
  const chunks = [];
  for await (const chunk of socket) {
    chunks.push(chunk);
  }
  return Buffer.concat(chunks).toString('latin1');
}

function reply(req, res) {
  assert.equal(req.upgrade, false);
  let body = '';
  req.setEncoding('utf8');

  req.on('data', (text) => {
    body += text;
  });

  req.on('end', () => {
    res.end(req.url + ':' + body);
  });
}

const ordinary = createServer(reply);
await start(ordinary);
const normal = await exchange(
  ordinary,
  upgradeHeaders('/ordinary', 'Content-Length: 3\r\n').replace(
    'Connection: Upgrade',
    'Connection: Upgrade, close'
  ) + 'abc'
);
assert.match(normal, /\/ordinary:abc/);
if (process.versions.libjs) {
  const subsequent = await exchange(
    ordinary,
    upgradeHeaders('/ordinary', 'Content-Length: 3\r\n') +
      'abcGET /second HTTP/1.1\r\nHost: local\r\nConnection: close\r\n\r\n'
  );
  assert.match(subsequent, /\/ordinary:abc/);
  assert.match(subsequent, /\/second:/);
}
assert.equal(await exchange(ordinary, 'CONNECT local:80 HTTP/1.1\r\nHost: local\r\n\r\n'), '');
await close(ordinary);

let verdicts = 0;
const explicit = createServer(
  {
    shouldUpgradeCallback(req) {
      verdicts++;
      assert.equal(this, explicit);
      assert.equal(req.headers.upgrade, 'owned');
      return req.url === '/drop';
    }
  },
  reply
);
await start(explicit);
assert.match(
  await exchange(
    explicit,
    upgradeHeaders('/declined').replace('Connection: Upgrade', 'Connection: Upgrade, close')
  ),
  /\/declined:/
);
assert.equal(await exchange(explicit, upgradeHeaders('/drop')), '');
assert.equal(verdicts, 2);
await close(explicit);

const upgraded = createServer((req, res) => {
  if (req.url === '/earlier') {
    // Mite defers the switch until a pending response relinquishes HTTP framing.
    setTimeout(() => res.end('earlier HTTP response'), 35);
  } else {
    throw Error('Upgraded request emitted as ordinary HTTP');
  }
});

function handoff(event, response) {
  upgraded.on(event, (req, socket, head) => {
    assert.equal(req.upgrade, true);
    assert.equal(req.complete, true);
    assert.equal(req.socket, socket);
    assert.ok(Buffer.isBuffer(head));
    assert.deepEqual(head, payload.subarray(0, head.length));

    assert.throws(() => socket.setEncoding('latin1'), { code: 'ERR_HTTP_SOCKET_ENCODING' });
    // HTTP shutdown leaves protocol-owned sockets intact.
    upgraded.closeAllConnections();
    upgraded.closeIdleConnections();
    let received = Buffer.from(head);

    function done() {
      if (received.length >= payload.length) {
        assert.deepEqual(received, payload);
        socket.end(response + 'raw reply');
      }
    }

    socket.on('data', (chunk) => {
      received = Buffer.concat([received, chunk]);
      done();
    });

    done();
  });
}

handoff('upgrade', switchResponse);
handoff('connect', tunnelResponse);
await start(upgraded);
const duplex = await exchange(
  upgraded,
  Buffer.concat([Buffer.from(upgradeHeaders('/switch')), payload])
);
assert.equal(duplex, switchResponse + 'raw reply');
const split = await exchange(upgraded, upgradeHeaders('/split', 'Content-Length: 2\r\n'), payload);
assert.equal(split, switchResponse + 'raw reply');
const tunnel = await exchange(
  upgraded,
  Buffer.concat([Buffer.from('CONNECT local:80 HTTP/1.1\r\nHost: local\r\n\r\n'), payload])
);
assert.equal(tunnel, tunnelResponse + 'raw reply');

if (process.versions.libjs) {
  const pipelined = await exchange(
    upgraded,
    Buffer.concat([
      Buffer.from('GET /earlier HTTP/1.1\r\nHost: local\r\n\r\n'),
      Buffer.from(upgradeHeaders('/switch')),
      payload
    ])
  );
  const before = pipelined.indexOf('earlier HTTP response');
  assert.ok(before >= 0 && before < pipelined.indexOf(switchResponse));
  assert.ok(pipelined.endsWith('raw reply'));
}
await close(upgraded);
clearTimeout(timeout);
console.log('PASS HTTP server upgrade, tunnel, decline and socket ownership');
