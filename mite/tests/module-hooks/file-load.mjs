/** Real static and dynamic ESM loads with source replacements and canonical caching. */
import assert from 'node:assert/strict';
import { registerHooks } from 'node:module';

const observed = [];
const inner = registerHooks({
  load(url, context, nextLoad) {
    if (new URL(url).pathname.endsWith('/load-target.mjs')) {
      assert.equal(context.format, 'module');
      assert.deepEqual({ ...context.importAttributes }, {});
      assert.ok(context.conditions.includes('import'));
      observed.push('inner');
      const original = nextLoad(url);
      return { ...original, source: String(original.source).replace('original', 'inner') };
    }
    return nextLoad(url, context);
  }
});
const outer = registerHooks({
  load(url, context, nextLoad) {
    const filename = new URL(url).pathname;
    if (filename.endsWith('/load-target.mjs')) {
      observed.push('outer');
      const original = nextLoad(url, context);
      // Supply a view offset from the buffer's start. The sentinel byte is invalid JS.
      const bytes = new TextEncoder().encode(
        '@' + String(original.source).replace('inner', 'outer')
      );
      return { ...original, source: bytes.subarray(1) };
    }
    if (filename.endsWith('/load-entry.mjs')) {
      observed.push('entry');
      if (typeof collectHostGarbage === 'function') {
        collectHostGarbage();
      }
      globalThis.gc?.();
      return {
        shortCircuit: true,
        format: 'module',
        source: "export { value } from './load-target.mjs'; export const url = import.meta.url;"
      };
    }
    return nextLoad(url, context);
  }
});

const entry = await import('./load-entry.mjs');
assert.equal(entry.value, 'outer');
assert.match(entry.url, /\/load-entry\.mjs$/);
assert.deepEqual(observed, ['entry', 'outer', 'inner']);
outer.deregister();
inner.deregister();
assert.equal(await import('./load-entry.mjs'), entry);
assert.equal((await import('./load-target.mjs')).value, 'outer');
assert.equal((await import('./load-target.mjs?uncached')).value, 'original');
assert.deepEqual(observed, ['entry', 'outer', 'inner']);
console.log('PASS synchronous file-load chains, static edges, byte views and canonical cache');
