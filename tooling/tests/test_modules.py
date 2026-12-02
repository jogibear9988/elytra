#!/usr/bin/env python3
"""Compare real module graphs, not transformed source, in Node and Mite."""

import _support  # Shared build-helper import path for standalone test CLIs.

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from test_runtime import run


def require_esm_fixtures(node, mite, host, firefly_probe, fixtures):
    sources = {
        "node_modules/sync-graph/package.json": (
            '{"type":"module","exports":{"module-sync":"./a.js","default":"./wrong.cjs"}}'
        ),
        "node_modules/sync-graph/wrong.cjs": "exports.path = 'fallback';",
        "require-module-child.cjs": (
            "let value; try { value = require('./default.mjs').default; }"
            "catch (error) { value = error.code; }"
            "const result = [process.features.require_module, value];"
            "const { parentPort } = require('node:worker_threads');"
            "if (parentPort) parentPort.postMessage(result); else process.send(result);"
        ),
        "node_modules/sync-graph/a.js": (
            "import { read } from './b.js'; export { read };"
            "export let value = 1; export function bump() { value++; }"
        ),
        "node_modules/sync-graph/b.js": (
            "import { value } from './a.js'; export function read() { return value; }"
        ),
        "default.mjs": (
            "let value = 7; export { value as default }; export function bump() { value++; }"
        ),
        "override.mjs": "const replacement = {}; export { replacement as 'module.exports' };",
        "async.mjs": "globalThis.asyncBodyStarted = true; await Promise.resolve();",
        "side-effect.mjs": "globalThis.sideEffectStarted = true;",
        "async-parent.mjs": "import './side-effect.mjs'; import './async.mjs';",
        "cycle.mjs": (
            "import {createRequire} from 'node:module'; createRequire(import.meta.url)('./cycle.mjs');"
        ),
        "mixed.cjs": "exports.value = 1; require('./mixed.mjs');",
        "mixed.mjs": "import './mixed.cjs';",
        "error.mjs": "throw Error('module evaluation fixture');",
        "detected-entry.js": (
            "import { value } from './detected.js'; await Promise.resolve();"
            "console.log('PASS syntax-detected entry', value);"
        ),
        "detected.js": (
            "#!/usr/bin/env node\n"
            "import { read } from './detected-dependency.js';"
            "export const value = read() + 1;"
        ),
        "detected-dependency.js": "const require = 40; export function read() { return require; }",
        "detected-lexical.js": "const require = 41; globalThis.detectedLexicalValue = require;",
        "detected-meta.js": "globalThis.detectedMetaURL = import.meta.url;",
        "detected-await.js": "globalThis.detectedAwaitBody = true; await 1;",
        "detected-commonjs.js": (
            "module.exports = { mode: 'commonjs',load: () => import('./detected-dependency.js') };"
        ),
        "detected-invalid.js": "const invalid = ;",
        "typed-commonjs/package.json": '{"type":"commonjs"}',
        "typed-commonjs/main.js": "export const value = 42;",
        "typed-esm/package.json": '{"type":"module"}',
        "typed-esm/main.js": "globalThis.typedType = typeof require;",
        "extensionless-entry": (
            "import { value } from './extensionless-esm';"
            "console.log('PASS syntax-detected entry', value);"
        ),
        "extensionless-esm": "export const value = 41;",
        "extensionless-commonjs": "module.exports = { mode: 'extensionless CommonJS' };",
        "extensionless-async": "globalThis.extensionlessAsyncBody = true; await 1;",
        "typed-commonjs/synchronous-esm": "export const value = 41;",
        "typed-commonjs/import-first": "export const value = 41;",
        "typed-esm/require-commonjs": "module.exports = { mode: 'required CommonJS' };",
        "typed-esm/scope-entry": "console.log('PASS syntax-detected entry', typeof require);",
    }
    with tempfile.TemporaryDirectory(prefix="mite-require-esm-") as directory:
        root = Path(directory)
        for name, source in sources.items():
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(source, encoding="utf-8")
        entry = root / "require-esm.cjs"
        shutil.copyfile(fixtures / entry.name, entry)
        # Node warns about the intentionally misdeclared CommonJS control.
        commands = [((node, "--no-warnings"), ""), ((mite,), "")]
        if host:
            commands.append(((host,), "HOST_SHUTDOWN\n"))
        if firefly_probe:
            commands.append(((firefly_probe,), ""))
        for command, stderr in commands:
            result = run(*command, entry)
            assert result.returncode == 0 and result.stderr == stderr, result
            assert (
                result.stdout
                == "PASS synchronous ESM, live namespace, package conditions and graph refusals\n"
            ), result
            for filename, suffix in [
                ("detected-entry.js", "41"),
                ("extensionless-entry", "41"),
                ("typed-esm/scope-entry", "undefined"),
            ]:
                detected = run(*command, root / filename)
                assert detected.returncode == 0 and detected.stderr == stderr, detected
                assert detected.stdout == f"PASS syntax-detected entry {suffix}\n", detected
        policy = root / "require-module-policy.cjs"
        shutil.copyfile(fixtures / policy.name, policy)
        for label, flags in [
            ("disabled", ["--no-experimental-require-module"]),
            ("enabled", ["--no-experimental-require-module", "--experimental-require-module"]),
        ]:
            for command in [(node, "--no-warnings"), (mite,)]:
                result = run(*command, *flags, policy, label)
                assert result.returncode == 0 and result.stderr == "", result
                assert (
                    result.stdout
                    == "PASS require module feature, loader conditions, workers and forks\n"
                ), result
    print("PASS modules/require-esm.cjs and syntax-detected entries")


