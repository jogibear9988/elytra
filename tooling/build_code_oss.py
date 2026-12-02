#!/usr/bin/env python3
"""Compile the pinned, explicitly partial Code-OSS sample for native Firefly packaging.

Node/pnpm/esbuild are build tools only. The staged application runs on Firefly/Mite;
this command neither packages a Node runtime nor establishes desktop acceptance.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
PIN = ROOT / "tooling/code_oss/builtin-extensions-pin.json"
DEVICE_ID_PIN = ROOT / "vendor/deviceid/manifest.json"
INVENTORY = "ELYTRA-SAMPLE-FILES.json"
JSON_BUILTIN_MODE = "partial-static-and-json"
JSON_BUILTIN_ID = "vscode.json-language-features"
JSON_BUILTIN_LOCATION = Path("extensions/json-language-features")

ADAPTERS = (
    "policy-watcher",
    "parcel-watcher",
    "spdlog",
    "pty",
    "native-keymap",
    "sqlite",
    "undici",
    "fs-copyfile",
)
FOUNDRY_VERSION = "2.2.1"
FOUNDRY_LOADER_SHA256 = "31acde9498a0899f8098ccc30a3e8959790d621adc601f8bd08b5a2a5bb1eb9e"
FOUNDRY_TARGETS = {"darwin-arm64", "linux-arm64", "linux-x64", "win32-arm64", "win32-x64"}
FOUNDRY_BINARIES = {".node", ".dll", ".dylib", ".so"}
RIPGREP_VERSION = "1.18.0"
RIPGREP_LOADER_SHA256 = "30672bc932ac56dbdef15c88b205565697db2c5bbed3607d3d46d6f8478f200f"
RIPGREP_PLATFORMS = {"darwin", "linux", "win32"}
ENTRY = """/** Owned launcher for the explicitly partial local Code-OSS sample. */
process.env.VSCODE_DEV = '1';
process.env.ELYTRA_CODE_OSS_LOCAL_DESKTOP = '1';
// Code-OSS requests suppression of the OS crash handler, which Firefly rejects.
process.argv.splice(2, 0, '--disable-crash-reporter');
if (process.platform === 'win32') {
  const { registerHooks } = await import('node:module');
  const storageURL = new URL('./node_modules/@vscode/deviceid/dist/storage.js', import.meta.url).href;
  registerHooks({
    resolve(specifier, context, nextResolve) {
      if (
        specifier === '../build/Release/windows.node' &&
        context.parentURL === storageURL &&
        context.conditions.includes('require')
      ) {
        return { url: 'mite-host:firefly-device-id-registry', shortCircuit: true };
      }
      return nextResolve(specifier, context);
    }
  });
}
await import('./src/main.js');
"""


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(chunk)
    return value.hexdigest()


def physical(path, check):
    try:
        status = path.lstat()
    except FileNotFoundError:
        return False
    return check(status.st_mode) and not (
        getattr(status, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
    )


def prune_foundry_prebuilds(application):
    """Drop foreign binary images from the reviewed platform-selecting SDK."""
    modules = application / "node_modules"
    package = modules / "foundry-local-sdk"
    metadata = package / "package.json"
    loader = package / "dist/detail/native.js"
    directories = (modules, package, package / "dist", loader.parent, package / "prebuilds")
    if not all(physical(path, stat.S_ISDIR) for path in directories) or not all(
        physical(path, stat.S_ISREG) for path in (metadata, loader)
    ):
        return None
    info = json.loads(metadata.read_text(encoding="utf-8"))
    if (
        info.get("name") != "foundry-local-sdk"
        or info.get("version") != FOUNDRY_VERSION
        or digest(loader) != FOUNDRY_LOADER_SHA256
    ):
        return None  # Keep the complete package when the reviewed loader drifts.

    dependencies = json.loads((application / "ELYTRA-DEPENDENCIES.json").read_text())
    target = f"{dependencies['platform']}-{dependencies['architecture']}"
    prebuilds = package / "prebuilds"
    if target not in FOUNDRY_TARGETS or not physical(prebuilds / target, stat.S_ISDIR):
        return None

    foreign = []
    for directory in sorted(prebuilds.iterdir()):
        if directory.name == target or directory.name not in FOUNDRY_TARGETS:
            continue
        if not physical(directory, stat.S_ISDIR):
            return None
        for file in sorted(directory.iterdir()):
            if file.suffix.lower() not in FOUNDRY_BINARIES:
                continue
            status = file.lstat()
            if not stat.S_ISREG(status.st_mode) or (
                getattr(status, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
            ):
                return None
            foreign.append((file, status.st_size))
    for file, _ in foreign:
        file.unlink()
    return {
        "package": f"foundry-local-sdk@{FOUNDRY_VERSION}",
        "selectedTarget": target,
        "removedFiles": len(foreign),
        "removedBytes": sum(size for _, size in foreign),
    }


def prune_ripgrep_binaries(application):
    """Keep ripgrep executables for the staged OS and preserve the package's arch override."""
    modules = application / "node_modules"
    scope = modules / "@vscode"
    package = scope / "ripgrep-universal"
    metadata = package / "package.json"
    loader = package / "lib/index.js"
    binaries = package / "bin"
    if not all(
        physical(path, stat.S_ISDIR) for path in (modules, scope, package, loader.parent, binaries)
    ) or not all(physical(path, stat.S_ISREG) for path in (metadata, loader)):
        return None

    info = json.loads(metadata.read_text(encoding="utf-8"))
    if (
        info.get("name") != "@vscode/ripgrep-universal"
        or info.get("version") != RIPGREP_VERSION
        or digest(loader) != RIPGREP_LOADER_SHA256
    ):
        return None

    dependencies = json.loads((application / "ELYTRA-DEPENDENCIES.json").read_text())
    platform = dependencies["platform"]
    architecture = dependencies["architecture"]
    if platform not in RIPGREP_PLATFORMS:
        return None

    native = binaries / f"{platform}-{architecture}"
    executable = "rg.exe" if platform == "win32" else "rg"
    if not physical(native, stat.S_ISDIR) or not physical(native / executable, stat.S_ISREG):
        return None

    foreign_platforms = RIPGREP_PLATFORMS - {platform}
    foreign = []
    for directory in sorted(binaries.iterdir()):
        os_name, separator, arch = directory.name.partition("-")
        if not separator or not arch or os_name not in foreign_platforms:
            continue
        if not physical(directory, stat.S_ISDIR):
            return None
        binary = directory / ("rg.exe" if os_name == "win32" else "rg")
        if os.path.lexists(binary):
            if not physical(binary, stat.S_ISREG):
                return None
            foreign.append((binary, binary.stat().st_size))

    for binary, _ in foreign:
        binary.unlink()
    return {
        "package": f"@vscode/ripgrep-universal@{RIPGREP_VERSION}",
        "selectedPlatform": platform,
        "removedFiles": len(foreign),
        "removedBytes": sum(size for _, size in foreign),
    }


