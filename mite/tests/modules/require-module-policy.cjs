/** Compare the loader flag with real paths, hooks, workers and forked runtimes. */
const assert = require('node:assert/strict');
const path = require('node:path');
const { fork } = require('node:child_process');
const { registerHooks } = require('node:module');
const { Worker } = require('node:worker_threads');

async function fromChild(child) {
  const message = new Promise((resolve, reject) => {
    child.once('message', resolve);
    child.once('error', reject);
  });
  const exit = new Promise((resolve) => child.once('exit', resolve));
  const result = await message;
  assert.equal(await exit, 0);
  return result;
}

async function main() {
  const enabled = process.argv[2] === 'enabled';
  assert.equal(process.features.require_module, enabled);
  assert.equal((await import('node:process')).features, process.features);
  assert.equal(Object.getOwnPropertyDescriptor(process, 'features').writable, false);
  assert.equal(Object.getOwnPropertyDescriptor(process.features, 'require_module').set, undefined);

  const observed = [];
  const hooks = registerHooks({
    resolve(specifier, context, nextResolve) {
      if (specifier === 'sync-graph') {
        observed.push(context.conditions.includes('module-sync'));
      }
      return nextResolve(specifier, context);
    }
  });
  try {
    assert.equal(require.resolve('sync-graph').endsWith(enabled ? 'a.js' : 'wrong.cjs'), true);
    assert.equal(
      (await import('sync-graph')).path ?? 'synchronous',
      enabled ? 'synchronous' : 'fallback'
    );
  } finally {
    hooks.deregister();
  }
  assert.deepEqual(observed, [enabled, enabled]);
  assert.equal(require('sync-graph').path ?? 'synchronous', enabled ? 'synchronous' : 'fallback');
  if (enabled) {
    assert.equal(require('./default.mjs').default, 7);
  } else {
    assert.throws(() => require('./default.mjs'), { code: 'ERR_REQUIRE_ESM' });

    assert.throws(() => require('./typed-esm/main.js'), { code: 'ERR_REQUIRE_ESM' });

    assert.throws(() => require('./detected.js'), SyntaxError);

    assert.throws(() => require('./extensionless-esm'), SyntaxError);

    assert.equal((await import('./default.mjs')).default, 7);

    assert.throws(() => require('./default.mjs'), { code: 'ERR_REQUIRE_ESM' });
  }

  const child = path.join(__dirname, 'require-module-child.cjs');
  const flag = '--no-experimental-require-module';
  for (const [options, mode] of [
    [{}, enabled],
    [{ execArgv: [] }, true],
    [{ execArgv: [flag] }, false]
  ]) {
    const expected = [mode, mode ? 7 : 'ERR_REQUIRE_ESM'];
    assert.deepEqual(await fromChild(new Worker(child, options)), expected);
    assert.deepEqual(await fromChild(fork(child, [], { ...options, silent: true })), expected);
  }
  console.log('PASS require module feature, loader conditions, workers and forks');
}

main().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