def require_preload_fixtures(node, mite, firefly_probe, fixtures):
    with tempfile.TemporaryDirectory(prefix="mite preload Grüße ") as directory:
        root = Path(directory).resolve()
        sources = {
            "first.cjs": (
                "const assert = require('node:assert/strict');"
                "assert.equal(module.isPreloading, true);"
                "assert.equal(module.parent.id, 'internal/preload');"
                "globalThis.startupOrder = ['first'];"
                "require('node:module').registerHooks({ load(url, context, next) {"
                "if (url.endsWith('/startup-require.mjs')) globalThis.sawStartupEntry = true;"
                "const old = next(url, context);"
                "return url.endsWith('/payload.mjs') ? "
                "{ ...old, source: String(old.source).replace('original', 'transformed') } : old;"
                "} });"
            ),
            "node_modules/preload-package/index.cjs": (
                "require('node:assert/strict').equal(module.isPreloading, true);"
                "(globalThis.startupOrder ??= []).push('package');"
            ),
            "node_modules/preload-package/package.json": '{"main":"index.cjs"}',
            "preload.mjs": "globalThis.startupOrder.push('esm');",
            "nested/payload.mjs": "export default 'original';",
            "nested/late.cjs": "module.exports = module.isPreloading;",
            "nested/child.cjs": (
                "const { parentPort } = require('node:worker_threads');"
                "const value = globalThis.startupOrder || [];"
                "if (parentPort) parentPort.postMessage(value); else process.send(value);"
            ),
        }
        for name, source in sources.items():
            filename = root / name
            filename.parent.mkdir(parents=True, exist_ok=True)
            filename.write_text(source, encoding="utf-8")
        entry = root / "nested/startup-require.mjs"
        shutil.copyfile(fixtures / entry.name, entry)
        for binary in [node, mite] + ([firefly_probe] if firefly_probe else []):

            def invoke(*args):
                return subprocess.run(
                    [str(Path(binary).resolve()), *map(str, args)],
                    cwd=root,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    timeout=25,
                )

            result = invoke(
                "-r",
                "./first.cjs",
                "--require=preload-package",
                "--require",
                "./preload.mjs",
                entry,
            )
            assert result.returncode == 0 and result.stderr == "", result
            assert (
                result.stdout
                == "PASS require preloads before entry, loader hooks and child inheritance\n"
            ), result
            failed = invoke("--require", "./missing.cjs", "-e", "console.log('entry executed')")
            assert failed.returncode == 1 and not failed.stdout, failed
            assert "Cannot find module" in failed.stderr and "missing.cjs" in failed.stderr, failed
    print("PASS CLI preload order, error handling and Worker/fork inheritance")


