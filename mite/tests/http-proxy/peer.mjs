/** Forward to one fixed loopback origin and inspect the request seen by each hop. */
import assert from 'node:assert/strict';
import { execFile } from 'node:child_process';
import { once } from 'node:events';
import { readFileSync, realpathSync } from 'node:fs';
import { createServer, request } from 'node:http';
import { createServer as createHttpsServer } from 'node:https';
import { join } from 'node:path';
import { promisify } from 'node:util';

const [node, mite, directory] = process.argv.slice(2);
const run = promisify(execFile);
const credentials = {
  key: readFileSync(join(directory, 'server-key.pem')),
  cert: readFileSync(join(directory, 'server.pem'))
};
const expectedPath = '/a%2fb?next=%2F';
const expectedAuth = 'Basic ' + Buffer.from('fixture:proxy@secret').toString('base64');

for (const executable of [node, mite]) {
  for (const mode of ['http', 'https', 'bypass', 'untrusted']) {
    let forwarded = 0;
    let received = 0;
    const origin = createServer((incoming, outgoing) => {
      received++;
      assert.equal(incoming.method, 'PUT');
      assert.equal(incoming.url, expectedPath);
      assert.equal(incoming.headers.authorization, 'Bearer origin-only');
      assert.equal(incoming.headers['proxy-authorization'], undefined);
      assert.equal(incoming.headers['proxy-connection'], undefined);
      outgoing.writeHead(201);
      incoming.pipe(outgoing);
    });

    const forward = (incoming, outgoing) => {
      forwarded++;
      const port = origin.address().port;
      const authority = '127.0.0.1:' + port;
      assert.equal(incoming.url, 'http://' + authority + expectedPath);
      assert.equal(incoming.headers.host, authority);
      assert.equal(incoming.headers['proxy-authorization'], expectedAuth);
      assert.equal(incoming.headers['proxy-connection'], 'close');
      const headers = { ...incoming.headers };
      delete headers['proxy-authorization'];
      delete headers['proxy-connection'];

      const upstream = request(
        {
          host: '127.0.0.1',
          port,
          path: expectedPath,
          method: incoming.method,
          headers,
          agent: false
        },
        (response) => {
          outgoing.writeHead(response.statusCode, response.headers);
          response.pipe(outgoing);
        }
      );
      incoming.pipe(upstream);
    };

    const proxy = ['https', 'untrusted'].includes(mode)
      ? createHttpsServer(credentials, forward)
      : createServer(forward);
    try {
      origin.listen(0, '127.0.0.1');
      proxy.listen(0, '127.0.0.1');
      await Promise.all([once(origin, 'listening'), once(proxy, 'listening')]);
      const env = { ...process.env };
      delete env.NODE_EXTRA_CA_CERTS;
      if (mode === 'https') {
        env.NODE_EXTRA_CA_CERTS = join(directory, 'ca.pem');
      }
      const result = await run(
        executable,
        [
          join(import.meta.dirname, 'client.mjs'),
          mode,
          String(proxy.address().port),
          String(origin.address().port),
          ...(realpathSync(executable) !== realpathSync(node) ? ['--native-policy'] : [])
        ],
        { env, timeout: 10000 }
      );
      assert.equal(result.stdout, 'verified ' + mode + '\n');
      assert.equal(result.stderr, '');
      assert.equal(forwarded, ['http', 'https'].includes(mode) ? 1 : 0);
      assert.equal(received, mode === 'untrusted' ? 0 : 1);
    } finally {
      proxy.close();
      origin.close();
      proxy.closeAllConnections();
      origin.closeAllConnections();
    }
  }
}

console.log('PASS HTTP forward proxies, bypass and HTTPS proxy trust');
