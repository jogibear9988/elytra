/** Exercise a fixed loopback destination through real HTTP and HTTPS CONNECT proxies. */
import assert from 'node:assert/strict';
import { execFile } from 'node:child_process';
import { once } from 'node:events';
import { readFileSync, realpathSync } from 'node:fs';
import { createServer as createHttpServer } from 'node:http';
import { createServer as createHttpsServer } from 'node:https';
import { createConnection } from 'node:net';
import { join } from 'node:path';
import { promisify } from 'node:util';

const [directory, mite, ...flags] = process.argv.slice(2);
const run = promisify(execFile);
const credentials = {
  key: readFileSync(join(directory, 'server-key.pem')),
  cert: readFileSync(join(directory, 'server.pem'))
};
const executables = flags.includes('--native-only') ? [mite] : [process.execPath, mite];

const cases = ['custom', 'package', 'environment'].flatMap((kind) => [
  ['http', () => createHttpServer(), kind],
  ['https', () => createHttpsServer(credentials), kind],
  ['wrong-name', () => createHttpsServer(credentials), kind]
]);
cases.push(
  ['bypass-port', () => createHttpServer(), 'environment'],
  ['bypass-suffix', () => createHttpServer(), 'environment'],
  ['bypass-range', () => createHttpServer(), 'environment'],
  ['reject', () => createHttpServer(), 'environment'],
  ['timeout', () => createHttpServer(), 'environment']
);

for (const executable of executables) {
  for (const [mode, createProxy, kind] of cases) {
    const sockets = new Set();
    let tunnels = 0;
    let requests = 0;
    const target = createHttpsServer(credentials, (request, response) => {
      assert.equal(request.socket.servername, 'target.elytra.test');
      assert.equal(request.url, '/through-tunnel');
      assert.equal(request.headers.authorization, 'Bearer destination-only');
      assert.equal(request.headers['proxy-authorization'], undefined);
      requests++;
      response.end('through TLS');
    });
    const proxy = createProxy();

    for (const server of [target, proxy]) {
      server.on('connection', (socket) => {
        sockets.add(socket);

        socket.once('close', () => sockets.delete(socket));
      });
    }

    try {
      target.listen(0, '127.0.0.1');
      await once(target, 'listening');
      const targetPort = target.address().port;

      proxy.on('connect', (request, client, head) => {
        assert.equal(request.url, 'target.elytra.test:' + targetPort);
        assert.equal(head.length, 0);
        assert.equal(request.headers.authorization, undefined);
        if (kind === 'environment') {
          assert.equal(
            request.headers['proxy-authorization'],
            'Basic ' + Buffer.from('agent:local@test').toString('base64')
          );
        }
        tunnels++;
        if (mode === 'reject') {
          client.end('HTTP/1.1 407 Proxy Authentication Required\r\nContent-Length: 0\r\n\r\n');
          return;
        }
        if (mode === 'timeout') {
          return;
        }
        const upstream = createConnection({ host: '127.0.0.1', port: targetPort });
        sockets.add(upstream);

        upstream.once('close', () => sockets.delete(upstream));

        upstream.once('error', () => client.destroy());

        client.once('error', () => upstream.destroy());

        upstream.once('connect', () => {
          client.write('HTTP/1.1 200 Connection Established\r\n\r\n');
          client.pipe(upstream).pipe(client);
        });
      });

      proxy.listen(0, '127.0.0.1');
      await once(proxy, 'listening');
      const result = await run(
        executable,
        [
          join(import.meta.dirname, 'tunnel-client.mjs'),
          directory,
          mode,
          String(proxy.address().port),
          String(targetPort),
          kind,
          ...(kind === 'custom' && realpathSync(executable) !== realpathSync(process.execPath)
            ? ['--check-ownership']
            : [])
        ],
        {
          timeout: 10000,
          env: { ...process.env, NODE_EXTRA_CA_CERTS: join(directory, 'ca.pem') }
        }
      );
      assert.equal(result.stderr, '');
      assert.equal(result.stdout, 'verified ' + mode + '\n');
      assert.equal(tunnels, mode.startsWith('bypass-') ? 0 : 1);
      assert.equal(requests, ['wrong-name', 'reject', 'timeout'].includes(mode) ? 0 : 1);
    } finally {
      for (const socket of sockets) {
        socket.destroy();
      }
      proxy.close();
      target.close();
    }
  }
}

console.log(
  'PASS HTTP and HTTPS CONNECT tunnels with a custom Agent, https-proxy-agent and proxyEnv'
);
