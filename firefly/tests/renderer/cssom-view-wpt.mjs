/** Run the geometry patch's pinned layout and SVG WPTs through BrowserWindow. */
import { app, BrowserWindow } from 'firefly';
import { readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { join } from 'node:path';

const [, , input] = process.argv;
app.setPath('userData', process.env.XDG_CONFIG_HOME);
const suites = [
  ['001', 6, 'assertions'],
  ['002', 1, 'assertion']
];

const page = (id) => `/css/cssom-view/cssom-getBoxQuads-${id}.html`;

const prefix = 'CSSOM_VIEW_WPT_RESULT ';
const reporterPath = '/resources/testharnessreport.js';
const reporter = `
add_completion_callback((tests, harness) => {
  document.title = '${prefix}' + location.pathname + ' ' + JSON.stringify({
    harness: harness.status,
    count: tests.length,
    failures: tests.filter(test => test.status !== 0).map(test => [test.name, test.message])
  });
});
`;
const files = new Map();
for (const path of [...suites.map(([id]) => page(id)), '/resources/testharness.js', reporterPath]) {
  const source = readFileSync(join(input, path.slice(1)), 'utf8');
  files.set(path, path === reporterPath ? source + reporter : source);
}
const server = createServer((request, response) => {
  const source = files.get(request.url);
  if (source === undefined) {
    response.writeHead(404).end();
    return;
  }
  response.setHeader('connection', 'close');
  response.setHeader(
    'content-type',
    request.url.endsWith('.html') ? 'text/html' : 'text/javascript'
  );
  response.end(source);
});

async function outcome(window, route) {
  const expected = prefix + route + ' ';
  for (let attempt = 0; attempt < 400; ++attempt) {
    const title = window.webContents.getTitle();
    if (title.startsWith(expected)) {
      return JSON.parse(title.slice(expected.length));
    }
    await new Promise((resolve) => setTimeout(resolve, 25));
  }
  throw Error(`CSSOM View WPT did not report completion: ${route}`);
}

try {
  await app.whenReady();
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
  });
  const origin = 'http://127.0.0.1:' + server.address().port;
  const window = new BrowserWindow({ show: false });
  try {
    for (const [id, count, label] of suites) {
      const route = page(id);
      await window.loadURL(origin + route);
      const result = await outcome(window, route);
      if (result.harness !== 0 || result.count !== count || result.failures.length) {
        throw Error(`getBoxQuads ${id}: ${JSON.stringify(result)}`);
      }
      console.log(`PASS CSSOM View getBoxQuads ${id} (${count} ${label})`);
    }
  } finally {
    window.destroy();
  }
  await new Promise((resolve) => server.close(resolve));
  app.quit();
} catch (error) {
  console.error(error);
  app.exit(1);
}
