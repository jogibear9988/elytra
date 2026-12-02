/** JSON hooks share an unqualified resource with require.cache and isolate URL variants. */
import assert from 'node:assert/strict';
import { createRequire, registerHooks } from 'node:module';

const require = createRequire(import.meta.url);
const attributes = { with: { type: 'json' } };
const calls = [];
const handle = registerHooks({
  load(url, context, nextLoad) {
    const file = new URL(url);
    const filename = file.pathname.split('/').pop();
    if (!filename.startsWith('json-hook-')) {
      return nextLoad(url, context);
    }
    const via = context.conditions.includes('require') ? 'require' : 'import';
    assert.equal(context.format, 'json');
    if (via === 'import') {
      assert.deepEqual({ ...context.importAttributes }, { type: 'json' });
    }
    calls.push([filename, file.search, via]);
    if (filename === 'json-hook-import.json') {
      return { shortCircuit: true, format: 'json', source: '\ufeff{"value":3}' };
    }
    const result = nextLoad(url, context);
    assert.equal(JSON.parse(String(result.source)).value, 1);
    const bytes = new TextEncoder().encode('!{"value":' + (via === 'require' ? '2' : '3') + '}');
    return { ...result, source: new DataView(bytes.buffer, 1) };
  }
});

const required = require('./json-hook-require.json');
assert.deepEqual(required, { value: 2 });
const loaded = await import('./json-hook-require.json', attributes);
assert.equal(loaded.default, required);

const shortCircuit = await import('./json-hook-import.json', attributes);
assert.deepEqual(shortCircuit.default, { value: 3 });
assert.equal(require('./json-hook-import.json'), shortCircuit.default);

const variant = await import('./json-hook-query.json?variant=1', attributes);
assert.deepEqual(variant.default, { value: 3 });
assert.deepEqual(require('./json-hook-query.json'), { value: 2 });
assert.equal(await import('./json-hook-query.json?variant=1', attributes), variant);
handle.deregister();

assert.deepEqual(calls, [
  ['json-hook-require.json', '', 'require'],
  ['json-hook-require.json', '', 'import'],
  ['json-hook-import.json', '', 'import'],
  ['json-hook-query.json', '?variant=1', 'import'],
  ['json-hook-query.json', '', 'require']
]);
assert.deepEqual((await import('./json-hook-query.json?variant=2', attributes)).default, {
  value: 1
});
await assert.rejects(import('./json-hook-query.json'), { code: 'ERR_IMPORT_ATTRIBUTE_MISSING' });
console.log('PASS JSON load hooks, shared require cache and independent URL identities');
