/** Existing application assets can be translated to ESM without changing their URL. */
import assert from 'node:assert/strict';
import { registerHooks } from 'node:module';

const observed = [];
const handle = registerHooks({
  resolve(specifier, context, nextResolve) {
    const result = nextResolve(specifier, context);
    if (specifier === './source-hinted.settings') {
      return { ...result, format: 'text-settings' };
    }
    return result;
  },

  load(url, context, nextLoad) {
    const filename = new URL(url).pathname.split('/').pop();
    if (filename === 'source-value.settings' || filename === 'source-hinted.settings') {
      const provided = filename === 'source-hinted.settings';
      assert.equal(context.format, provided ? 'text-settings' : undefined);
      const result = provided ? nextLoad(url) : nextLoad(url, { format: 'text-settings' });
      assert.equal(result.format, 'text-settings');
      observed.push(filename);
      const label = String(result.source).trim();
      return {
        format: 'module',
        source: `export default ${JSON.stringify(label)}; export const url = import.meta.url;`
      };
    }
    if (filename === 'source-short.settings') {
      return { shortCircuit: true, format: 'module', source: 'export default 42;' };
    }
    return nextLoad(url, context);
  }
});
const graph = await import('./source-graph.mjs');
const hinted = await import('./source-hinted.settings');
assert.equal(graph.default, 'main settings');
assert.equal(graph.url, new URL('./source-value.settings', import.meta.url).href);
assert.equal(hinted.default, 'other settings');
assert.equal((await import('./source-short.settings')).default, 42);
assert.deepEqual(observed, ['source-value.settings', 'source-hinted.settings']);
await assert.rejects(import('./source-unhandled.settings'), { code: 'ERR_UNKNOWN_FILE_EXTENSION' });
handle.deregister();
assert.equal(await import('./source-hinted.settings'), hinted);
await assert.rejects(import('./source-hinted.settings?fresh'), {
  code: 'ERR_UNKNOWN_FILE_EXTENSION'
});
console.log('PASS custom file extensions, resolve hints, static edges and cache');
