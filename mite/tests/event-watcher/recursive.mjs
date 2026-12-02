/** Genuine native recursive backend only on the platforms admitted by Mite. */
import fs from 'node:fs';
import path from 'node:path';
if (process.platform !== 'darwin' && process.platform !== 'win32') {
  console.log('SKIP native recursive watcher fixture on this platform');
} else {
  fs.mkdirSync('recursive/nested', { recursive: true });
  fs.writeFileSync('recursive/nested/child.txt', 'baseline');
  fs.writeFileSync('recursive/nested/replaced.txt', 'before');
  fs.writeFileSync('recursive/nested/staging.tmp', 'after');
  const observed = new Set();
  const watcher = fs.watch('recursive', { recursive: true, persistent: false }, (kind, name) => {
    if (kind !== 'change' && kind !== 'rename') {
      throw Error('Invalid recursive event');
    }
    if (name !== null) {
      observed.add(name.split(path.sep).join('/'));
    }
  });

  watcher.on('error', (error) => {
    throw error;
  });

  try {
    fs.appendFileSync('recursive/nested/child.txt', '-changed');
    fs.renameSync('recursive/nested/staging.tmp', 'recursive/nested/replaced.txt');
    const deadline = Date.now() + 3500;
    while (
      (!observed.has('nested/child.txt') || !observed.has('nested/replaced.txt')) &&
      Date.now() < deadline
    ) {
      await new Promise((resolve) => setTimeout(resolve, 5));
    }
    if (!observed.has('nested/child.txt') || !observed.has('nested/replaced.txt')) {
      throw Error(
        'Actual nested events for a write and atomic replacement were not both delivered'
      );
    }
    if (fs.readFileSync('recursive/nested/replaced.txt', 'utf8') !== 'after') {
      throw Error('Atomic replacement changed the existing watched file incorrectly');
    }
    console.log('PASS native recursive write and atomic replacement with relative filenames');
  } finally {
    watcher.close();
  }
}
