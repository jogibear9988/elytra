#!/usr/bin/env python3
"""Execute real ESM/CJS resolve chains against Node and Mite, including owned-host GC."""

import _support

import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def run(binary, source, *options, host=False):
    result = subprocess.run(
        [str(binary), *options, str(source)], capture_output=True, text=True, timeout=25
    )
    assert result.returncode == 0, result
    assert result.stderr == ("HOST_SHUTDOWN\n" if host else ""), result
    assert result.stdout and all(line.startswith("PASS ") for line in result.stdout.splitlines()), (
        result
    )
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mite", type=Path, required=True)
    parser.add_argument("--host", type=Path, required=True)
    parser.add_argument("--firefly-probe", type=Path)
    parser.add_argument("--node", default=shutil.which("node"))
    args = parser.parse_args()
    assert args.node
    with tempfile.TemporaryDirectory(prefix="module hooks %# Grüße ") as directory:
        root = Path(directory).resolve() / "fixture"
        shutil.copytree(ROOT / "mite/tests/module-hooks", root)
        nested = root / "nested"
        nested.mkdir()
        (nested / "relative.mjs").write_text("export default 'nested';\n")
        dependency = root / "node_modules/conditional"
        dependency.mkdir(parents=True)
        (dependency / "package.json").write_text(
            '{"exports":{"custom":{"import":"./import.mjs","require":"./require.cjs"},"default":"./default.mjs"}}'
        )
        (dependency / "import.mjs").write_text("export default 'custom';\n")
        (dependency / "require.cjs").write_text("module.exports = 'custom-cjs';\n")
        (dependency / "default.mjs").write_text("throw new Error('Wrong export condition');\n")
        for name in ["runtime.mjs", "validation.mjs"]:
            source = root / name
            reference = run(args.node, source)
            assert reference == run(args.mite.resolve(), source), name
            print(reference, end="", flush=True)
        source = root / "runtime.mjs"
        collected = run(args.node, source, "--expose-gc")
        assert "PASS registered hooks and retained continuation survive actual GC\n" in collected
        assert collected == run(args.host.resolve(), source, host=True)
        print("PASS actual host GC with registered/retained resolver continuations")
        (root / "load-target.mjs").write_text("export const value = 'original';\n")
        (root / "load-entry.mjs").write_text("invalid module text !\n")
        fixtures = {
            "cjs-hook-direct.cjs": "exports.original = 17;",
            "cjs-hook-inner.cjs": "invalid module text !",
            "cjs-hook-reexport.cjs": "module.exports = require('./cjs-hook-inner.cjs');",
            "cjs-hook-esm.mjs": "export default 'original';",
            "cjs-hook-retry.cjs": "exports.original = 23;",
            "cjs-hook-ambiguous.js": "exports.original = 12;",
            "json-hook-require.json": '{"value":1}',
            "json-hook-import.json": "invalid on-disk JSON",
            "json-hook-query.json": '{"value":1}',
            "source-value.settings": "main settings",
            "source-hinted.settings": "other settings",
            "source-short.settings": "invalid module syntax !",
            "source-unhandled.settings": "unhandled source",
            "source-graph.mjs": "export { default, url } from './source-value.settings';",
        }
        for name, contents in fixtures.items():
            (root / name).write_text(contents, encoding="utf-8")
        for name in [
            "file-load.mjs",
            "data-load.mjs",
            "commonjs-load.mjs",
            "json-file-load.mjs",
            "source-format.mjs",
            "virtual-file.mjs",
        ]:
            source = root / name
            loaded = run(args.node, source, "--expose-gc")
            assert loaded == run(args.mite.resolve(), source, "--expose-gc")
            assert loaded == run(args.host.resolve(), source, host=True)
            if args.firefly_probe:
                assert loaded == run(args.firefly_probe.resolve(), source)
            print(loaded, end="", flush=True)
        print(run(args.mite.resolve(), root / "mite-only.mjs"), end="", flush=True)


if __name__ == "__main__":
    main()