def run(*args):
    subprocess.run(list(map(str, args)), cwd=ROOT, check=True)


def inventory(root, *, physical_only=False):
    """Seal physical files and, where supported, internal dependency/renderer aliases."""
    records = []
    for item in sorted(root.rglob("*")):
        name = item.relative_to(root).as_posix()
        status = item.lstat()
        mode = status.st_mode
        is_symlink = stat.S_ISLNK(mode)
        attributes = getattr(status, "st_file_attributes", 0)
        is_reparse = bool(attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT)
        if physical_only and (is_reparse or is_symlink):
            raise ValueError("Code-OSS physical layout contains a link: " + name)
        if item.name == ".DS_Store" or name in (INVENTORY, "BUILD.json"):
            continue
        if is_reparse and not is_symlink:
            raise ValueError("Unsupported Code-OSS reparse point: " + name)
        if is_symlink:
            target = os.readlink(item)
            if os.path.isabs(target) or not item.resolve(strict=True).is_relative_to(root):
                raise ValueError("Code-OSS sample symlink escapes stage: " + name)
            records.append({"path": name, "symlink": target})
        elif stat.S_ISREG(mode):
            records.append(
                {
                    "path": name,
                    "bytes": status.st_size,
                    "sha256": digest(item),
                    "executable": bool(mode & 0o111),
                }
            )
        elif not stat.S_ISDIR(mode):
            raise ValueError("Unsupported Code-OSS sample entry: " + name)
    return records


