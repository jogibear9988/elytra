#!/usr/bin/env python3
"""Source-only sample integrity controls, not native package or editor acceptance."""

import _support

import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from unittest.mock import patch

from package_macos import stage_bundle
from build_code_oss import (
    ADAPTERS,
    DEVICE_ID_PIN,
    ENTRY,
    INVENTORY,
    PIN,
    digest,
    inventory,
    prepare_source,
    prune_foundry_prebuilds,
    prune_ripgrep_binaries,
    verify_sample,
)


def rejected(operation):
    try:
        operation()
    except (ValueError, OSError):
        return
    raise AssertionError("Altered/unowned sample accepted")


def fixture(root, *, physical=False):
    pin = json.loads(PIN.read_text())
    (root / "src").mkdir(exist_ok=True)
    (root / "main.mjs").write_text(ENTRY)
    (root / "package.json").write_text(json.dumps({"name": "synthetic-code-oss-control"}))
    (root / "src/main.js").write_text("// Synthetic source-control input, not a native app.\n")
    (root / "LICENSE.txt").write_text("fixture notice\n")
    device_id_pin = json.loads(DEVICE_ID_PIN.read_text(encoding="utf-8"))
    for name in device_id_pin["files"]:
        target = root / "node_modules" / device_id_pin["package"] / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(DEVICE_ID_PIN.parent / name, target)
    (root / "ELYTRA-COMPILE.json").write_text(
        json.dumps(
            {
                "schema": 1,
                "kind": "diagnostic-source-tree",
                "adaptations": {"revision": pin["revision"]},
                "rendererAssets": {"fixture": True},
                **({"physicalRendererOutput": True} if physical else {}),
                "nls": {"fixture": True},
                "packageAdaptations": [{"fixture": name} for name in ADAPTERS],
            }
        )
    )
    if physical and not (root / "out").exists():
        (root / "out").mkdir()
        (root / "out/main.js").write_bytes((root / "src/main.js").read_bytes())
    (root / INVENTORY).write_text(json.dumps(inventory(root)))
    metadata = {
        "schema": 1,
        "kind": "firefly-code-oss-sample",
        "runtime": "firefly",
        "electronCompat": True,
        "upstream": {key: pin[key] for key in ("repository", "revision", "archiveSha256")},
        "compileSha256": digest(root / "ELYTRA-COMPILE.json"),
        "inventorySha256": digest(root / INVENTORY),
        "builtinExtensions": "partial-static-only",
        "staticExtensionCount": pin["staticCount"],
        "unbuiltExtensionCount": pin["needsBuildCount"],
        "desktopAcceptance": "not-established-by-build",
    }
    (root / "BUILD.json").write_text(json.dumps(metadata))
    return metadata


def check_macos_package_seal(root):
    source = root / "app"
    source.mkdir(parents=True)
    metadata = fixture(source)
    assert verify_sample(source) == metadata

    # Simulate another valid stage replacing the sample after initial verification.
    (source / "src/main.js").write_text("// A different, resealed sample.\n")
    (source / INVENTORY).write_text(json.dumps(inventory(source)))
    replacement = metadata | {"inventorySha256": digest(source / INVENTORY)}
    (source / "BUILD.json").write_text(json.dumps(replacement))
    assert verify_sample(source) == replacement

    sdk = root / "sdk"
    helper = sdk / "FireflyRuntimeHelper.app/Contents/MacOS/WebContent"
    helper.parent.mkdir(parents=True)
    helper.touch()
    (sdk / "bin/Ladybird.app/Contents/Resources").mkdir(parents=True)
    with (
        patch("native_package.runtime_options.verify_electron_compat"),
        patch("package_macos.helper_inventory", return_value={"WebContent": helper.name}),
        patch("package_macos.stage_runtime_icu_data"),
    ):
        try:
            stage_bundle(
                sdk,
                source,
                root / "Code-OSS.app",
                "Code-OSS",
                "org.elytra.CodeOSS",
                "0.1.0",
                root / "licenses",
                "production",
                True,
                electron_compat=True,
                code_oss_metadata=metadata,
            )
        except ValueError as error:
            assert "differs from the verified source metadata" in str(error), error
        else:
            raise AssertionError("Package accepted a resealed replacement Code-OSS sample")


def check_resealed_device_id(root):
    root.mkdir()
    original_metadata = fixture(root)
    target = root / "node_modules/@vscode/deviceid/dist/devdeviceid.js"
    target.write_bytes(target.read_bytes() + b"\n// rewrote UUID loader\n")
    (root / INVENTORY).write_text(json.dumps(inventory(root)))
    (root / "BUILD.json").write_text(
        json.dumps(original_metadata | {"inventorySha256": digest(root / INVENTORY)})
    )
    try:
        verify_sample(root)
    except ValueError as error:
        assert str(error) == "Code-OSS original device ID file differs: dist/devdeviceid.js"
    else:
        raise AssertionError("Resealed replacement for the original device ID package accepted")


