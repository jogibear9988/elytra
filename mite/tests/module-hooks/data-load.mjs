/** Data modules retain their URL, MIME format and JSON import attributes through source hooks. */
import assert from 'node:assert/strict';
import { registerHooks } from 'node:module';

const jsURL =
  'data:text/javascript,' +
  encodeURIComponent("export default 'original'; export const url = import.meta.url;");
const jsonURL = 'data:application/json;base64,eyJ2YWx1ZSI6MX0=';
const loaded = [];
const handle = registerHooks({
  resolve(specifier, context, nextResolve) {
    const resolved = nextResolve(specifier, context);
    return specifier === jsonURL ? { ...resolved, format: 'json' } : resolved;
  },

  load(url, context, nextLoad) {
    if (url === jsURL) {
      assert.equal(context.format, undefined);
      const value = nextLoad(url, context);
      assert.equal(value.format, 'module');
      loaded.push(value.format);
      return { ...value, source: String(value.source).replace('original', 'transformed') };
    }
    if (url === jsonURL) {
      assert.equal(context.format, 'json');
      assert.deepEqual({ ...context.importAttributes }, { type: 'json' });
      const value = nextLoad(url);
      assert.equal(JSON.parse(String(value.source)).value, 1);
      const bytes = new TextEncoder().encode('!{"value":9}');
      loaded.push(context.format);
      return { ...value, source: new DataView(bytes.buffer, 1) };
    }
    return nextLoad(url, context);
  }
});
const js = await import(jsURL);
const json = await import(jsonURL, { with: { type: 'json' } });
handle.deregister();
assert.equal(js.default, 'transformed');
assert.equal(js.url, jsURL);
assert.equal(json.default.value, 9);
assert.equal(await import(jsURL), js);
assert.equal(await import(jsonURL, { with: { type: 'json' } }), json);
assert.deepEqual(loaded, ['module', 'json']);
assert.equal((await import(jsURL + '#fresh')).default, 'original');
console.log('PASS data hooks preserve MIME, import attributes, byte offsets and module identity');