def verify_sample(application, *, require_physical=False):
    application = application.resolve(strict=True)
    # These are provenance/entry authorities, not dependency aliases. Reject all
    # metadata links before reading any of them, even links back into this stage;
    # otherwise excluded inventory records could depend on external mutable files.
    for name in ("BUILD.json", INVENTORY, "ELYTRA-COMPILE.json", "package.json", "main.mjs"):
        path = application / name
        if path.is_symlink() or not path.is_file():
            raise ValueError("Code-OSS sample requires physical metadata: " + name)
    metadata = json.loads((application / "BUILD.json").read_text())
    pin = json.loads(PIN.read_text())
    with_json = metadata.get("builtinExtensions") == JSON_BUILTIN_MODE
    if (
        metadata.get("schema") != 1
        or metadata.get("kind") != "firefly-code-oss-sample"
        or metadata.get("upstream")
        != {key: pin[key] for key in ("repository", "revision", "archiveSha256")}
        or metadata.get("runtime") != "firefly"
        or metadata.get("electronCompat") is not True
        or metadata.get("desktopAcceptance") != "not-established-by-build"
        or metadata.get("builtinExtensions") not in ("partial-static-only", JSON_BUILTIN_MODE)
        or metadata.get("compiledExtensions", []) != ([JSON_BUILTIN_ID] if with_json else [])
        or metadata.get("staticExtensionCount") != pin["staticCount"]
        or metadata.get("unbuiltExtensionCount") != pin["needsBuildCount"] - int(with_json)
        or metadata.get("compileSha256") != digest(application / "ELYTRA-COMPILE.json")
        or metadata.get("inventorySha256") != digest(application / INVENTORY)
        or (application / "main.mjs").is_symlink()
        or (application / "main.mjs").read_text() != ENTRY
    ):
        raise ValueError("Code-OSS sample identity or launch policy differs")
    if with_json:
        receipt = application / "ELYTRA-BUILTIN-EXTENSIONS.json"
        if not physical(receipt, stat.S_ISREG):
            raise ValueError("Missing physical Code-OSS built-in receipt")
        package = json.loads(receipt.read_text())
        if (
            package.get("mode") != JSON_BUILTIN_MODE
            or package.get("revision") != pin["revision"]
            or not all(
                physical(application / JSON_BUILTIN_LOCATION / name, stat.S_ISREG)
                for name in pin["jsonDesktopFiles"]
            )
            or digest(application / JSON_BUILTIN_LOCATION / "package.json")
            != pin["jsonDesktopManifestSha256"]
        ):
            raise ValueError("Missing or altered bundled desktop JSON extension files")
    compiled = json.loads((application / "ELYTRA-COMPILE.json").read_text())
    if (
        compiled.get("schema") != 1
        or compiled.get("kind") != "diagnostic-source-tree"
        or compiled.get("adaptations", {}).get("revision") != pin["revision"]
        or not compiled.get("rendererAssets")
        or not compiled.get("nls")
        or len(compiled.get("packageAdaptations", [])) != len(ADAPTERS)
        or not (application / "src/main.js").is_file()
    ):
        raise ValueError("Code-OSS compiler inputs or required build modes differ")
    physical_layout = compiled.get("physicalRendererOutput") is True
    if require_physical and not physical_layout:
        raise ValueError("Windows packaging requires a physical Code-OSS renderer output")
    files = inventory(application, physical_only=physical_layout)
    if json.loads((application / INVENTORY).read_text()) != files:
        raise ValueError("Code-OSS sample payload drifted after compilation")
    if with_json:
        prefix = JSON_BUILTIN_LOCATION.as_posix() + "/"
        extension_files = {
            file["path"].removeprefix(prefix): file.get("bytes", 0)
            for file in files
            if file["path"].startswith(prefix)
        }
        if set(extension_files) != set(pin["jsonDesktopFiles"]) or not all(
            extension_files.values()
        ):
            raise ValueError("Bundled JSON extension must contain its owned physical files")
    # The original package is a runtime compatibility input. A newly sealed
    # inventory must not legitimize an older rewritten UUID or storage loader.
    pinned = json.loads(DEVICE_ID_PIN.read_text(encoding="utf-8"))
    package = (application / "node_modules" / pinned["package"]).resolve()
    if not package.is_relative_to(application / "node_modules"):
        raise ValueError("Code-OSS device ID package escapes node_modules")
    for name, record in pinned["files"].items():
        target = (package / name).resolve()
        if (
            not target.is_relative_to(package)
            or not target.is_file()
            or digest(target) != record["sha256"]
        ):
            raise ValueError("Code-OSS original device ID file differs: " + name)
    if physical_layout:

        def tree(prefix):
            return {
                file["path"].removeprefix(prefix): (file["bytes"], file["sha256"])
                for file in files
                if file["path"].startswith(prefix)
            }

        if tree("out/") != tree("src/"):
            raise ValueError("Code-OSS physical renderer output differs from its source tree")
    return metadata


