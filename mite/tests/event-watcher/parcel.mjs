/** Exercise the package binding with actual file changes and bounded snapshots. */
import * as assert from 'node:assert/strict';
import { mkdir, readFile, rename, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import {
  getEventsSince,
  subscribe,
  unsubscribe,
  writeSnapshot
} from '../../../tooling/code_oss/parcel-watcher-runtime.mjs';

const root = resolve('workspace');
const existing = resolve(root, 'nested', 'Grüße.txt');
const created = resolve(root, 'nested', 'new.txt');
const ignored = resolve(root, 'nested', 'ignore.txt');
const removed = resolve(root, 'nested', 'obsolete.txt');
const temporary = resolve('replacement.tmp');
const snapshot = resolve('snapshot.json');
const backend = { darwin: 'fs-events', linux: 'inotify', win32: 'windows' }[process.platform];
const options = { backend, ignorePaths: [ignored] };
await mkdir(resolve(root, 'nested'), { recursive: true });
await writeFile(existing, 'before');
await writeFile(removed, 'old');
await writeFile(temporary, 'after');
assert.equal(await writeSnapshot(root, snapshot, options), snapshot);

const events = [];

const callback = (error, batch) => {
  if (error) {
    throw error;
  }
  events.push(...batch);
};

if (backend) {
  await subscribe(root, callback, options);
} else {
  await assert.rejects(subscribe(root, callback, options), { code: 'ERR_MITE_UNSUPPORTED_API' });
}

const shape = (entries) =>
  entries.filter((event) => [existing, created, removed, ignored].includes(event.path));

function matches(entries, file, type) {
  return entries.some((event) => event.path === file && event.type === type);
}

try {
  await rename(temporary, existing);
  await writeFile(created, 'new');
  await writeFile(ignored, 'ignore');
  await rename(removed, resolve('retired.txt'));

  if (backend) {
    const deadline = Date.now() + 5000;
    while (
      Date.now() < deadline &&
      (!matches(events, existing, 'update') ||
        !matches(events, created, 'create') ||
        !matches(events, removed, 'delete'))
    ) {
      await new Promise((resolve) => setTimeout(resolve, 20));
    }
    assert.ok(matches(events, existing, 'update'));
    assert.ok(matches(events, created, 'create'));
    assert.ok(matches(events, removed, 'delete'));
    assert.ok(!events.some((event) => event.path === ignored));
  }

  assert.equal(await readFile(existing, 'utf8'), 'after');
  const changes = shape(await getEventsSince(root, snapshot, options));
  assert.deepEqual(changes.map(({ type }) => type).sort(), ['create', 'delete', 'update']);
  assert.ok(matches(changes, existing, 'update'));
  assert.ok(matches(changes, created, 'create'));
  assert.ok(matches(changes, removed, 'delete'));
} finally {
  await unsubscribe(root, callback, options);
}
const count = events.length;
await writeFile(existing, 'closed');
await new Promise((resolve) => setTimeout(resolve, 90));
assert.equal(events.length, count);
console.log('PASS workspace watcher binding mutation, snapshot, ignore and unsubscribe');
