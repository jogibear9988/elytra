#!/usr/bin/env python3
"""Compare real ESM-owned require contexts with Node, including actual host GC."""

import _support  # Shared build-helper import path for standalone test CLIs.

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def run(binary, source, *options, host=False):
    result = subprocess.run(
        [str(binary), *options, str(source)], capture_output=True, text=True, timeout=20
    )
    assert result.returncode == 0, result
    assert result.stderr == ("HOST_SHUTDOWN\n" if host else ""), result
    assert result.stdout and all(line.startswith("PASS ") for line in result.stdout.splitlines()), (
        result
    )
    return result.stdout


def global_module_path_fixture(node, mite, host):
    """Populate real startup roots and exercise lookup precedence and opt-out."""
    with tempfile.TemporaryDirectory(prefix="mite global roots Grüße # ") as directory:
        root = Path(directory).resolve()

        def package(search_root, id, exported):
            folder = search_root / id
            folder.mkdir(parents=True)
            (folder / "package.json").write_text('{"main":"index.cjs"}')
            (folder / "index.cjs").write_text(f"module.exports = '{exported}';")

        first = root / "first"
        second = root / "second"
        home = root / "home"
        for search in [first, second]:
            package(search, "mite-test-global", search.name)
        package(second, "mite-test-global-relative", "relative")
        (first / "mite-test-empty-predecessor").mkdir()
        package(second, "mite-test-empty-predecessor", "second")
        (first / "mite-test-global-file.js").write_text("module.exports = 'file';")
        package(home / ".node_modules", "mite-test-global-home", "home")
        package(home / ".node_libraries", "mite-test-global-library", "legacy")
        package(root / "node_modules", "mite-test-global-precedence", "local")
        package(first, "mite-test-global-precedence", "global")
        (root / "worker.cjs").write_text(
            "const { parentPort } = require('node:worker_threads');"
            "try { parentPort.postMessage(require('mite-test-global')); }"
            "catch (error) { parentPort.postMessage(error.code); }"
        )
        source = root / "entry.mjs"
        source.write_text(r"""
import assert from 'node:assert/strict';
import path from 'node:path';
import { Worker } from 'node:worker_threads';

const initialPath = process.env.NODE_PATH;
process.env.NODE_PATH = 'must-not-change-the-entry-snapshot';
const Module = (await import('node:module')).default;
process.env.NODE_PATH = initialPath;
const require = Module.createRequire(import.meta.url);
const disabled = process.execArgv.includes('--no-global-search-paths');
const configured = initialPath.split(path.delimiter).filter(Boolean);
const prefix = process.platform === 'win32'
  ? path.dirname(process.execPath) : path.dirname(path.dirname(process.execPath));
const home = process.platform === 'win32' ? process.env.USERPROFILE : process.env.HOME;
assert.deepEqual(Module.globalPaths, disabled ? [] : [
  ...configured, path.join(home, '.node_modules'), path.join(home, '.node_libraries'),
  path.join(prefix, 'lib', 'node')
]);
const local = Module._nodeModulePaths(import.meta.dirname);
assert.deepEqual(require.resolve.paths('mite-test-global'), [...local, ...Module.globalPaths]);
assert.equal(require('mite-test-global-precedence'), 'local');
const results = {
  'mite-test-global': 'first',
  'mite-test-global-relative': 'relative',
  'mite-test-empty-predecessor': 'second',
  'mite-test-global-file': 'file',
  'mite-test-global-home': 'home',
  'mite-test-global-library': 'legacy',
};
for (const [name, value] of Object.entries(results)) {
  if (disabled) assert.throws(() => require(name), {code: 'MODULE_NOT_FOUND'});
  else assert.equal(require(name), value);
  await assert.rejects(import(name), {code: 'ERR_MODULE_NOT_FOUND'});
}
const worker = new Worker(new URL('./worker.cjs', import.meta.url));
const seen = await new Promise((resolve, reject) => {
  worker.once('message', resolve);
  worker.once('error', reject);
});
assert.equal(seen, disabled ? 'MODULE_NOT_FOUND' : 'first');
console.log(disabled ? 'PASS disabled global roots' : 'PASS real global root resolution');
""")
        env = dict(os.environ, HOME=str(home), USERPROFILE=str(home))
        env["NODE_PATH"] = os.pathsep.join([str(first), "", "./second"])
        for binary, embedded in [(node, False), (mite, False), (host, True)]:
            for options, label in [
                ([], "real global root resolution"),
                (["--no-global-search-paths"], "disabled global roots"),
            ]:
                result = subprocess.run(
                    [str(Path(binary).resolve()), *options, str(source)],
                    cwd=root,
                    env=env,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    timeout=25,
                )
                assert result.returncode == 0, result
                assert result.stdout == f"PASS {label}\n", result
                # A nested Mite worker does not use this embedding fixture's hooks.
                assert result.stderr == ("HOST_SHUTDOWN\n" if embedded else ""), result
    print("PASS NODE_PATH, home/install roots, ESM refusal, workers and startup opt-out")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mite", type=Path, required=True)
    parser.add_argument("--host", type=Path, required=True)
    parser.add_argument("--firefly-probe", type=Path)
    parser.add_argument("--node", default=shutil.which("node"))
    args = parser.parse_args()
    if not args.node:
        parser.error("Node is required for differential tests")
    with tempfile.TemporaryDirectory(prefix="mite module %# Grüße ") as temporary:
        # Resolve the physical temp directory so macOS /var aliases do not obscure
        # comparisons with the loader's canonical identities. The URL still needs
        # spaces, UTF-8, percent and fragment-marker encoding.
        fixtures = Path(temporary).resolve() / "fixture"
        shutil.copytree(ROOT / "mite/tests/module-utilities", fixtures)
        dependency = fixtures / "node_modules/fixture-dependency"
        dependency.mkdir(parents=True)
        (dependency / "package.json").write_text(
            '{"exports":{"require":"./require.cjs","import":"./import.mjs"}}'
        )
        (dependency / "require.cjs").write_text("module.exports = 'require';\n")
        (dependency / "import.mjs").write_text("export default 'import';\n")
        for relative, content in {
            "node_modules/@fixture/scoped/package.json": "{}",
            "node_modules/manifestless/index.js": "",
            "node_modules/fs/package.json": "unparsed package manifest",
            "self/package.json": '{"name":"internal-self","exports":"./does-not-exist.js"}',
            "nested/package.json": "{}",
            "nested/bad-source.mjs": "syntax error !",
            "broken/package.json": "{",
            "broken/entry.mjs": "",
            "../outside/entry.mjs": "",
        }.items():
            file = fixtures / relative
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(content)
        for name in ["runtime.mjs", "validation.mjs", "commonjs-entry.cjs"]:
            source = fixtures / name
            reference = run(args.node, source)
            assert reference == run(args.mite.resolve(), source), name
            print(reference, end="", flush=True)
        source = fixtures / "runtime.mjs"
        collected = run(args.node, source, "--expose-gc")
        assert "PASS created require/resolve survive actual GC\n" in collected
        assert collected == run(args.host.resolve(), source, host=True)
        print(
            "PASS actual GC with retained generated require/resolve and uncached synthetic parent"
        )
        source = fixtures / "find-package-json.mjs"
        manifests = run(args.node, source)
        assert manifests == run(args.mite.resolve(), source)
        assert manifests == run(args.host.resolve(), source, host=True)
        if args.firefly_probe:
            assert manifests == run(args.firefly_probe.resolve(), source)
        print(manifests, end="", flush=True)
        source = fixtures / "sync-builtins.mjs"
        synced = run(args.node, source, "--expose-gc")
        assert synced == run(args.mite.resolve(), source, "--expose-gc")
        assert synced == run(args.host.resolve(), source, host=True)
        print(synced, end="", flush=True)
        source = fixtures / "get-builtin-module.mjs"
        builtins = run(args.node, source, "--expose-gc")
        assert builtins == run(args.mite.resolve(), source, "--expose-gc")
        assert builtins == run(args.host.resolve(), source, host=True)
        if args.firefly_probe:
            assert builtins == run(args.firefly_probe.resolve(), source)
        print(builtins, end="", flush=True)
        print(run(args.mite.resolve(), fixtures / "mite-only.mjs"), end="", flush=True)
    global_module_path_fixture(args.node, args.mite, args.host)


if __name__ == "__main__":
    main()