def import_preload_fixtures(node, mite, host, firefly_probe, fixtures):
    with tempfile.TemporaryDirectory(prefix="mite import preload Grüße # ") as directory:
        root = Path(directory).resolve()
        sources = {
            "first.cjs": "globalThis.startupOrder = ['require'];",
            "async.mjs": (
                "import assert from 'node:assert/strict';"
                "import { registerHooks } from 'node:module';"
                "assert.equal(import.meta.main, false);"
                "globalThis.startupInterval = setInterval(() => {}, 1000);"
                "await new Promise(resolve => setTimeout(resolve, 5));"
                "globalThis.startupOrder.push('asynchronous');"
                "registerHooks({ load(url, context, next) {"
                "const old = next(url, context);"
                "return url.endsWith('/payload.mjs') ? "
                "{ ...old, source: String(old.source).replace('original', 'transformed') } : old;"
                "} });"
            ),
            "node_modules/preload-package/package.json": (
                '{"type":"module","exports":{"import":"./index.mjs"}}'
            ),
            "node_modules/preload-package/index.mjs": (
                "(globalThis.startupOrder ??= []).push('package');"
            ),
            "nested/payload.mjs": "export default 'original';",
            "nested/child.cjs": (
                "const { parentPort } = require('node:worker_threads');"
                "clearInterval(globalThis.startupInterval);"
                "const order = globalThis.startupOrder ?? [];"
                "if (parentPort) parentPort.postMessage(order); else process.send(order);"
            ),
            "pending.mjs": "await new Promise(() => {});",
            "rejected.mjs": "await Promise.reject(new Error('preload rejection fixture'));",
            "cjs-entry.cjs": "console.log(globalThis.preloadValue);",
        }
        for name, source in sources.items():
            filename = root / name
            filename.parent.mkdir(parents=True, exist_ok=True)
            filename.write_text(source, encoding="utf-8")
        entry = root / "nested/startup-import.mjs"
        shutil.copyfile(fixtures / entry.name, entry)
        commands = [(node, ""), (mite, "")]
        if host:
            commands.append((host, "HOST_SHUTDOWN\n"))
        if firefly_probe:
            commands.append((firefly_probe, ""))

        for binary, stderr in commands:

            def invoke(*args):
                return subprocess.run(
                    [str(Path(binary).resolve()), *map(str, args)],
                    cwd=root,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    timeout=25,
                )

            if binary != host:
                result = invoke(
                    "--import",
                    "./async.mjs",
                    "--import=preload-package",
                    "--import=./async.mjs",
                    "--import=data:text/javascript,globalThis.startupOrder.push('inline')",
                    "-r",
                    "./first.cjs",
                    entry,
                )
                assert result.returncode == 0 and result.stderr == stderr, result
                assert (
                    result.stdout
                    == "PASS asynchronous startup imports before entry and in children\n"
                ), result
            data = "--import=data:text/javascript,globalThis.preloadValue%3D42"
            for arguments in [("-p", "globalThis.preloadValue"), ("cjs-entry.cjs",)]:
                result = invoke(data, *arguments)
                assert (result.returncode, result.stdout, result.stderr) == (0, "42\n", stderr), (
                    result
                )
            pending = invoke("--import=./pending.mjs", "cjs-entry.cjs")
            assert (pending.returncode, pending.stdout, pending.stderr) == (0, "", stderr), pending
            pending_main = invoke(data, "pending.mjs")
            assert pending_main.returncode == 13 and not pending_main.stdout, pending_main
            for module, message in [
                ("./missing.mjs", "missing.mjs"),
                ("./rejected.mjs", "preload rejection fixture"),
            ]:
                failed = invoke("--import", module, "cjs-entry.cjs")
                assert failed.returncode == 1 and not failed.stdout, failed
                assert message in failed.stderr, failed
    print("PASS CLI asynchronous ESM preload, pending/failed states and Worker/fork inheritance")