def prepare_source(source, pin):
    fresh = not source.exists()
    if fresh:
        source.parent.mkdir(parents=True, exist_ok=True)
        run("git", "clone", "--no-checkout", "--depth", "1", pin["repository"], source)
    # git -C can walk upward from an extracted/non-repository directory. Never
    # query or mutate that enclosing checkout on behalf of the requested source.
    repository = subprocess.check_output(
        ["git", "-C", source, "rev-parse", "--show-toplevel"], text=True
    ).strip()
    if Path(repository).resolve() != source.resolve():
        raise ValueError("Code-OSS source is not the root of its own Git checkout")
    remote = subprocess.check_output(
        ["git", "-C", source, "remote", "get-url", "origin"], text=True
    ).strip()
    if remote != pin["repository"]:
        raise ValueError("Code-OSS source remote differs from pin")
    changes = subprocess.check_output(
        [
            "git",
            "-C",
            source,
            "status",
            "--porcelain",
            "--untracked-files=normal",
            "--",
            ".",
            ":(exclude,glob)**/.DS_Store",
        ],
        text=True,
    )
    if changes and not fresh:
        raise ValueError("Code-OSS source has local changes")
    run("git", "-C", source, "fetch", "--depth", "1", "origin", pin["revision"])
    # Upstream marks text=auto; disabling autocrlf alone still uses native EOL.
    run(
        "git",
        "-C",
        source,
        "-c",
        "core.autocrlf=false",
        "-c",
        "core.eol=lf",
        "checkout",
        "--detach",
        pin["revision"],
    )