def check_claimed_json_extension(root):
    root.mkdir()
    original_metadata = fixture(root)
    metadata = original_metadata | {
        "builtinExtensions": "partial-static-and-json",
        "compiledExtensions": ["vscode.json-language-features"],
        "unbuiltExtensionCount": original_metadata["unbuiltExtensionCount"] - 1,
    }
    (root / "BUILD.json").write_text(json.dumps(metadata))
    # A profile declaration and intact old inventory cannot create the built-in.
    rejected(lambda: verify_sample(root))
    pin = json.loads(PIN.read_text())
    receipt = {"mode": "partial-static-and-json", "revision": pin["revision"]}
    (root / "ELYTRA-BUILTIN-EXTENSIONS.json").write_text(json.dumps(receipt))
    location = root / "extensions/json-language-features"
    for name in pin["jsonDesktopFiles"]:
        target = location / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text("unowned substituted content")
    (root / INVENTORY).write_text(json.dumps(inventory(root)))
    (root / "BUILD.json").write_text(
        json.dumps(metadata | {"inventorySha256": digest(root / INVENTORY)})
    )
    rejected(lambda: verify_sample(root))


def check_default_entry(root):
    (root / "src").mkdir(parents=True)
    (root / "main.mjs").write_text(ENTRY)
    (root / "src/main.js").write_text(
        "console.log(JSON.stringify({ args: process.argv.slice(2), "
        "dev: process.env.VSCODE_DEV, desktop: process.env.ELYTRA_CODE_OSS_LOCAL_DESKTOP }));"
    )
    launch = subprocess.check_output(
        ["node", str(root / "main.mjs"), "--", "owned workspace"], text=True, timeout=10
    )
    assert json.loads(launch) == {
        "args": ["--disable-crash-reporter", "--", "owned workspace"],
        "dev": "1",
        "desktop": "1",
    }


def check_prebuild_pruning(root):
    package = root / "node_modules/foundry-local-sdk"
    loader = package / "dist/detail/native.js"
    loader.parent.mkdir(parents=True)
    loader.write_text("// fixture for the exact pinned loader")
    (package / "package.json").write_text(
        json.dumps({"name": "foundry-local-sdk", "version": "2.2.1"})
    )
    (root / "ELYTRA-DEPENDENCIES.json").write_text(
        json.dumps({"platform": "darwin", "architecture": "arm64"})
    )
    prebuilds = package / "prebuilds"
    host = prebuilds / "darwin-arm64"
    foreign = prebuilds / "win32-x64"
    for directory in (host, foreign):
        directory.mkdir(parents=True)
        (directory / "runtime.node").write_bytes(b"native fixture")
        (directory / "NOTICE.txt").write_bytes(b"notice fixture")
    assert prune_foundry_prebuilds(root) is None
    assert (foreign / "runtime.node").is_file(), "Unreviewed loader must retain all files"
    with patch("build_code_oss.FOUNDRY_LOADER_SHA256", digest(loader)):
        if os.name != "nt":
            outside = root / "outside.node"
            outside.write_bytes(b"outside package")
            link = foreign / "linked.node"
            link.symlink_to(outside)
            assert prune_foundry_prebuilds(root) is None
            assert (foreign / "runtime.node").is_file()
            assert outside.read_bytes() == b"outside package"
            link.unlink()
        assert prune_foundry_prebuilds(root) == {
            "package": "foundry-local-sdk@2.2.1",
            "selectedTarget": "darwin-arm64",
            "removedFiles": 1,
            "removedBytes": len(b"native fixture"),
        }
    assert (host / "runtime.node").read_bytes() == b"native fixture"
    assert (foreign / "NOTICE.txt").read_bytes() == b"notice fixture"
    assert not (foreign / "runtime.node").exists()