def module_input_fixtures(node, mite, firefly_probe):
    with tempfile.TemporaryDirectory(prefix="mite module input Grüße # ") as directory:
        root = Path(directory).resolve()
        (root / "dependency.mjs").write_text("export const value = 42;")
        (root / "[eval1]").write_text("export const onDisk = true;")
        (root / "dependency.cjs").write_text("exports.value = 42;")
        source = """
import { value } from './dependency.mjs';
import { onDisk } from './[eval1]';
const dynamic = await import('./dependency.mjs');
await new Promise((resolve) => setTimeout(resolve, 5));
console.log(JSON.stringify({
  value, onDisk, dynamic: dynamic.value,
  url: import.meta.url, filename: import.meta.filename, dirname: import.meta.dirname,
  main: import.meta.main, resolved: import.meta.resolve('./dependency.mjs'),
  require: typeof require, argv: process.argv.slice(1), execArgv: process.execArgv
}));
"""

        def execute(binary, arguments, stdin):
            return subprocess.run(
                [str(Path(binary).resolve()), *arguments],
                cwd=root,
                input=stdin,
                capture_output=True,
                text=True,
                encoding="utf-8",
                timeout=20,
            )

        candidates = [mite] if not firefly_probe else [mite, firefly_probe]
        for arguments, stdin in [
            (["--input-type=module", "-e", source, "--", "a b", "🪲"], None),
            (["--eval", source, "--input-type", "module", "arg"], None),
            (["--input-type=module"], source),
            (["--input-type=module", "-", "argument"], source),
            (["-e", source, "--", "detected"], None),
            (["-", "detected"], source),
        ]:
            reference = execute(node, arguments, stdin)
            for binary in candidates:
                result = execute(binary, arguments, stdin)
                assert reference.returncode == result.returncode == 0, (reference, result)
                assert reference.stderr == result.stderr == "", (reference, result)
                assert reference.stdout == result.stdout, (reference, result)

        for arguments, status, marker in [
            (["-p", "2 + 2"], 1, "ERR_EVAL_ESM_CANNOT_PRINT"),
            (["./dependency.mjs"], 1, "ERR_INPUT_TYPE_NOT_ALLOWED"),
            (["-e", "await new Promise(() => {});"], 13, "unsettled top-level await"),
            (["-e", "await Promise.reject(new Error('eval rejection'))"], 1, "eval rejection"),
            (["-e", "export const = 1;"], 1, "SyntaxError"),
        ]:
            for binary in [node, *candidates]:
                result = execute(binary, ["--input-type=module", *arguments], "")
                assert result.returncode == status and not result.stdout, result
                assert marker.lower() in result.stderr.lower(), result

        commonjs = """
const dependency = require('./dependency.cjs');
const dependencyPath = require.resolve('./dependency.cjs');
let missing;
try { require('./missing.cjs'); } catch (error) {
  missing = [error.code, error.requireStack];
}
console.log(JSON.stringify({
  value: dependency.value, dependencyPath, missing,
  filename: __filename, dirname: __dirname, id: module.id, path: module.filename,
  loaded: module.loaded, parent: typeof module.parent, main: typeof require.main,
  child: module.children[0] === require.cache[dependencyPath],
  cachedEntry: Object.hasOwn(require.cache, module.filename),
  realGlobals: require === globalThis.require && exports === module.exports &&
    module === globalThis.module && this === globalThis,
  argv: process.argv.slice(1), execArgv: process.execArgv
}));
"""
        for arguments, stdin in [
            (["-e", commonjs, "--", "inline argument"], None),
            (["--input-type=commonjs", "-e", commonjs], None),
            (["--input-type", "commonjs"], commonjs),
            (["-", "stdin argument"], commonjs),
            (["-p", "require('./dependency.cjs').value"], None),
            (["-p"], "require('./dependency.cjs').value + Number(__filename === '[stdin]')"),
            (["-e", "let __dirname = 42; console.log(__dirname, typeof require)"], None),
        ]:
            reference = execute(node, arguments, stdin)
            for binary in candidates:
                result = execute(binary, arguments, stdin)
                assert reference.returncode == result.returncode == 0, (reference, result)
                assert reference.stderr == result.stderr == "", (reference, result)
                assert reference.stdout == result.stdout, (reference, result)

        for arguments, marker in [
            (["--input-type=commonjs", "-e", "export const test = true"], "SyntaxError"),
            (["-p", "import.meta.url"], "--print cannot be used with ESM input"),
        ]:
            for binary in [node, *candidates]:
                result = execute(binary, arguments, "")
                assert result.returncode == 1 and not result.stdout and marker in result.stderr, (
                    result
                )

    print("PASS CommonJS and ESM inline/stdio, syntax detection, metadata and failure status")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mite", required=True)
    parser.add_argument("--host")
    parser.add_argument("--firefly-probe", help="Native Firefly protocol registration probe")
    parser.add_argument("--node", default=shutil.which("node"))
    args = parser.parse_args()
    if not args.node:
        parser.error("Node is required for differential tests")
    fixtures = Path(__file__).resolve().parents[2] / "mite/tests/modules"
    cases = [
        ("json.mjs", 0, "JSON module Grüße\ntrue true\ntrue 2 1\n", None),
        (
            "json-errors.mjs",
            0,
            "TypeError ERR_IMPORT_ATTRIBUTE_MISSING\n"
            "TypeError ERR_IMPORT_ATTRIBUTE_UNSUPPORTED\nTypeError ERR_IMPORT_ATTRIBUTE_TYPE_INCOMPATIBLE\n"
            "TypeError ERR_IMPORT_ATTRIBUTE_UNSUPPORTED\nSyntaxError\nhandled\n",
            None,
        ),
        ("relative.mjs", 0, "module 1\n2 2\ntrue\nundefined undefined undefined\n", None),
        ("cache.mjs", 0, "true false false\n1 2 3\n", None),
        (
            "meta.mjs",
            0,
            "true\ntrue\ntrue\ntrue false\ntrue\n"
            "resolve 1 true true true\ntrue true true true\n"
            "node:fs node:test node:unregistered-fixture\n"
            "https://example.invalid/asset data:text/plain,only-a-url\n"
            "true true true\nTypeError ERR_INVALID_MODULE_SPECIFIER\n"
            "URIError undefined\nTypeError undefined\nError ERR_MODULE_NOT_FOUND\n",
            None,
        ),
        ("await.mjs", 0, "before\nafter\n", None),
        ("unsettled.mjs", 13, "before\n", None),
        ("await-reject.mjs", 1, "", "module rejection fixture"),
        ("cycle-a.mjs", 0, "AB\n", None),
        ("encoded.mjs", 0, "true\nGrüße\n", None),
        (
            "errors.mjs",
            0,
            "ERR_MODULE_NOT_FOUND\nERR_UNSUPPORTED_DIR_IMPORT\n"
            "ERR_MODULE_NOT_FOUND\nERR_INVALID_MODULE_SPECIFIER\nERR_UNKNOWN_FILE_EXTENSION\n"
            "ERR_UNSUPPORTED_ESM_URL_SCHEME\n"
            + ("ERR_INVALID_FILE_URL_PATH\n" if os.name == "nt" else "ERR_INVALID_FILE_URL_HOST\n"),
            None,
        ),
        ("dynamic.js", 0, "before\nafter\nmodule\n", None),
        ("typed/main.js", 0, "module true\n", None),
        ("syntax-error.mjs", 1, "", "SyntaxError"),
    ]
    failures = 0
    for name, status, output, marker in cases:
        node = run(args.node, fixtures / name)
        mite = run(args.mite, fixtures / name)
        passed = (
            node.returncode == mite.returncode == status
            and node.stdout == mite.stdout == output
            and (
                node.stderr == mite.stderr == ""
                if status == 0
                else bool(node.stderr and mite.stderr)
            )
        )
        if marker:
            passed = passed and marker in node.stderr and marker in mite.stderr
        print(f"{'PASS' if passed else 'FAIL'} modules/{name}")
        if not passed:
            failures += 1
            print(f"Node: {node}\nMite: {mite}", file=sys.stderr)
    require_esm_fixtures(args.node, args.mite, args.host, args.firefly_probe, fixtures)
    module_input_fixtures(args.node, args.mite, args.firefly_probe)
    require_preload_fixtures(args.node, args.mite, args.firefly_probe, fixtures)
    import_preload_fixtures(args.node, args.mite, args.host, args.firefly_probe, fixtures)
    return int(bool(failures))


if __name__ == "__main__":
    sys.exit(main())
