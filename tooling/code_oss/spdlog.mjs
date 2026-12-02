/** Select real file logging for the exact staged @vscode/spdlog package. */
import fs from 'node:fs';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { transformSync } from '../runtime-js/node_modules/esbuild/lib/main.js';

const name = '@vscode/spdlog';
const version = '0.15.8';
const sourceSha256 = '908932bebadaddf2aa2bf958c9c0b729ee99d40377f5ec67791f15ad942cde5a';
const packageSha256 = '9c5182a41fe9287f92469e6de69d3633f061895b8591e6f7dffe273749c1a23a';
const condition = "typeof process.versions.mite === 'string'";

const digest = (bytes) => createHash('sha256').update(bytes).digest('hex');

function packageEntry(root) {
  const modules = fs.realpathSync(path.join(root, 'node_modules'));
  const directory = fs.realpathSync(path.join(modules, name));
  const entry = fs.realpathSync(path.join(directory, 'index.js'));
  const metadata = fs.realpathSync(path.join(directory, 'package.json'));
  if (
    !directory.startsWith(modules + path.sep) ||
    entry !== path.join(directory, 'index.js') ||
    metadata !== path.join(directory, 'package.json')
  ) {
    throw new Error('Spdlog package escapes its prepared dependency tree');
  }
  const source = fs.readFileSync(entry);
  if (digest(source) !== sourceSha256 || digest(fs.readFileSync(metadata)) !== packageSha256) {
    throw new Error('Spdlog adaptation requires the exact audited package ' + version);
  }
  return { entry, source };
}

export function planSpdlog(root) {
  const { entry, source } = packageEntry(root);
  const runtime = fs.readFileSync(new URL('./spdlog-runtime.mjs', import.meta.url));
  const { code } = transformSync(runtime.toString('utf8'), { format: 'cjs' });
  const bytes = Buffer.from(
    `if (${condition}) {\n${code}\n} else {\n${source.toString('utf8')}\n}\n`
  );
  return {
    bytes,
    record: {
      name,
      version,
      path: path.relative(root, entry).split(path.sep).join('/'),
      sourceSha256,
      outputSha256: digest(bytes),
      packageSha256,
      condition,
      adapterSource: {
        path: 'tooling/code_oss/spdlog-runtime.mjs',
        sha256: digest(runtime)
      }
    }
  };
}

export function applySpdlog(root, plan) {
  const { entry } = packageEntry(root);
  if (entry !== fs.realpathSync(path.join(root, plan.record.path))) {
    throw new Error('Copied Spdlog entry path differs from its plan');
  }
  fs.writeFileSync(entry, plan.bytes);
}