def archive_file(path, pin):
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        temporary = path.with_name(path.name + ".download")
        # Exclusive creation avoids adopting or overwriting another stage's download.
        with temporary.open("xb") as destination:
            with urllib.request.urlopen(pin["archiveUrl"], timeout=60) as source:
                remaining = pin["archiveBytes"]
                while remaining:
                    chunk = source.read(min(1024 * 1024, remaining))
                    if not chunk:
                        raise ValueError("Truncated pinned Code-OSS archive")
                    destination.write(chunk)
                    remaining -= len(chunk)
                if source.read(1):
                    raise ValueError("Code-OSS archive exceeds its pin")
        if digest(temporary) != pin["archiveSha256"]:
            raise ValueError("Code-OSS archive hash differs")
        temporary.rename(path)
    if (
        path.is_symlink()
        or path.stat().st_size != pin["archiveBytes"]
        or digest(path) != pin["archiveSha256"]
    ):
        raise ValueError("Code-OSS archive differs from pin")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=ROOT / "build/code-oss-source")
    parser.add_argument("--output", type=Path, default=ROOT / "build/code-oss-app")
    parser.add_argument("--dependencies", type=Path, default=ROOT / "build/code-oss-dependencies")
    parser.add_argument("--overlay", type=Path, default=ROOT / "build/code-oss-release-overlay")
    parser.add_argument("--archive", type=Path, default=ROOT / "build/code-oss-source.tar.gz")
    parser.add_argument(
        "--with-json-extension",
        action="store_true",
        help="Also bundle the original desktop JSON language extension",
    )
    args = parser.parse_args()
    paths = [
        getattr(args, key).resolve() for key in ("source", "output", "dependencies", "overlay")
    ]
    for index, path in enumerate(paths):
        for other in paths[index + 1 :]:
            if path == other or path in other.parents or other in path.parents:
                parser.error("Source, output, dependencies and overlay must be separate trees")
    source, output, dependencies, overlay = paths
    for path in (output, overlay):
        if path.exists():
            parser.error("Refusing existing output: " + str(path))
        path.parent.mkdir(parents=True, exist_ok=True)
    if not shutil.which("node"):
        parser.error("Pinned Node build tooling is required")
    pin = json.loads(PIN.read_text())
    prepare_source(source, pin)
    if not dependencies.exists():
        dependencies.parent.mkdir(parents=True, exist_ok=True)
        run(
            "node",
            "tooling/code_oss/dependencies.mjs",
            "--source",
            source,
            "--output",
            dependencies,
        )
    run(
        sys.executable,
        "tooling/code_oss/overlay.py",
        "--source",
        source,
        "--output",
        overlay,
        "--libjs-cache",
        "--libjs-engine",
        "--local-desktop",
    )
    run(
        "node",
        "tooling/code_oss/compile.mjs",
        "--source",
        source,
        "--output",
        output,
        "--dependencies",
        dependencies,
        "--overlay",
        overlay,
        "--nls",
        "--renderer-assets",
        *(["--physical-renderer-output"] if os.name == "nt" else []),
        *("--mite-" + name for name in ADAPTERS),
    )
    archive = args.archive.resolve()
    archive_file(archive, pin)
    run(
        sys.executable,
        "tooling/code_oss/builtin-extensions.py",
        "--archive",
        archive,
        "--static-source",
        source,
        "--stage",
        output,
        "--action",
        "stage-static",
        *(["--with-json-extension"] if args.with_json_extension else []),
    )
    (output / "main.mjs").write_text(ENTRY)
    licenses = output / "licenses"
    licenses.mkdir()
    for name in ("LICENSE.txt", "ThirdPartyNotices.txt", "ELYTRA-LICENSE.txt"):
        shutil.copy2(output / name, licenses / name)
    pruned = prune_foundry_prebuilds(output)
    ripgrep_pruning = prune_ripgrep_binaries(output)
    (output / INVENTORY).write_text(
        json.dumps(inventory(output, physical_only=os.name == "nt"), indent=2) + "\n"
    )
    metadata = {
        "schema": 1,
        "kind": "firefly-code-oss-sample",
        "runtime": "firefly",
        "electronCompat": True,
        "upstream": {key: pin[key] for key in ("repository", "revision", "archiveSha256")},
        "compileSha256": digest(output / "ELYTRA-COMPILE.json"),
        "inventorySha256": digest(output / INVENTORY),
        "builtinExtensions": JSON_BUILTIN_MODE
        if args.with_json_extension
        else "partial-static-only",
        **({"compiledExtensions": [JSON_BUILTIN_ID]} if args.with_json_extension else {}),
        "staticExtensionCount": pin["staticCount"],
        "unbuiltExtensionCount": pin["needsBuildCount"] - int(args.with_json_extension),
        "desktopAcceptance": "not-established-by-build",
        "limitations": [
            "webviews",
            "remote",
            "display-capture",
            "engine-code-cache",
            "unbuilt-runtime-extensions",
            "native-addon-ABI",
        ],
    }
    if pruned is not None:
        metadata["nativePrebuildPruning"] = pruned
    if ripgrep_pruning is not None:
        metadata["ripgrepPruning"] = ripgrep_pruning
    (output / "BUILD.json").write_text(json.dumps(metadata, indent=2) + "\n")
    verify_sample(output)
    print("Compiled partial native Firefly Code-OSS sample:", output)


if __name__ == "__main__":
    main()
