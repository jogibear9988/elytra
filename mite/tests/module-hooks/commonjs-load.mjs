/** Native CommonJS source replacement must agree with ESM export discovery and require.cache. */
import assert from 'node:assert/strict';
import { createRequire, registerHooks } from 'node:module';

const require = createRequire(import.meta.url);
const calls = [];
let invalidSource = true;
const handle = registerHooks({
  load(url, context, nextLoad) {
    const filename = new URL(url).pathname.split('/').pop();
    if (!filename.startsWith('cjs-hook-')) {
      return nextLoad(url, context);
    }
    const via = context.conditions.includes('require') ? 'require' : 'import';
    calls.push([filename, via]);
    if (filename === 'cjs-hook-inner.cjs') {
      assert.equal(via, 'require');
      assert.equal(context.format, undefined);
      if (typeof collectHostGarbage === 'function') {
        collectHostGarbage();
      }
      globalThis.gc?.();
      return { shortCircuit: true, format: 'commonjs', source: 'exports.changed = 42;' };
    }
    if (filename === 'cjs-hook-retry.cjs' && invalidSource) {
      invalidSource = false;
      return { shortCircuit: true, format: 'commonjs', source: 'const broken = ;' };
    }
    if (filename === 'cjs-hook-ambiguous.js') {
      assert.equal(context.format, via === 'require' ? undefined : null);
    }
    const original = nextLoad(url, context);
    const source = String(original.source).replace('original', 'changed');
    if (filename.endsWith('.mjs')) {
      return { ...original, source };
    }
    const bytes = new TextEncoder().encode('@' + source);
    return { ...original, source: bytes.subarray(1) };
  }
});

const required = require('./cjs-hook-direct.cjs');
assert.deepEqual(required, { changed: 17 });
assert.equal(require('./cjs-hook-direct.cjs'), required);
const loaded = await import('./cjs-hook-direct.cjs');
assert.equal(loaded.default, required);
assert.equal(loaded.changed, 17);
assert.equal('original' in loaded, false);

const reexport = await import('./cjs-hook-reexport.cjs');
assert.equal(reexport.changed, 42);
assert.equal(reexport.default, require('./cjs-hook-reexport.cjs'));
assert.equal(reexport.default, require('./cjs-hook-inner.cjs'));

assert.throws(() => require('./cjs-hook-retry.cjs'), SyntaxError);

assert.equal(require.cache[require.resolve('./cjs-hook-retry.cjs')], undefined);
assert.equal(require('./cjs-hook-retry.cjs').changed, 23);
assert.equal(require('./cjs-hook-ambiguous.js').changed, 12);
assert.equal((await import('./cjs-hook-ambiguous.js')).changed, 12);

const esm = require('./cjs-hook-esm.mjs');
assert.equal(esm.default, 'changed');
assert.equal((await import('./cjs-hook-esm.mjs')).default, esm.default);
handle.deregister();
assert.equal(await import('./cjs-hook-reexport.cjs'), reexport);
assert.deepEqual(calls, [
  ['cjs-hook-direct.cjs', 'require'],
  ['cjs-hook-direct.cjs', 'import'],
  ['cjs-hook-reexport.cjs', 'import'],
  ['cjs-hook-inner.cjs', 'require'],
  ['cjs-hook-retry.cjs', 'require'],
  ['cjs-hook-retry.cjs', 'require'],
  ['cjs-hook-ambiguous.js', 'require'],
  ['cjs-hook-ambiguous.js', 'import'],
  ['cjs-hook-esm.mjs', 'require']
]);
console.log('PASS CommonJS load hooks, nested reexports, shared cache and require of ESM');
