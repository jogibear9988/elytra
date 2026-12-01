"""Fill the vcpkg download cache from the official, hash-pinned PCRE2 release."""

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
FILENAME = f"pcre2-{VERSION}.tar.gz"
API = "https://api.github.com/repos/PCRE2Project/pcre2/releases/assets/595404214"
RELEASE_HOST = "release-assets.githubusercontent.com"
SIZE = 2880625
SHA512 = "6cfd9f824837078bea959ea89c1494950987892ec9b8546691b1aa94fde37c60429c4711c55f9a629c8a6a86bb6ebae738b3a0ebf6e42c70ab008ec6c394aca0"


class ReleaseRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        target = urlsplit(newurl)
        if req.full_url != API or target.scheme != "https" or target.netloc != RELEASE_HOST:
            raise ValueError("Unexpected PCRE2 release asset redirect")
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
    if 'FILENAME "pcre2-${VERSION}.tar.gz"' not in source or "SHA512 " + SHA512 not in source:
        raise ValueError("Pinned PCRE2 port archive no longer matches the release asset")
    return True


def verify(data):
    if len(data) != SIZE or hashlib.sha512(data).hexdigest() != SHA512:
        raise ValueError("PCRE2 archive does not match the pinned vcpkg SHA-512")


def fetch():
    request = Request(
        API,
        headers={
            "Accept": "application/octet-stream",
            "User-Agent": "Elytra-native-assets",
        },
    )
    try:
        with build_opener(ReleaseRedirect()).open(request, timeout=30) as response:
            data = response.read(SIZE + 1)
    except (OSError, ValueError):
        # A redirect URL may contain a time-limited signature. Keep it out of CI logs.
        raise RuntimeError("Unable to download the official PCRE2 release asset") from None
    verify(data)
    return data


def prefetch(root, vcpkg):
    if not uses_pinned_release(root, vcpkg):
        print("PCRE2 port changed; using vcpkg's normal download", flush=True)
        return
    downloads = Path(os.environ.get("VCPKG_DOWNLOADS") or vcpkg / "downloads")
    target = downloads / FILENAME
    if target.is_symlink() or (target.exists() and not target.is_file()):
        raise ValueError("PCRE2 cache entry must be a physical file")
    if target.is_file():
        with target.open("rb") as stream:
            verify(stream.read(SIZE + 1))
        print("Verified cached PCRE2 release asset", flush=True)
        return

    data = fetch()
    downloads.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(prefix=".pcre2-", dir=downloads, delete=False) as file:
        temporary = Path(file.name)
        try:
            file.write(data)
            file.close()
            os.replace(temporary, target)
        finally:
            temporary.unlink(missing_ok=True)
    print("Cached official PCRE2 release asset with the pinned SHA-512", flush=True)
