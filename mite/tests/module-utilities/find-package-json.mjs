import assert from 'node:assert/strict';
import path from 'node:path';
import { createRequire, findPackageJSON, registerHooks } from 'node:module';
import { fileURLToPath } from 'node:url';

const require = createRequire(import.meta.url);
const base = fileURLToPath(import.meta.url);
const fixture = path.dirname(base);
const project = path.join(fixture, 'package.json');

const rootOf = (name) => path.join(fixture, 'node_modules', name, 'package.json');

assert.equal(require('node:module').findPackageJSON, findPackageJSON);
assert.equal(findPackageJSON('fixture-dependency/private', base), rootOf('fixture-dependency'));
assert.equal(
  findPackageJSON('@fixture/scoped/private', import.meta.url),
  rootOf('@fixture/scoped')
);
assert.equal(findPackageJSON('manifestless', import.meta.url), rootOf('manifestless'));
assert.equal(findPackageJSON('fs', import.meta.url), rootOf('fs'));
assert.equal(
  findPackageJSON('internal-self/private', new URL('./self/entry.mjs', import.meta.url)),
  path.join(fixture, 'self', 'package.json')
);
assert.equal(
  findPackageJSON('./nested/bad-source.mjs', base),
  path.join(fixture, 'nested', 'package.json')
);
assert.equal(findPackageJSON('./nested', new URL(import.meta.url)), project);
assert.equal(
  findPackageJSON('./nested/', import.meta.url),
  path.join(fixture, 'nested', 'package.json')
);
assert.equal(
  findPackageJSON(new URL('./nested/bad-source.mjs?cache=off#file', import.meta.url)),
  path.join(fixture, 'nested', 'package.json')
);
assert.equal(
  findPackageJSON(new URL('../outside/entry.mjs', import.meta.url)),
  path.join(path.dirname(fixture), 'outside', 'entry.mjs')
);

const hook = registerHooks({
  resolve() {
    throw new Error('manifest lookup must use the default resolver');
  }
});
try {
  assert.equal(
    findPackageJSON('./nested/bad-source.mjs', import.meta.url),
    path.join(fixture, 'nested', 'package.json')
  );
  assert.equal(
    findPackageJSON('fixture-dependency', import.meta.url),
    rootOf('fixture-dependency')
  );
} finally {
  hook.deregister();
}

assert.throws(() => findPackageJSON(), { code: 'ERR_MISSING_ARGS' });

assert.throws(() => findPackageJSON(Symbol('specifier'), base), { code: 'ERR_INVALID_ARG_TYPE' });

assert.throws(() => findPackageJSON('./runtime.mjs', { href: import.meta.url }), {
  code: 'ERR_INVALID_ARG_TYPE'
});

assert.throws(() => findPackageJSON('fixture-dependency'), { code: 'ERR_INVALID_URL' });

assert.throws(() => findPackageJSON('missing-fixture-package', base), {
  code: 'ERR_MODULE_NOT_FOUND'
});

assert.throws(() => findPackageJSON('./nested/missing.mjs', base), {
  code: 'ERR_MODULE_NOT_FOUND'
});

assert.throws(() => findPackageJSON('./broken/entry.mjs', base), {
  code: 'ERR_INVALID_PACKAGE_CONFIG'
});

assert.throws(() => findPackageJSON('node:fs', base), { code: 'ERR_INVALID_URL_SCHEME' });

assert.throws(() => findPackageJSON('./nested/%2Fbad-source.mjs', base), {
  code: 'ERR_INVALID_MODULE_SPECIFIER'
});

console.log('PASS package manifests for files, directories, npm roots and self references');
