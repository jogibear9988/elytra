/** Exercise a fixed loopback destination through real HTTP and HTTPS CONNECT proxies. */
import assert from 'node:assert/strict';
import { execFile } from 'node:child_process';
import { once } from 'node:events';
import { readFileSync } from 'node:fs';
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

const cases = [false, true].flatMap((usePackage) => [
  ['http', () => createHttpServer(), usePackage],
  ['https', () => createHttpsServer(credentials), usePackage],
  ['wrong-name', () => createHttpsServer(credentials), usePackage]
]);

for (const executable of executables) {
  for (const [mode, createProxy, usePackage] of cases) {
    const sockets = new Set();
    let tunnels = 0;
    let requests = 0;
    const target = createHttpsServer(credentials, (request, response) => {
      assert.equal(request.socket.servername, 'target.elytra.test');
      assert.equal(request.url, '/through-tunnel');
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
        tunnels++;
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
          ...(usePackage ? ['--proxy-package'] : []),
          ...(!usePackage && executable === mite ? ['--check-ownership'] : [])
        ],
        { timeout: 10000 }
      );
      assert.equal(result.stderr, '');
      assert.equal(result.stdout, 'verified ' + mode + '\n');
      assert.equal(tunnels, 1);
      assert.equal(requests, mode === 'wrong-name' ? 0 : 1);
    } finally {
      for (const socket of sockets) {
        socket.destroy();
      }
      proxy.close();
      target.close();
    }
  }
}

console.log('PASS HTTP and HTTPS CONNECT tunnels with a custom Agent and https-proxy-agent');