def check_ripgrep_pruning(root):
    package = root / "node_modules/@vscode/ripgrep-universal"
    loader = package / "lib/index.js"
    loader.parent.mkdir(parents=True)
    loader.write_text("// fixture for the exact pinned ripgrep loader")
    (package / "package.json").write_text(
        json.dumps({"name": "@vscode/ripgrep-universal", "version": "1.18.0"})
    )
    (package / "LICENSE").write_text("retained license")
    (root / "ELYTRA-DEPENDENCIES.json").write_text(
        json.dumps({"platform": "darwin", "architecture": "arm64"})
    )
    bins = package / "bin"
    native = bins / "darwin-arm64/rg"
    translated = bins / "darwin-x64/rg"
    foreign = bins / "win32-x64/rg.exe"
    unknown = bins / "other-x64/rg"
    for file in (native, translated, foreign, unknown):
        file.parent.mkdir(parents=True)
        file.write_bytes(b"fixture")
    assert prune_ripgrep_binaries(root) is None
    with patch("build_code_oss.RIPGREP_LOADER_SHA256", digest(loader)):
        if os.name != "nt":
            foreign.unlink()
            foreign.symlink_to(native)
            assert prune_ripgrep_binaries(root) is None
            assert foreign.is_symlink() and native.read_bytes() == b"fixture"
            foreign.unlink()
            foreign.write_bytes(b"fixture")

        assert prune_ripgrep_binaries(root) == {
            "package": "@vscode/ripgrep-universal@1.18.0",
            "selectedPlatform": "darwin",
            "removedFiles": 1,
            "removedBytes": len(b"fixture"),
        }
    assert not foreign.exists()
    assert all(file.is_file() for file in (native, translated, unknown, package / "LICENSE"))

    foreign.write_bytes(b"fixture")
    (root / "ELYTRA-DEPENDENCIES.json").write_text(
        json.dumps({"platform": "win32", "architecture": "x64"})
    )
    with patch("build_code_oss.RIPGREP_LOADER_SHA256", digest(loader)):
        assert prune_ripgrep_binaries(root) == {
            "package": "@vscode/ripgrep-universal@1.18.0",
            "selectedPlatform": "win32",
            "removedFiles": 2,
            "removedBytes": 2 * len(b"fixture"),
        }
    assert foreign.is_file() and unknown.is_file()
    assert not native.exists() and not translated.exists()


def check_checkout_line_endings():
    with tempfile.TemporaryDirectory(prefix="code-oss-source-eol-") as directory:
        root = Path(directory).resolve()
        upstream = root / "upstream"
        upstream.mkdir()
        package = b'{\n  "name": "code-oss-fixture"\n}\n'
        (upstream / ".gitattributes").write_bytes(b"* text=auto\n")
        (upstream / "package.json").write_bytes(package)
        environment = dict(
            os.environ,
            GIT_AUTHOR_NAME="Fixture",
            GIT_AUTHOR_EMAIL="fixture@example.test",
            GIT_COMMITTER_NAME="Fixture",
            GIT_COMMITTER_EMAIL="fixture@example.test",
        )
        subprocess.run(["git", "init", "-q", upstream], check=True)
        subprocess.run(["git", "-C", upstream, "-c", "core.eol=lf", "add", "."], check=True)
        subprocess.run(
            ["git", "-C", upstream, "-c", "commit.gpgsign=false", "commit", "-qm", "source"],
            env=environment,
            check=True,
        )
        revision = subprocess.check_output(
            ["git", "-C", upstream, "rev-parse", "HEAD"], text=True
        ).strip()
        pin = {"repository": upstream.as_uri(), "revision": revision}
        with patch.dict(
            os.environ,
            {"GIT_CONFIG_COUNT": "1", "GIT_CONFIG_KEY_0": "core.eol", "GIT_CONFIG_VALUE_0": "crlf"},
        ):
            control = root / "native-eol"
            subprocess.run(
                ["git", "clone", "-q", "--no-checkout", pin["repository"], control],
                check=True,
            )
            subprocess.run(
                [
                    "git",
                    "-C",
                    control,
                    "-c",
                    "core.autocrlf=false",
                    "checkout",
                    "-q",
                    "--detach",
                    revision,
                ],
                check=True,
            )
            assert (control / "package.json").read_bytes() == package.replace(b"\n", b"\r\n")

            reviewed = root / "reviewed-eol"
            prepare_source(reviewed, pin)
            assert (reviewed / "package.json").read_bytes() == package


