/** Observe descriptor identity, byte delivery and liveness through real stdin. */
import assert from 'node:assert/strict';
import { readSync } from 'node:fs';
import { createRequire } from 'node:module';
import exportedProcess, { stdin } from 'node:process';

assert.equal(stdin, process.stdin);
assert.equal(stdin, exportedProcess.stdin);
assert.equal(stdin, createRequire(import.meta.url)('node:process').stdin);
assert.equal(stdin.fd, 0);

switch (process.argv[2]) {
  case 'tty':
    assert.equal(stdin.isTTY, true);
  // Fall through and mirror the actual terminal input.
  case 'mirror':
    for await (const chunk of stdin) {
      await new Promise((resolve, reject) => {
        process.stdout.write(chunk, (error) => (error ? reject(error) : resolve()));
      });
    }
    break;

  case 'idle':
    // Merely importing stdin must not keep a waiting pipe alive.
    break;

  case 'pause':
    stdin.on('data', () => assert.fail('Unexpected input while waiting to pause'));
    setTimeout(() => {
      stdin.pause();
      process.stdout.write('paused\n');
    }, 20);
    break;

  case 'resume':
    stdin.on('data', (chunk) => process.stdout.write(chunk));
    stdin.pause();
    setTimeout(() => stdin.resume(), 20);
    break;

  case 'destroy': {
    // Mite retires the stream while the original inherited descriptor stays borrowed.
    stdin.destroy();
    const bytes = Buffer.alloc(3);
    assert.equal(readSync(0, bytes, 0, bytes.length, null), bytes.length);
    assert.equal(bytes.toString(), 'raw');
    break;
  }
}
