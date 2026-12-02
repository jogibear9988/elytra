/** Run the pinned OPFS window and worker suites with separate ephemeral storage per suite. */
import { app, BrowserWindow, session } from 'firefly';
import { readFileSync, readdirSync } from 'node:fs';
import { createServer } from 'node:http';
import { join } from 'node:path';

const testRoot = process.env.ELYTRA_TEST_OPFS_WPT_ROOT;
app.setPath('userData', process.env.ELYTRA_TEST_PROFILE);
const input = join(testRoot, 'input/wpt-import');
const expected = join(testRoot, 'expected/wpt-import/fs');
const entries = readdirSync(expected)
  .filter((name) => /^FileSystem.*\.txt$/.test(name) || name === 'root-name.https.any.txt')
  .sort();
const titlePrefix = 'OPFS_WPT_RESULT ';
const reporterPath = '/resources/testharnessreport.js';
const reporter = `
add_completion_callback((tests, harness) => {
  document.title = '${titlePrefix}' + JSON.stringify({
    harness: harness.status,
    count: tests.length,
    failures: tests.filter(test => test.status !== 0).map(test => [test.name, test.message])
  });
});
`;

const routes = new Map();
for (const directory of ['fs', 'fs/resources', 'fs/script-tests']) {
  for (const name of readdirSync(join(input, directory))) {
    if (/^[A-Za-z0-9._-]+\.(?:html|js)$/.test(name)) {
      routes.set(`/${directory}/${name}`, join(input, directory, name));
    }
  }
}
for (const route of [
  '/common/gc.js',
  '/resources/testharness.js',
  reporterPath,
  '/service-workers/service-worker/resources/test-helpers.sub.js',
  '/streams/resources/recording-streams.js'
]) {
  routes.set(route, join(input, route.slice(1)));
}

const server = createServer((request, response) => {
  const route = request.url;
  const file = routes.get(route);
  if (!file) {
    response.writeHead(404).end();
    return;
  }
  response.setHeader('connection', 'close');
  response.setHeader('content-type', route.endsWith('.html') ? 'text/html' : 'text/javascript');
  const source = readFileSync(file, 'utf8');
  response.end(route === reporterPath ? source + reporter : source);
});

const contract = 'opfs-writable-contract.html';
routes.set('/' + contract, join(import.meta.dirname, contract));

async function runSuite(origin, name, route, expectedCount, index) {
  if (!Number.isSafeInteger(expectedCount) || expectedCount === 0) {
    throw Error(`Missing pinned OPFS test count for ${name}`);
  }
  if (!routes.has(route)) {
    throw Error(`Missing pinned OPFS test page ${route}`);
  }
  const storage = session.fromPartition(`opfs-wpt-${index}`);
  const window = new BrowserWindow({ show: false, webPreferences: { session: storage } });
  try {
    await window.loadURL(origin + route);
    for (let attempt = 0; attempt < 400; ++attempt) {
      const title = window.webContents.getTitle();
      if (title.startsWith(titlePrefix)) {
        const outcome = JSON.parse(title.slice(titlePrefix.length));
        console.log('OPFS_WPT_RESULT ' + JSON.stringify({ name, expectedCount, ...outcome }));
        return;
      }
      await new Promise((resolve) => setTimeout(resolve, 25));
    }
    throw Error(`OPFS WPT suite did not report completion: ${name}`);
  } finally {
    window.destroy();
  }
}

try {
  await app.whenReady();
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
  });
  const origin = `http://127.0.0.1:${server.address().port}`;
  for (const [index, name] of entries.entries()) {
    const text = readFileSync(join(expected, name), 'utf8');
    const count = Number(/^Found (\d+) tests$/m.exec(text)?.[1]);
    await runSuite(origin, name, '/fs/' + name.replace(/\.txt$/, '.html'), count, index);
  }
  await runSuite(origin, contract, '/' + contract, 6, entries.length);
  await new Promise((resolve) => server.close(resolve));
  app.quit();
} catch (error) {
  console.error(error);
  app.exit(1);
}
