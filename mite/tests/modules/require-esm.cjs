/** Compare the real synchronous ESM namespace and graph behavior from CommonJS. */
const assert = require('node:assert/strict');

async function main() {
  let jobRan = false;

  queueMicrotask(() => {
    jobRan = true;
  });

  const esm = require('sync-graph');
  assert.equal(jobRan, false);
  assert.equal(esm.read(), 1);
  assert.equal(Object.getPrototypeOf(esm), null);
  const namespace = await import('sync-graph');
  assert.equal(namespace, esm);
  assert.equal(require.cache[require.resolve('sync-graph')].exports, esm);
  esm.bump();
  assert.equal(namespace.read(), 2);

  const withDefault = require('./default.mjs');
  const original = await import('./default.mjs');
  assert.equal(withDefault.__esModule, true);
  assert.equal(Object.hasOwn(original, '__esModule'), false);
  assert.equal(Object.getPrototypeOf(withDefault), null);
  if (typeof collectHostGarbage === 'function') {
    collectHostGarbage();
  }
  original.bump();
  assert.equal(withDefault.default, 8);
  assert.equal(withDefault.default, original.default);
  const overridden = await import('./override.mjs');
  assert.equal(require('./override.mjs'), overridden['module.exports']);

  for (const file of ['./async.mjs', './async-parent.mjs']) {
    assert.throws(() => require(file), { code: 'ERR_REQUIRE_ASYNC_MODULE' });
  }
  assert.equal(globalThis.asyncBodyStarted, undefined);
  assert.equal(globalThis.sideEffectStarted, undefined);
  await import('./async-parent.mjs');
  assert.equal(globalThis.asyncBodyStarted, true);
  assert.equal(globalThis.sideEffectStarted, true);

  for (const file of ['./cycle.mjs', './mixed.cjs']) {
    assert.throws(() => require(file), { code: 'ERR_REQUIRE_CYCLE_MODULE' });

    assert.equal(require.cache[require.resolve(file)], undefined);
  }

  assert.throws(() => require('./error.mjs'), /module evaluation fixture/);

  assert.equal(require.cache[require.resolve('./error.mjs')], undefined);

  const detected = require('./detected.js');
  assert.equal(detected.value, 41);
  assert.equal(detected, await import('./detected.js'));

  const commonjs = require('./detected-commonjs.js');
  assert.equal(commonjs.mode, 'commonjs');
  assert.equal(commonjs, (await import('./detected-commonjs.js')).default);
  assert.equal((await commonjs.load()).read(), 40);

  require('./detected-lexical.js');
  assert.equal(globalThis.detectedLexicalValue, 41);
  require('./detected-meta.js');
  assert.match(globalThis.detectedMetaURL, /\/detected-meta\.js$/);

  assert.throws(() => require('./detected-await.js'), { code: 'ERR_REQUIRE_ASYNC_MODULE' });

  assert.equal(globalThis.detectedAwaitBody, undefined);
  await import('./detected-await.js');
  assert.equal(globalThis.detectedAwaitBody, true);

  for (const file of ['./detected-invalid.js', './typed-commonjs/main.js']) {
    assert.throws(() => require(file), SyntaxError);

    assert.equal(require.cache[require.resolve(file)], undefined);
  }

  require('./typed-esm/main.js');
  assert.equal(globalThis.typedType, 'undefined');

  await new Promise((resolve) => setImmediate(resolve));
  console.log('PASS synchronous ESM, live namespace, package conditions and graph refusals');
}

main().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
