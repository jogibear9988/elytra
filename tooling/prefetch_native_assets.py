"""Verify and install pinned assets from the official GitHub release API."""

from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
from urllib.parse import urlsplit
from urllib.request import HTTPRedirectHandler, Request, build_opener

VERSION = "10.49"
PORT_VERSION = 3
RELEASE_HOST = "release-assets.githubusercontent.com"


@dataclass(frozen=True)
class ReleaseAsset:
    filename: str
    api: str
    size: int
    sha512: str

    def verify(self, data):
        if len(data) != self.size or hashlib.sha512(data).hexdigest() != self.sha512:
            raise ValueError(f"{self.filename} does not match the pinned vcpkg SHA-512")


PCRE2 = ReleaseAsset(
    f"pcre2-{VERSION}.tar.gz",
    "https://api.github.com/repos/PCRE2Project/pcre2/releases/assets/595404214",
    2880625,
    "6cfd9f824837078bea959ea89c1494950987892ec9b8546691b1aa94fde37c60429c4711c55f9a629c8a6a86bb6ebae738b3a0ebf6e42c70ab008ec6c394aca0",
)


class ReleaseRedirect(HTTPRedirectHandler):
    def __init__(self, api):
        self.api = api

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        target = urlsplit(newurl)
        if req.full_url != self.api or target.scheme != "https" or target.netloc != RELEASE_HOST:
            raise ValueError("Unexpected GitHub release asset redirect")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def git_object(vcpkg, ref):
    return subprocess.check_output(["git", "-C", str(vcpkg), "show", ref], timeout=15)


def uses_pinned_release(root, vcpkg):
    manifest = json.loads((root / "vendor/ladybird/vcpkg.json").read_bytes())
    baseline = manifest["builtin-baseline"]
    selected = json.loads(git_object(vcpkg, baseline + ":versions/baseline.json"))["default"][
        "pcre2"
    ]
    if selected != {"baseline": VERSION, "port-version": PORT_VERSION}:
        return False

    versions = json.loads(git_object(vcpkg, baseline + ":versions/p-/pcre2.json"))["versions"]
    (port,) = [
        item["git-tree"]
        for item in versions
        if item.get("version") == VERSION and item.get("port-version") == PORT_VERSION
    ]
    source = git_object(vcpkg, port + ":portfile.cmake").decode()
    if 'FILENAME "pcre2-${VERSION}.tar.gz"' not in source or "SHA512 " + PCRE2.sha512 not in source:
        raise ValueError("Pinned PCRE2 port archive no longer matches the release asset")
    return True


def fetch(asset):
    request = Request(
        asset.api,
        headers={
            "Accept": "application/octet-stream",
            "User-Agent": "Elytra-native-assets",
        },
    )
    try:
        with build_opener(ReleaseRedirect(asset.api)).open(request, timeout=30) as response:
            data = response.read(asset.size + 1)
    except (OSError, ValueError):
        # A redirect URL may contain a time-limited signature. Keep it out of CI logs.
        raise RuntimeError(
            f"Unable to download the official {asset.filename} release asset"
        ) from None
    return data


def install_release_asset(asset, target, *, executable=False, replace_existing=False):
    if target.is_symlink() or (target.exists() and not target.is_file()):
        raise ValueError(f"{asset.filename} cache entry must be a physical file")
    if target.is_file():
        try:
            with target.open("rb") as stream:
                asset.verify(stream.read(asset.size + 1))
            if executable and not os.access(target, os.X_OK):
                raise ValueError(f"Verified {asset.filename} must have execute permission")
        except ValueError:
            if not replace_existing:
                raise
        else:
            print(f"Verified cached {asset.filename} release asset", flush=True)
            return

    data = fetch(asset)
    asset.verify(data)
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(
        prefix=".release-asset-", dir=target.parent, delete=False
    ) as file:
        temporary = Path(file.name)
        try:
            file.write(data)
            file.close()
            if executable:
                temporary.chmod(0o755)
            os.replace(temporary, target)
        finally:
            temporary.unlink(missing_ok=True)
    print(f"Installed official {asset.filename} with the pinned SHA-512", flush=True)


def prefetch(root, vcpkg):
    if not uses_pinned_release(root, vcpkg):
        print("PCRE2 port changed; using vcpkg's normal download", flush=True)
        return
    downloads = Path(os.environ.get("VCPKG_DOWNLOADS") or vcpkg / "downloads")
    install_release_asset(PCRE2, downloads / PCRE2.filename)
