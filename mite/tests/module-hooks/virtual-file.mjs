/** Virtual ESM keeps a local URL and relative import base without creating an on-disk file. */
import assert from 'node:assert/strict';
import fs from 'node:fs';
import { registerHooks } from 'node:module';

const generated = new URL('./generated Grüße.mjs', import.meta.url);
const missingSource = new URL('./missing-source.mjs', import.meta.url);
const observed = [];
const handle = registerHooks({
  resolve(specifier, context, nextResolve) {
    if (specifier === 'virtual:entry' || specifier === 'virtual:alias') {
      return { shortCircuit: true, url: generated.href, format: 'module' };
    }
    if (specifier === 'virtual:missing') {
      return { shortCircuit: true, url: missingSource.href };
    }
    return nextResolve(specifier, context);
  },

  load(url, context, nextLoad) {
    if (url === generated.href) {
      assert.equal(context.format, 'module');
      observed.push(url);
      return {
        shortCircuit: true,
        format: 'module',
        source: "export { default } from './value.mjs'; export const url = import.meta.url;"
      };
    }
    return nextLoad(url, context);
  }
});

const entry = await import('virtual:entry');
assert.equal(entry.default, 'esm');
assert.equal(entry.url, generated.href);
assert.equal(await import('virtual:alias'), entry);
assert.deepEqual(observed, [generated.href]);
assert.equal(fs.existsSync(generated), false);
await assert.rejects(import('virtual:missing'));
await assert.rejects(import('./no-virtual-resolution.mjs'), { code: 'ERR_MODULE_NOT_FOUND' });
handle.deregister();
console.log('PASS virtual file URLs, relative dependencies, source requirement and cache');
