#!/usr/bin/env python3
"""Compose one pinned Rust origin entry; reuse all upstream parser/modules and Cargo inputs."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import sys

import title_bar

ROOT = Path(__file__).resolve().parents[2]
UPSTREAM = Path(os.environ.get("FIREFLY_LADYBIRD_RUST_SOURCE", ROOT / "vendor/ladybird"))
SOURCE = UPSTREAM / "Libraries/LibURL/Rust/src"
PIN = {
    "ffi.rs": "17a5426baa3c27705c9fdd353008b1e6d6429361232b0125ee7e9098dbf6ab2b",
    "lib.rs": "502fc48c9e0ac4092f9a799eba7a1e5efbdb0bdfead16b6ccaa56a695c8d3544",
    "origin.rs": "6b8d5e7d8b0354e198f539d4e4a5422653f812cef2d4c0ee28512408a2838121",
}
MODULE_GRAPH = ROOT / "mite/rust/src/module_graph.rs"
JS_SOURCE = UPSTREAM / "Libraries/LibJS/Rust/src"
JS_ROOT_PIN = "f4960be3e370d139c453fc7dfc2ee91389b194231538e86be7d8bf68d23d8c00"
JS_UNICODE_PIN = "5de73004c8db50802efa39f47bb74e8d3680e5cd99752577728e95a70d932cd9"
SEAM = "    pub fn origin(&self) -> Origin {\n"
HOOK = "        if let Some(origin) = crate::firefly_origin::custom_origin(self.as_str()) {\n            return origin;\n        }\n"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def literal(path):
    value = str(path).replace("\\", "/")
    hashes = "#"
    while '"' + hashes in value:
        hashes += "#"
    return f'r{hashes}"{value}"{hashes}'


def origin_source(data):
    if data.count(SEAM) != 1:
        raise ValueError("Missing/ambiguous Rust URL origin seam")
    result = data.replace(SEAM, SEAM + HOOK)
    assert result.replace(SEAM + HOOK, SEAM) == data
    return result


def module_source(data, directory, provenance, ffi=False):
    modules = set()
    replacements = []
    pattern = r'(?:#\[path = "([^"]+)"\]\n)?((?:pub )?mod (\w+);)'

    def replace(match):
        old_path, declaration, name = match.groups()
        modules.add(name)
        base = SOURCE / "ffi" if ffi else SOURCE
        target = (base / old_path).resolve() if old_path else base / name
        if not old_path:
            target = (
                target.with_suffix(".rs")
                if target.with_suffix(".rs").is_file()
                else target / "mod.rs"
            )
        if not ffi and name in {"origin", "ffi"}:
            target = directory / f"{name}.rs"
        elif not target.is_file():
            raise ValueError(f"Missing upstream Rust module: {name}")
        replacement = f"#[path = {literal(target)}]\n{declaration}"
        replacements.append((match.group(), replacement))
        return replacement

    result = re.sub(pattern, replace, data)
    expected = (
        {"form_urlencoded", "origin", "pattern", "url"}
        if ffi
        else {"rust_demangle", "rust_panic", "ffi", "origin", "pattern", "textcodec", "url"}
    )
    if modules != expected or len(replacements) != len(expected):
        raise ValueError("Review Rust liburl module layout")
    restored = result
    for original, replacement in replacements:
        restored = restored.replace(replacement, original)
    assert restored == data
    if ffi:
        return result
    return (
        result
        + f"\n// Owned build-input fingerprint: {provenance}\n#[path = {literal(ROOT / 'firefly/native/protocol/rust/origin_policy.rs')}]\nmod firefly_origin;\n"
    )


def libjs_modules(data, base, overrides):
    # Rebase out-of-line declarations onto the pristine checkout. Inline modules
    # (notably the generated layout assertions) retain their original bytes.
    declarations = r'(?:#\[path = "([^"]+)"\]\n)?^((?:pub )?mod (\w+);)'
    replacements = []

    def replace(match):
        old_path, declaration, name = match.groups()
        target = overrides.get(name, base / (old_path or f"{name}.rs")).resolve()
        if name not in overrides and not old_path and not target.is_file():
            target = base / name / "mod.rs"
        if name not in overrides and not target.is_file():
            raise ValueError(f"Missing upstream LibJS Rust module: {name}")
        replacement = f"#[path = {literal(target)}]\n{declaration}"
        replacements.append((match.group(), replacement))
        return replacement

    composed = re.sub(declarations, replace, data, flags=re.MULTILINE)
    restored = composed
    for original, replacement in replacements:
        restored = restored.replace(replacement, original, 1)
    if restored != data or not replacements:
        raise ValueError("LibJS module composition did not preserve original source")
    return composed


def libjs_source(output):
    root = libjs_modules(
        (JS_SOURCE / "lib.rs").read_text(encoding="utf-8"),
        JS_SOURCE,
        {"unicode": output / "js-unicode.rs"},
    )
    # A path attribute on a flat Rust module changes the search path for its
    # children. Rebase Unicode's declarations from its original child directory.
    unicode = libjs_modules(
        (JS_SOURCE / "unicode.rs").read_text(encoding="utf-8"), JS_SOURCE / "unicode", {}
    )
    root += (
        f"\n#[cfg(not(test))]\nextern crate self as libjs_for_mite;\n#[cfg(not(test))]\n"
        f"#[path = {literal(MODULE_GRAPH)}]\nmod mite_module_graph;\n"
    )
    return {"js.rs": root.encode(), "js-unicode.rs": unicode.encode()}


def prepare(output, driver, chain="", check=False):
    inputs = {str(SOURCE / name): expected for name, expected in PIN.items()}
    inputs[str(JS_SOURCE / "lib.rs")] = JS_ROOT_PIN
    inputs[str(JS_SOURCE / "unicode.rs")] = JS_UNICODE_PIN
    inputs.update(
        {str(title_bar.SOURCE / name): expected for name, expected in title_bar.PINS.items()}
    )
    for filename, expected in inputs.items():
        if digest(Path(filename).read_bytes()) != expected:
            raise ValueError(f"Review Rust origin adapter after upstream update: {filename}")
    owned = [
        Path(__file__),
        Path(title_bar.__file__),
        ROOT / "tooling/rust-origin/driver.py",
        ROOT / "tooling/rust-origin/Driver.cpp",
        ROOT / "firefly/native/protocol/rust/origin_policy.rs",
        MODULE_GRAPH,
    ]
    inputs.update({str(path.resolve()): digest(path.read_bytes()) for path in owned})
    provenance = digest(json.dumps({"inputs": inputs, "chain": chain}, sort_keys=True).encode())
    origin = origin_source((SOURCE / "origin.rs").read_text(encoding="utf-8"))
    for invalid in ["", (SOURCE / "origin.rs").read_text(encoding="utf-8") + SEAM]:
        try:
            origin_source(invalid)
        except ValueError:
            pass
        else:
            raise AssertionError("Ambiguous Rust origin seam accepted")
    root = module_source((SOURCE / "lib.rs").read_text(encoding="utf-8"), output, provenance)
    planned = {
        "lib.rs": root.encode(),
        "origin.rs": origin.encode(),
        "ffi.rs": module_source(
            (SOURCE / "ffi.rs").read_text(encoding="utf-8"), output, provenance, ffi=True
        ).encode(),
    }
    planned.update(
        {name: text.encode() for name, text in title_bar.compose(output, literal).items()}
    )
    planned.update(libjs_source(output))
    config = {
        "schema": 1,
        "kind": "firefly-rust-origin-driver",
        "original": str(SOURCE / "lib.rs"),
        "adapted": str(output / "lib.rs"),
        "web_original": str(title_bar.SOURCE / "lib.rs"),
        "web_adapted": str(output / "web.rs"),
        "js_original": str(JS_SOURCE / "lib.rs"),
        "js_adapted": str(output / "js.rs"),
        "driver": str(driver),
        "chain": chain,
        "files": inputs | {str(output / name): digest(data) for name, data in planned.items()},
    }
    planned["config.json"] = (json.dumps(config, indent=2) + "\n").encode()
    header = "".join(
        f"#define {key} {json.dumps(value, ensure_ascii=False)}\n"
        for key, value in {
            "FIREFLY_DRIVER_PYTHON": sys.executable,
            "FIREFLY_DRIVER_SCRIPT": str(ROOT / "tooling/rust-origin/driver.py"),
            "FIREFLY_DRIVER_CONFIG": str(output / "config.json"),
        }.items()
    )
    planned["DriverConfig.h"] = header.encode()
    output.mkdir(parents=True, exist_ok=True)
    for name, data in planned.items():
        target = output / name
        if not target.exists() or target.read_bytes() != data:
            if check:
                raise ValueError(f"Generated Rust origin output drift: {target}")
            target.write_bytes(data)
    print("PASS pinned Rust origin/root composition, module ownership and exact source restoration")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--driver", type=Path, required=True)
    parser.add_argument("--chain", default="")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    prepare(args.output.resolve(), args.driver.absolute(), args.chain, args.check)


if __name__ == "__main__":
    main()
