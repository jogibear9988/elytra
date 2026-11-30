#!/usr/bin/env python3
"""Compare real external file ESM and check the retained file/CORS security boundary."""

import _support  # Standalone regression CLI imports.

import argparse
from pathlib import Path
import shutil
import sys
import tempfile
from test_firefly import execute, success

ROOT = Path(__file__).resolve().parents[2]


def check_file_security(firefly, root):
    # The stricter file-fetch policy is intentional, not asserted as Electron parity.
    source = ROOT / "firefly/tests/loading/security-main.mjs"
    (root / source.name).write_text(source.read_text())
    expected = {
        "fileFetchDenied": True,
        "networkFileDenied": True,
    }
    environment = {}
    if sys.platform != "win32":
        scoped = root / "module-app"
        sibling = root / "module-app-sibling"
        scoped.mkdir()
        sibling.mkdir()
        (scoped / "index.html").write_text(
            '<!doctype html><title>LOADING</title><script type="module" src="scope.mjs"></script>'
        )
        (scoped / "inside.mjs").write_text("export const marker = 42;\n")
        outside = sibling / "outside.mjs"
        outside.write_text("export const marker = 43;\n")
        (scoped / "outside-link.mjs").symlink_to(outside)
        (scoped / "scope.mjs").write_text("""
try {
  const { marker } = await import('./inside.mjs');
  if (marker !== 42) throw Error('inside module did not load');
  for (const specifier of ['../module-app-sibling/outside.mjs', './outside-link.mjs']) {
let denied = false;
try { await import(specifier); } catch { denied = true; }
if (!denied) throw Error('outside module loaded through ' + specifier);
  }
  document.title = 'FILE_ROOT_CHECKED';
} catch (error) {
  document.title = 'FAIL:' + error.message;
}
""")
        environment["ELYTRA_LOCAL_SCOPE_URL"] = (scoped / "index.html").as_uri()
        expected["fileRootEnforced"] = True
    assert success(execute(firefly, root / source.name, extra_env=environment)) == expected


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firefly", required=True, type=Path)
    parser.add_argument("--electron", required=True, type=Path)
    args = parser.parse_args()
    results = []
    with tempfile.TemporaryDirectory(prefix="firefly-file-modules-") as directory:
        root = Path(directory).resolve()
        for module, binary in [("firefly", args.firefly), ("electron", args.electron)]:
            shutil.copytree(ROOT / "firefly/tests/loading", root, dirs_exist_ok=True)
            for file in root.glob("*.mjs"):
                file.write_text(file.read_text().replace("from 'firefly'", f"from '{module}'"))
            results.append(success(execute(binary.resolve(), root / "main.mjs", module)))
        assert (
            results[0] == results[1]
            and all(value is True for key, value in results[0].items() if key != "node")
            and results[0]["node"] is False
        ), results
        check_file_security(args.firefly.resolve(), root)
    print(
        "PASS real Electron/Firefly external file ESM: static/dynamic graph, cache/live bindings, "
        "Unicode, reload, MIME, CSP and absent Node APIs"
    )
    print("PASS Firefly file modules retain fetch(file:) and HTTP-to-file script refusal")


if __name__ == "__main__":
    main()
