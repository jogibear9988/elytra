/** Use a normal HTTPS Agent to deliver a TLS socket negotiated through CONNECT. */
import assert from 'node:assert/strict';
import { once } from 'node:events';
import { readFileSync } from 'node:fs';
import { request as httpRequest } from 'node:http';
import { Agent, get, request as httpsRequest } from 'node:https';
import { createRequire } from 'node:module';
import { connect } from 'node:tls';

const [directory, mode, proxyPort, targetPort, ...flags] = process.argv.slice(2);
const ownershipCheck = flags.includes('--check-ownership');
const ca = readFileSync(directory + '/ca.pem');
const servername = mode === 'wrong-name' ? 'wrong.example' : 'target.elytra.test';

class TunnelAgent extends Agent {
  createConnection(_options, callback) {
    this.openTunnel().then((socket) => callback(null, socket), callback);
  }

  async openTunnel() {
    const request = mode === 'http' ? httpRequest : httpsRequest;
    const tunnel = request({
      host: '127.0.0.1',
      port: Number(proxyPort),
      path: 'target.elytra.test:' + targetPort,
      method: 'CONNECT',
      ca,
      agent: false
    });
    const connected = once(tunnel, 'connect');
    tunnel.end();
    const [response, transport, head] = await connected;
    assert.equal(response.statusCode, 200);
    assert.equal(head.length, 0);
    if (mode !== 'http') {
      assert.equal(transport.authorized, true);
    }
    const tlsOptions = { socket: transport, servername, ca };
    if (ownershipCheck) {
      const currentReader = () => {};

      transport.on('data', currentReader);

      assert.throws(() => connect(tlsOptions), { code: 'ERR_INVALID_ARG_VALUE' });

      transport.removeListener('data', currentReader);

      const events = ['data', 'end', 'error', 'timeout'];
      const before = events.map((event) => transport.listenerCount(event));
      this.transportClosed = new Promise((resolve) => {
        transport.once('close', () => {
          queueMicrotask(() => {
            assert.deepEqual(
              events.map((event) => transport.listenerCount(event)),
              before
            );
            resolve();
          });
        });
      });
    }
    const socket = connect(tlsOptions);
    if (ownershipCheck) {
      assert.throws(() => connect(tlsOptions), { code: 'ERR_INVALID_ARG_VALUE' });

      assert.throws(() => socket.connect(1), { code: 'ERR_SOCKET_ALREADY_BOUND' });
    }
    await once(socket, 'secureConnect');
    assert.equal(socket.authorized, true);
    assert.equal(socket.remotePort, Number(proxyPort));
    return socket;
  }
}

function makeAgent() {
  if (!flags.includes('--proxy-package')) {
    return new TunnelAgent();
  }
  const require = createRequire(
    new URL('../../../tooling/npm-fixtures/package.json', import.meta.url)
  );
  const { version, license } = require('https-proxy-agent/package.json');
  assert.equal(version, '7.0.6');
  assert.equal(license, 'MIT');

  const { HttpsProxyAgent } = require('https-proxy-agent');
  const scheme = mode === 'http' ? 'http' : 'https';
  return new HttpsProxyAgent(scheme + '://127.0.0.1:' + proxyPort, { ca });
}

const agent = makeAgent();
try {
  const request = get({
    host: 'target.elytra.test',
    port: Number(targetPort),
    path: '/through-tunnel',
    servername,
    ca,
    agent
  });
  const result = once(request, 'response');
  if (mode === 'wrong-name') {
    await assert.rejects(result, { code: 'ERR_TLS_CERT_ALTNAME_INVALID' });
  } else {
    const [response] = await result;
    assert.equal(response.statusCode, 200);
    let body = '';
    for await (const chunk of response) {
      body += chunk;
    }
    assert.equal(body, 'through TLS');
  }
} finally {
  agent.destroy();
}
await agent.transportClosed;
console.log('verified ' + mode);