def main():
    check_checkout_line_endings()
    with tempfile.TemporaryDirectory(prefix="code-oss-sample-control-") as directory:
        root = Path(directory).resolve()
        check_default_entry(root / "entry")
        check_macos_package_seal(root / "macos-package-seal")
        check_resealed_device_id(root / "resealed-device-id")
        check_claimed_json_extension(root / "claimed-json-extension")
        pruning = root / "prebuilds"
        pruning.mkdir()
        check_prebuild_pruning(pruning)
        check_ripgrep_pruning(root / "ripgrep")
        source = root / "source"
        source.mkdir()
        # A directory nested in another checkout must not lead git -C to fetch
        # or check out the parent, even when its remote would match Code-OSS.
        with (
            patch("build_code_oss.subprocess.check_output", return_value=str(root)) as read,
            patch("build_code_oss.run") as mutation,
        ):
            rejected(lambda: prepare_source(source, json.loads(PIN.read_text())))
            mutation.assert_not_called()
            assert read.call_count == 1
            assert read.call_args.args[0] == ["git", "-C", source, "rev-parse", "--show-toplevel"]
        source.rmdir()
        expected = fixture(root)
        assert verify_sample(root) == expected
        assert "OFFSCREEN" not in ENTRY and "DIAGNOSTIC" not in ENTRY
        for name in ("BUILD.json", INVENTORY, "ELYTRA-COMPILE.json", "package.json", "main.mjs"):
            target = root / name
            original = target.read_bytes()
            # Both an otherwise-valid internal metadata alias and an external
            # alias must fail at the physical-authority check, before JSON reads.
            for alias in (root / "metadata-alias", root.parent / (root.name + "-metadata-alias")):
                alias.write_bytes(original)
                target.unlink()
                # Real native links are required on Windows too; insufficient
                # symlink privileges fail this control rather than skipping it.
                target.symlink_to(alias)
                try:
                    verify_sample(root)
                except ValueError as error:
                    assert str(error) == "Code-OSS sample requires physical metadata: " + name
                else:
                    raise AssertionError("Metadata symlink accepted: " + name)
                finally:
                    target.unlink()
                    target.write_bytes(original)
                    alias.unlink()
            assert verify_sample(root) == expected
        for target in [root / "src/main.js", root / "LICENSE.txt", root / "main.mjs"]:
            original = target.read_bytes()
            target.write_bytes(original + b"// drift\n")
            rejected(lambda: verify_sample(root))
            target.write_bytes(original)
        extra = root / "unowned.js"
        extra.write_text("unexpected")
        rejected(lambda: verify_sample(root))
        extra.unlink()
        source = root / "src/main.js"
        original_mode = source.stat().st_mode
        original_inventory = inventory(root)
        try:
            source.chmod(original_mode | 0o111)
            observed_mode = source.stat().st_mode
            if observed_mode & 0o111 != original_mode & 0o111:
                rejected(lambda: verify_sample(root))
            else:
                # Windows chmod controls the read-only attribute, not executable
                # bits. Prove unchanged native metadata rather than inventing an
                # executable-bit change. PE/execute-ACL acceptance is separate.
                assert os.name == "nt", "POSIX executable-bit change was not applied"
                assert observed_mode == original_mode
                assert inventory(root) == original_inventory
                assert verify_sample(root) == expected
        finally:
            source.chmod(original_mode)
        assert source.stat().st_mode == original_mode
        link = root / "out"
        link.symlink_to("src", target_is_directory=True)
        fixture(root)
        verify_sample(root)
        link.unlink()
        link.symlink_to(root.parent, target_is_directory=True)
        rejected(lambda: inventory(root))
        link.unlink()
        packages = root / "node_modules/.pnpm/example/node_modules/example"
        packages.mkdir(parents=True)
        (packages / "index.js").write_text("// owned dependency fixture\n")
        # Win32 stores a relative symlink target verbatim; use the native path
        # separators rather than placing POSIX slash bytes in its reparse data.
        package_target = Path(".pnpm") / "example" / "node_modules" / "example"
        (root / "node_modules/example").symlink_to(package_target, target_is_directory=True)
        assert os.readlink(root / "node_modules/example") == str(package_target)
        fixture(root)
        verify_sample(root)
        metadata = json.loads((root / "BUILD.json").read_text())
        metadata["desktopAcceptance"] = "accepted"
        (root / "BUILD.json").write_text(json.dumps(metadata))
        rejected(lambda: verify_sample(root))
        physical = root / "physical"
        physical.mkdir()
        metadata = fixture(physical, physical=True)
        assert verify_sample(physical, require_physical=True) == metadata
        copied = physical / "out/main.js"
        copied.write_text("// Independently changed renderer copy.\n")
        fixture(physical, physical=True)
        rejected(lambda: verify_sample(physical, require_physical=True))
        copied.unlink()
        copied.symlink_to(Path("..") / "src/main.js")
        fixture(physical, physical=True)
        rejected(lambda: verify_sample(physical, require_physical=True))
        copied.unlink()
        copied.write_bytes((physical / "src/main.js").read_bytes())
        fixture(physical, physical=True)
        (physical / ".DS_Store").symlink_to("src/main.js")
        rejected(lambda: verify_sample(physical, require_physical=True))
    print("PASS sample source seals, launch policy, internal links and drift/escape refusals")


if __name__ == "__main__":
    main()
