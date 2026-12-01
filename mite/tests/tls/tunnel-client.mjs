/** Use a normal HTTPS Agent to deliver a TLS socket negotiated through CONNECT. */
import assert from 'node:assert/strict';
import { once } from 'node:events';
import { readFileSync } from 'node:fs';
import { request as httpRequest } from 'node:http';
import { Agent, get, request as httpsRequest } from 'node:https';
import { createRequire } from 'node:module';
import { connect } from 'node:tls';

const [directory, mode, proxyPort, targetPort, kind, ...flags] = process.argv.slice(2);
const ownershipCheck = flags.includes('--check-ownership');
const ca = readFileSync(directory + '/ca.pem');
const servername = mode === 'wrong-name' ? 'wrong.example' : 'target.elytra.test';
const bypass = {
  'bypass-port': 'missing.test, TARGET.ELYTRA.TEST:' + targetPort,
  'bypass-suffix': '*.elytra.test',
  'bypass-range': '127.0.0.1-127.0.0.9'
};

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
  if (kind === 'custom') {
    return new TunnelAgent();
  }
  if (kind === 'environment') {
    const scheme = ['https', 'wrong-name'].includes(mode) ? 'https' : 'http';
    return new Agent({
      proxyEnv: {
        https_proxy: scheme + '://agent:local%40test@127.0.0.1:' + proxyPort,
        HTTPS_PROXY: 'http://127.0.0.1:1',
        no_proxy: bypass[mode] ?? 'missing.test',
        NO_PROXY: '*'
      }
    });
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

if (ownershipCheck) {
  assert.throws(
    () => new Agent({ proxyEnv: { HTTPS_PROXY: 'http://user:dummy-secret@host:invalid' } }),
    (error) => error.code === 'ERR_PROXY_INVALID_CONFIG' && !error.message.includes('dummy-secret')
  );

  assert.throws(() => new Agent({ proxyEnv: { HTTPS_PROXY: 'socks5://127.0.0.1:1080' } }), {
    code: 'ERR_MITE_UNSUPPORTED_API'
  });
}
const agent = makeAgent();
try {
  const request = get({
    host: mode === 'bypass-range' ? '127.0.0.1' : 'target.elytra.test',
    port: Number(targetPort),
    path: '/through-tunnel',
    headers: { Authorization: 'Bearer destination-only' },
    ...(mode.startsWith('bypass-')
      ? {
          autoSelectFamily: false,

          lookup(_hostname, _options, callback) {
            callback(null, '127.0.0.1', 4);
          }
        }
      : {}),
    servername,
    timeout: mode === 'timeout' ? 300 : undefined,
    ca,
    agent
  });
  const result = once(request, 'response');
  if (mode === 'wrong-name') {
    await assert.rejects(result, { code: 'ERR_TLS_CERT_ALTNAME_INVALID' });
  } else if (mode === 'reject') {
    await assert.rejects(result, { code: 'ERR_PROXY_TUNNEL', statusCode: 407 });
  } else if (mode === 'timeout') {
    await assert.rejects(result, { code: 'ERR_PROXY_TUNNEL', proxyTunnelTimeout: 300 });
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
