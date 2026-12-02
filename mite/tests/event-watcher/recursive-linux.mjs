/** Verify Linux recursively acquires and drops whole inotify subtrees. */
import assert from 'node:assert/strict';
import { appendFileSync, mkdirSync, renameSync, watch, writeFileSync } from 'node:fs';

if (process.platform !== 'linux') {
  console.log('SKIP Linux directory movement requires native Linux');
} else {
  mkdirSync('watched');
  mkdirSync('outside/nested', { recursive: true });
  writeFileSync('outside/nested/file.txt', 'before');

  const events = new Set();
  const watcher = watch('watched', { recursive: true, encoding: 'buffer' }, (_kind, name) => {
    if (name) {
      if (process.versions.mite) {
        assert.ok(Buffer.isBuffer(name));
      }
      events.add(name.toString());
    }
  });

  async function observed(name) {
    const end = Date.now() + 2000;
    while (!events.delete(name) && Date.now() < end) {
      await new Promise((resolve) => setTimeout(resolve, 10));
    }
    assert.ok(Date.now() < end, 'Missing recursive inotify event: ' + name);
  }

  try {
    renameSync('outside', 'watched/moved');
    await observed('moved');
    appendFileSync('watched/moved/nested/file.txt', 'inside');
    await observed('moved/nested/file.txt');

    renameSync('watched/moved', 'watched/renamed');
    await observed('renamed');
    appendFileSync('watched/renamed/nested/file.txt', 'renamed');
    await observed('renamed/nested/file.txt');

    renameSync('watched/renamed', 'outside');
    await observed('renamed');
    await new Promise((resolve) => setTimeout(resolve, 50));
    events.clear();
    appendFileSync('outside/nested/file.txt', 'outside');
    writeFileSync('watched/owned.txt', 'owned');
    await observed('owned.txt');
    assert.ok(!events.has('renamed/nested/file.txt'));
    assert.ok(!events.has('moved/nested/file.txt'));
  } finally {
    watcher.close();
  }
  console.log('PASS Linux watches track inward, internal and outward subtree moves');
}
