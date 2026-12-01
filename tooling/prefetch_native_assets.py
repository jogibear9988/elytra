"""Verify and install pinned assets from official GitHub releases."""

from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
from urllib.error import HTTPError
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
    checksum: str
    algorithm: str = "sha512"
    direct: str = ""

    @property
    def digest_name(self):
        return {"sha512": "SHA-512", "sha256": "SHA-256"}[self.algorithm]

    def verify(self, source, destination=None):
        digest = hashlib.new(self.algorithm)
        remaining = self.size
        while remaining:
            chunk = source.read(min(remaining, 1024 * 1024))
            if not chunk:
                break
            digest.update(chunk)
            if destination is not None:
                destination.write(chunk)
            remaining -= len(chunk)
        if remaining or source.read(1) or digest.hexdigest() != self.checksum:
            raise ValueError(f"{self.filename} does not match the pinned {self.digest_name}")


PCRE2 = ReleaseAsset(
    f"pcre2-{VERSION}.tar.gz",
    "https://api.github.com/repos/PCRE2Project/pcre2/releases/assets/595404214",
    2880625,
    "6cfd9f824837078bea959ea89c1494950987892ec9b8546691b1aa94fde37c60429c4711c55f9a629c8a6a86bb6ebae738b3a0ebf6e42c70ab008ec6c394aca0",
    direct=f"https://github.com/PCRE2Project/pcre2/releases/download/pcre2-{VERSION}/pcre2-{VERSION}.tar.gz",
)


class ReleaseRedirect(HTTPRedirectHandler):
    def __init__(self, endpoint):
        self.endpoint = endpoint

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        target = urlsplit(newurl)
        if (
            req.full_url != self.endpoint
            or target.scheme != "https"
            or target.netloc != RELEASE_HOST
        ):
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
    if (
        'FILENAME "pcre2-${VERSION}.tar.gz"' not in source
        or "SHA512 " + PCRE2.checksum not in source
    ):
        raise ValueError("Pinned PCRE2 port archive no longer matches the release asset")
    return True


def open_release(asset):
    failures = []
    endpoints = [("asset API", asset.api)]
    if asset.direct:
        endpoints.append(("release download", asset.direct))

    for name, endpoint in endpoints:
        request = Request(
            endpoint,
            headers={
                "Accept": "application/octet-stream",
                "User-Agent": "Elytra-native-assets",
            },
        )
        try:
            response = build_opener(ReleaseRedirect(endpoint)).open(request, timeout=30)
        except HTTPError as error:
            failures.append(f"{name} HTTP {error.code}")
            error.close()
        except OSError:
            failures.append(f"{name} connection failed")
        except ValueError:
            failures.append(f"{name} redirect rejected")
        else:
            if "json" in response.headers.get_content_type():
                response.close()
                failures.append(f"{name} returned metadata")
                continue
            return response

    # Redirect URLs can contain time-limited signatures. Report only fixed labels and status codes.
    raise RuntimeError(
        f"Unable to download the official {asset.filename} release asset ({'; '.join(failures)})"
    )


def install_release_asset(asset, target, *, executable=False, replace_existing=False):
    if target.is_symlink() or (target.exists() and not target.is_file()):
        raise ValueError(f"{asset.filename} cache entry must be a physical file")
    if target.is_file():
        try:
            with target.open("rb") as stream:
                asset.verify(stream)
            if executable and not os.access(target, os.X_OK):
                raise ValueError(f"Verified {asset.filename} must have execute permission")
        except ValueError:
            if not replace_existing:
                raise
        else:
            print(f"Verified cached {asset.filename} release asset", flush=True)
            return

    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(
        prefix=".release-asset-", dir=target.parent, delete=False
    ) as file:
        temporary = Path(file.name)
        try:
            with file, open_release(asset) as source:
                asset.verify(source, file)
            if executable:
                temporary.chmod(0o755)
            os.replace(temporary, target)
        finally:
            temporary.unlink(missing_ok=True)
    print(f"Installed official {asset.filename} with the pinned {asset.digest_name}", flush=True)


def prefetch(root, vcpkg):
    if not uses_pinned_release(root, vcpkg):
        print("PCRE2 port changed; using vcpkg's normal download", flush=True)
        return
    downloads = Path(os.environ.get("VCPKG_DOWNLOADS") or vcpkg / "downloads")
    install_release_asset(PCRE2, downloads / PCRE2.filename)
