/** Genuine uv_fs_poll callback/handle lifetime across explicit embedded LibJS collection. */
import fs from 'node:fs';
if (
  typeof globalThis.collectHostGarbage !== 'function' ||
  typeof globalThis.collectHostGarbageAtIdle !== 'function'
) {
  throw Error('Require actual embedded collector host');
}

function check(value, message) {
  if (!value) {
    throw Error(message);
  }
}

const turn = () => new Promise((resolve) => setTimeout(resolve, 10));

const file = 'gc-poll.txt';
const staged = 'gc-poll-next.txt';

function replaceWatchedFile(contents) {
  // A poll sees the old or the complete new file, never the transient size from O_TRUNC.
  fs.writeFileSync(staged, contents);
  fs.renameSync(staged, file);
}

const deadline = setTimeout(() => {
  throw Error('Native stat watcher GC probe timed out');
}, 4000);

function install() {
  const marker = { alive: 'owned callback payload' };
  let confirmMissing;
  let confirmBaseline;
  let finish;
  const missing = new Promise((resolve) => (confirmMissing = resolve));
  const baseline = new Promise((resolve) => (confirmBaseline = resolve));
  const completed = new Promise((resolve) => (finish = resolve));
  let changes = 0;

  const listener = (curr, prev) => {
    check(
      marker.alive === 'owned callback payload',
      'Actual native event retains callback closure'
    );
    changes++;
    if (changes === 1) {
      check(curr.ino === 0 && prev.ino === 0, 'Initial poll observes the missing path');
      confirmMissing();
      return;
    }
    if (changes === 2) {
      check(
        curr.isFile() && curr.size === 8 && prev.ino === 0,
        'Native poll confirms the baseline'
      );
      confirmBaseline();
      return;
    }
    check(
      changes === 3 && curr.size === 14 && prev.size === 8,
      'Replacement delivers the complete current and previous stats'
    );
    fs.unwatchFile(file, listener);
    // The native callback is currently executing. Closing and collecting here
    // must preserve its arguments/frame until the native dispatch has unwound.
    collectHostGarbage();
    check(curr.isFile() && prev.isFile(), 'Stats remain alive during reentrant unwatch/GC');
    finish();
  };

  const watcher = fs.watchFile(file, { interval: 20 }, listener);
  return {
    callback: new WeakRef(listener),
    watcher: new WeakRef(watcher),
    missing,
    baseline,
    completed
  };
}

const installed = install();
// End the WeakRef constructor keep-alive job before the first native collection.
await turn();
collectHostGarbage();

function checkActive(phase) {
  check(
    typeof phase.callback.deref() === 'function' && phase.watcher.deref() !== undefined,
    'Registered callback/watcher rooted without application references'
  );
}

checkActive(installed);
await installed.missing;
replaceWatchedFile('baseline');
await installed.baseline;
replaceWatchedFile('native-changed');
await installed.completed;
// Do not dereference between collections: an await frame may retain the result
// of the preceding WeakRef inspection until that frame resumes. Observe once,
// after independent collection turns, as in the existing native I/O GC probes.
for (let attempt = 0; attempt < 12; attempt++) {
  await turn();
  // Collect after native dispatch frames unwind: Windows conservatively scans
  // those stacks, where an expired callback slot is not application ownership.
  await collectHostGarbageAtIdle();
}
check(
  installed.callback.deref() === undefined && installed.watcher.deref() === undefined,
  'Unwatch/uv_close releases callback and watcher roots'
);
clearTimeout(deadline);
console.log(
  'PASS actual native stat watcher active roots, callback unwatch/GC reentry and final reclamation'
);
