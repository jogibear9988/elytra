"""Select the fixed Windows dav1d recipe from the pinned vcpkg registry."""

import json
import subprocess


def git_show(repository, path):
    return subprocess.check_output(["git", "-C", str(repository), "show", path])


def prepare_dav1d(vcpkg, build, manifest):
    """Use port revision 1 when Ladybird pins the unpatched 1.5.4 recipe."""
    if not any(
        entry.get("name") == "dav1d" and entry.get("version") == "1.5.4#0"
        for entry in manifest.get("overrides", [])
    ):
        return None

    versions = json.loads(git_show(vcpkg, "HEAD:versions/d-/dav1d.json"))["versions"]
    fixed = next(
        (
            entry
            for entry in versions
            if entry.get("version") == "1.5.4" and entry.get("port-version") == 1
        ),
        None,
    )
    if fixed is None:
        raise ValueError("The pinned vcpkg registry is missing the fixed dav1d 1.5.4#1 recipe")

    # vcpkg overlays take precedence over manifest overrides. Copy the
    # versioned port which already verifies and applies the upstream fix.
    tree = fixed["git-tree"]
    port = build / "windows-ports" / "dav1d"
    port.mkdir(parents=True, exist_ok=True)
    for name in ("vcpkg.json", "portfile.cmake", "usage"):
        target = port / name
        content = git_show(vcpkg, f"{tree}:{name}")
        if not target.is_file() or target.read_bytes() != content:
            target.write_bytes(content)

    return port
