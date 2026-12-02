import assert from 'node:assert/strict';
import fs, { readFile, readFileSync } from 'node:fs';
import { createRequire, syncBuiltinESMExports } from 'node:module';

const require = createRequire(import.meta.url);
assert.equal(require('node:module').syncBuiltinESMExports, syncBuiltinESMExports);
assert.equal(require('node:fs'), fs);
const original = Object.getOwnPropertyDescriptors(fs);
const prototype = Object.getPrototypeOf(fs);

const replacement = () => 'patched';

let getterCalls = 0;

try {
  assert.equal(readFile, original.readFile.value);
  Object.defineProperty(fs, 'readFile', {
    configurable: true,

    get() {
      assert.equal(this, fs);
      getterCalls++;
      globalThis.gc?.();
      return replacement;
    }
  });
  delete fs.readFileSync;
  Object.setPrototypeOf(
    fs,
    Object.create(prototype, {
      readFileSync: { value: 'inherited' }
    })
  );
  fs.addedForSync = replacement;

  assert.equal(readFile, original.readFile.value);
  assert.equal(readFileSync, original.readFileSync.value);
  assert.equal(syncBuiltinESMExports(), undefined);
  assert.equal(getterCalls, 1);
  assert.equal(readFile(), 'patched');
  assert.equal(readFileSync, undefined);

  const namespace = await import('node:fs');
  assert.equal(namespace.default, fs);
  assert.equal(namespace.readFile, replacement);
  assert.equal('readFileSync' in namespace, true);
  assert.equal('addedForSync' in namespace, false);

  const sentinel = new Error('export getter');
  Object.defineProperty(fs, 'readFile', {
    get() {
      throw sentinel;
    }
  });

  assert.throws(syncBuiltinESMExports, (error) => error === sentinel);
} finally {
  Object.setPrototypeOf(fs, prototype);
  delete fs.addedForSync;
  Object.defineProperties(fs, original);
  syncBuiltinESMExports();
}
assert.equal(readFile, original.readFile.value);
assert.equal(readFileSync, original.readFileSync.value);

// Loading a builtin after the first refresh still uses its current CommonJS object.
const path = require('node:path');
const join = path.join;
try {
  path.join = replacement;
  const namespace = await import('node:path');
  assert.equal(namespace.join, replacement);
  assert.equal(namespace.default, path);
} finally {
  path.join = join;
  syncBuiltinESMExports();
}
console.log('PASS builtin ESM live bindings, fixed exports, getters and late import');
