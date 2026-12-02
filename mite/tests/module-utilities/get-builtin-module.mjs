/** Exercise the synchronous builtin API from ESM without relying on require for admission. */
import assert from 'node:assert/strict';
import fs from 'node:fs';
import { getBuiltinModule } from 'node:process';
import { createRequire, registerHooks } from 'node:module';

const require = createRequire(import.meta.url);
assert.equal(getBuiltinModule, process.getBuiltinModule);
assert.equal(getBuiltinModule('process'), process);
assert.equal(getBuiltinModule('fs'), fs);
assert.equal(getBuiltinModule('node:fs'), require('node:fs'));
assert.equal(getBuiltinModule('fs/promises'), fs.promises);
assert.equal(getBuiltinModule('node:path/posix'), (await import('node:path')).default.posix);
for (const missing of [
  '',
  'node:',
  'node:node:fs',
  'not-an-elytra-builtin',
  'fs\0suffix',
  '\uD800'
]) {
  assert.equal(getBuiltinModule(missing), undefined);
}
for (const invalid of [undefined, null, 1, new String('fs'), Symbol('fs')]) {
  assert.throws(() => getBuiltinModule(invalid), { code: 'ERR_INVALID_ARG_TYPE' });
}

const replacement = {};
require.cache.fs = { exports: replacement };
const hook = registerHooks({
  resolve() {
    throw new Error('module resolution hook reached');
  }
});
try {
  assert.equal(getBuiltinModule('fs'), fs);
  assert.equal(getBuiltinModule('node:fs'), fs);
} finally {
  hook.deregister();
}
assert.equal(require('fs'), replacement);
delete require.cache.fs;
globalThis.gc?.();
assert.equal(getBuiltinModule('fs'), fs);
console.log('PASS direct builtin registry, lookup guards, cache and hook bypass');
