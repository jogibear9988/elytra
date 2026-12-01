/** A fixed loopback proxy records forwarding and CONNECT while origins serve real HTTP(S). */
import assert from 'node:assert/strict';
import { execFile } from 'node:child_process';
import { once } from 'node:events';
import { readFileSync } from 'node:fs';
import { createServer, request } from 'node:http';
import { createServer as createTlsServer } from 'node:https';
import { createConnection } from 'node:net';
import { join } from 'node:path';
import { promisify } from 'node:util';

const [node, mite, directory] = process.argv.slice(2);
const run = promisify(execFile);
const credentials = {
  key: readFileSync(join(directory, 'server-key.pem')),
  cert: readFileSync(join(directory, 'server.pem'))
};
const expectedAuth = 'Basic ' + Buffer.from('fixture:proxy@secret').toString('base64');

for (const executable of [node, mite]) {
  for (const mode of ['api', 'environment', 'flag', 'inactive']) {
    const sockets = new Set();
    const seen = [];

    const origin = (incoming, outgoing) => {
      assert.equal(incoming.headers['proxy-authorization'], undefined);
      outgoing.setHeader('connection', 'close');
      if (incoming.url === '/redirect-entry') {
        outgoing.writeHead(302, {
          Location: 'https://127.0.0.1:' + secure.address().port + '/redirect-final'
        });
        outgoing.end();
        return;
      }
      outgoing.end(incoming.url.slice(1));
    };

    const insecure = createServer(origin);
    const secure = createTlsServer(credentials, origin);
    const proxy = createServer((incoming, outgoing) => {
      const target = new URL(incoming.url);
      const port = insecure.address().port;
      assert.equal(target.host, '127.0.0.1:' + port);
      assert.equal(incoming.headers['proxy-authorization'], expectedAuth);
      seen.push('forward:' + target.pathname.slice(1));
      const upstream = request(
        { host: '127.0.0.1', port, path: target.pathname, agent: false },
        (response) => response.pipe(outgoing)
      );
      incoming.pipe(upstream);
    });
    try {
      for (const server of [insecure, secure, proxy]) {
        server.on('connection', (socket) => {
          sockets.add(socket);

          socket.once('close', () => sockets.delete(socket));
        });

        server.listen(0, '127.0.0.1');
        await once(server, 'listening');
      }
      const httpPort = insecure.address().port;
      const httpsPort = secure.address().port;
      const proxyPort = proxy.address().port;

      proxy.on('connect', (incoming, outgoing, head) => {
        assert.equal(incoming.headers['proxy-authorization'], expectedAuth);
        assert.equal(head.length, 0);
        const port = incoming.url === '127.0.0.1:' + httpPort ? httpPort : httpsPort;
        assert.equal(incoming.url, '127.0.0.1:' + port);
        seen.push(port === httpPort ? 'tunnel:http' : 'tunnel:https');

        const upstream = createConnection({ host: '127.0.0.1', port });
        sockets.add(upstream);

        upstream.once('close', () => sockets.delete(upstream));

        upstream.once('error', () => outgoing.destroy());

        outgoing.once('error', () => upstream.destroy());

        upstream.once('connect', () => {
          outgoing.write('HTTP/1.1 200 Connection Established\r\n\r\n');
          outgoing.pipe(upstream).pipe(outgoing);
        });
      });

      const env = { ...process.env, NODE_EXTRA_CA_CERTS: join(directory, 'ca.pem') };
      for (const key of Object.keys(env)) {
        if (
          ['HTTP_PROXY', 'HTTPS_PROXY', 'NO_PROXY', 'NODE_USE_ENV_PROXY', 'NODE_OPTIONS'].includes(
            key.toUpperCase()
          )
        ) {
          delete env[key];
        }
      }
      if (mode !== 'api') {
        env.HTTP_PROXY = env.HTTPS_PROXY = 'http://fixture:proxy%40secret@127.0.0.1:' + proxyPort;
      }
      if (mode === 'environment') {
        env.NODE_USE_ENV_PROXY = '1';
      }
      const result = await run(
        executable,
        [
          ...(mode === 'flag' ? ['--use-env-proxy'] : []),
          join(import.meta.dirname, 'global-client.mjs'),
          mode,
          String(proxyPort),
          String(httpPort),
          String(httpsPort)
        ],
        { env, timeout: 12000 }
      );
      assert.equal(result.stdout, 'verified ' + mode + '\n');
      assert.equal(result.stderr, '');
      const expected =
        mode === 'api'
          ? [
              'forward:module-forward',
              'tunnel:http',
              'tunnel:https',
              'tunnel:http',
              'tunnel:http',
              'tunnel:https'
            ]
          : mode === 'inactive'
            ? []
            : ['forward:startup-module-http', 'tunnel:http', 'tunnel:https', 'tunnel:https'];
      assert.deepEqual(seen, expected);
    } finally {
      for (const socket of sockets) {
        socket.destroy();
      }
      proxy.close();
      insecure.close();
      secure.close();
    }
  }
}

console.log('PASS global Agent restoration, Fetch CONNECT and startup opt-in');
