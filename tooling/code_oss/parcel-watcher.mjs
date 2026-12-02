/** Select the owned Parcel binding for a staged Mite application. */
import fs from 'node:fs';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { transformSync } from '../runtime-js/node_modules/esbuild/lib/main.js';

const name = '@parcel/watcher';
const version = '2.5.6';
const sourceSha256 = '7028a46ab84bc5b0effeb7b6781b1f1375f1762c18de089b74a3d9f8cc742224';
const packageSha256 = '287b0a3346201d109888d06361d94c1284e8aba7251459a3edcbb3c503adb7ba';
const wrapperSha256 = 'aff6fa51c1a1d8bd792a0f082b98200bac568def3e5c1442ada78c915e924406';

const digest = (bytes) => createHash('sha256').update(bytes).digest('hex');

const condition = "typeof process.versions.mite === 'string'";

export function planParcelWatcher(root) {
  const modules = fs.realpathSync(path.join(root, 'node_modules'));
  const directory = fs.realpathSync(path.join(modules, name));
  if (!directory.startsWith(modules + path.sep)) {
    throw Error('Parcel watcher escapes the prepared dependency tree');
  }

  const relative = (file) => path.relative(root, file).split(path.sep).join('/');

  const entry = path.join(directory, 'index.js');
  const wrapper = path.join(directory, 'wrapper.js');
  const source = fs.readFileSync(entry);
  if (
    digest(source) !== sourceSha256 ||
    digest(fs.readFileSync(wrapper)) !== wrapperSha256 ||
    digest(fs.readFileSync(path.join(directory, 'package.json'))) !== packageSha256
  ) {
    throw Error('Parcel watcher adaptation requires the exact audited package 2.5.6');
  }

  const adapter = new URL('./parcel-watcher-runtime.mjs', import.meta.url);
  const runtime = fs.readFileSync(adapter);
  const { code } = transformSync(runtime.toString('utf8'), { format: 'cjs' });
  const bytes = Buffer.from(
    `if (${condition}) {\n${code}\n` +
      "module.exports = require('./wrapper.js').createWrapper(module.exports);\n" +
      `} else {\n${source.toString('utf8')}\n}\n`
  );
  return {
    bytes,
    record: {
      name,
      version,
      path: relative(entry),
      sourceSha256,
      outputSha256: digest(bytes),
      packageSha256,
      condition,
      adapterSource: {
        path: 'tooling/code_oss/parcel-watcher-runtime.mjs',
        sha256: digest(runtime)
      },
      auditFiles: [{ path: relative(wrapper), sha256: wrapperSha256 }]
    }
  };
}

export function applyParcelWatcher(root, plan) {
  const target = fs.realpathSync(path.join(root, plan.record.path));
  if (
    !target.startsWith(fs.realpathSync(path.join(root, 'node_modules')) + path.sep) ||
    digest(fs.readFileSync(target)) !== sourceSha256
  ) {
    throw Error('Copied Parcel watcher entry escaped or changed before adaptation');
  }
  fs.writeFileSync(target, plan.bytes);
}
