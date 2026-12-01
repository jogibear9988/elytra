/** Run Ladybird's imported cross-primitive OPFS suite in the real renderer. */
import { BrowserWindow, session } from 'firefly';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';

const suite = 'FileSystemFileHandle-cross-primitive-locking.https.tentative.worker';
const page = `/fs/${suite}.html`;
const titlePrefix = 'OPFS_WPT_RESULT ';
const reporterPath = '/resources/testharnessreport.js';
const reporter = `
add_completion_callback((tests, harness) => {
  const failures = tests.filter(test => test.status !== 0);
  document.title = '${titlePrefix}' + JSON.stringify({
    harness: harness.status,
    count: tests.length,
    failed: failures.length,
    firstFailure: failures[0]?.name,
  });
});
`;

export function loadWorkerWpt(root) {
  const expected = readFileSync(join(root, 'expected/wpt-import/fs', suite + '.txt'), 'utf8');
  const count = Number(/^Found (\d+) tests$/m.exec(expected)?.[1]);
  if (!Number.isSafeInteger(count) || count === 0) {
    throw Error('Ladybird is missing the expected OPFS worker test count');
  }

  // Serve only the pinned test input and the scripts it imports.
  const routes = new Map(
    [
      page,
      `/fs/${suite}.js`,
      '/fs/resources/sandboxed-fs-test-helpers.js',
      '/fs/resources/test-helpers.js',
      '/resources/testharness.js',
      reporterPath
    ].map((route) => {
      const fixture = readFileSync(join(root, 'input/wpt-import', route.slice(1)), 'utf8');
      return [route, fixture + (route === reporterPath ? reporter : '')];
    })
  );
  return { routes, count };
}

export async function checkWorkerWpt(base, count) {
  const partition = session.fromPartition('file-access-worker-wpt');
  const window = new BrowserWindow({ show: false, webPreferences: { session: partition } });
  try {
    await window.loadURL(base + page);
    for (let attempt = 0; attempt < 400; ++attempt) {
      const title = window.webContents.getTitle();
      if (title.startsWith(titlePrefix)) {
        const result = JSON.parse(title.slice(titlePrefix.length));
        if (result.harness !== 0 || result.failed !== 0 || result.count !== count) {
          throw Error('Unexpected OPFS worker WPT outcome ' + JSON.stringify(result));
        }
        console.log(`PASS ${count} imported OPFS worker WPT cases`);
        return;
      }
      await new Promise((resolve) => setTimeout(resolve, 25));
    }
    throw Error('OPFS worker WPT suite did not report completion');
  } finally {
    window.destroy();
  }
}
