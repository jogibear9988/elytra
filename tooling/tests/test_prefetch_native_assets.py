#!/usr/bin/env python3
"""Verify the bounded native asset cache and official redirect boundary."""

import _support  # noqa: F401 - install the shared tooling import path

from email.message import Message
import hashlib
from io import BytesIO
import os
import tempfile
from pathlib import Path
import unittest
from unittest.mock import patch
from urllib.error import HTTPError
from urllib.request import Request

import bootstrap
from download_windows_llvm import LLVM
import prefetch_native_assets as asset


class PrefetchControls(unittest.TestCase):
    def test_digest_checks_size_and_bytes(self):
        data = b"fixture"
        pinned = asset.ReleaseAsset(
            "test", asset.PCRE2.api, len(data), hashlib.sha512(data).hexdigest()
        )
        pinned.verify(BytesIO(data))
        for invalid in (b"tamper!", data + b"x", b""):
            with self.assertRaisesRegex(ValueError, "pinned SHA-512"):
                pinned.verify(BytesIO(invalid))

    def test_large_asset_streams_and_refuses_bytes_past_the_pin(self):
        data = bytes(range(256)) * 8193
        pinned = asset.ReleaseAsset(
            "tool", asset.PCRE2.api, len(data), hashlib.sha256(data).hexdigest(), "sha256"
        )

        class BoundedBytes(BytesIO):
            def read(self, size=-1):
                if not 0 < size <= 1024 * 1024:
                    raise AssertionError("Release asset must be read in bounded chunks")
                return super().read(size)

        destination = BytesIO()
        pinned.verify(BoundedBytes(data), destination)
        self.assertEqual(destination.getvalue(), data)
        with self.assertRaisesRegex(ValueError, "pinned SHA-256"):
            pinned.verify(BoundedBytes(data + b"x"))

    def test_reuses_verified_asset_and_rejects_replaced_cache(self):
        data = b"fixture"
        pinned = asset.ReleaseAsset(
            "test", asset.PCRE2.api, len(data), hashlib.sha512(data).hexdigest()
        )
        with tempfile.TemporaryDirectory() as output:
            root = Path(output)
            cache = root / pinned.filename
            response = data
            with patch.object(
                asset, "open_release", side_effect=lambda _: BytesIO(response)
            ) as fetch:
                asset.install_release_asset(pinned, cache, executable=True)
                self.assertEqual(cache.read_bytes(), data)
                if os.name != "nt":
                    self.assertTrue(os.access(cache, os.X_OK))
                asset.install_release_asset(pinned, cache, executable=True)
                fetch.assert_called_once_with(pinned)
                cache.write_bytes(b"tamper!")
                with self.assertRaisesRegex(ValueError, "pinned SHA-512"):
                    asset.install_release_asset(pinned, cache, executable=True)
                self.assertEqual(cache.read_bytes(), b"tamper!")
                self.assertEqual(list(root.iterdir()), [cache])

                response = b"wrong bytes"
                with self.assertRaisesRegex(ValueError, "pinned SHA-512"):
                    asset.install_release_asset(pinned, cache, replace_existing=True)
                self.assertEqual(cache.read_bytes(), b"tamper!")
                response = data
                asset.install_release_asset(pinned, cache, replace_existing=True)
                self.assertEqual(cache.read_bytes(), data)

    @unittest.skipIf(os.name == "nt", "Linux bootstrap uses POSIX executable permissions")
    def test_linux_bootstrap_checks_metadata_before_launch(self):
        with tempfile.TemporaryDirectory() as output:
            root = Path(output)
            metadata = root / "scripts/vcpkg-tool-metadata.txt"
            metadata.parent.mkdir()
            original = (
                f"VCPKG_TOOL_RELEASE_TAG={bootstrap.VCPKG_TOOL_TAG}\n"
                f"VCPKG_GLIBC_SHA={bootstrap.VCPKG_LINUX_X64.checksum}\n"
            )
            metadata.write_text(original)
            with (
                patch.multiple(
                    bootstrap.platform,
                    system=lambda: "Linux",
                    machine=lambda: "x86_64",
                    libc_ver=lambda: ("glibc", ""),
                ),
                patch.object(bootstrap, "install_release_asset") as install,
                patch.object(bootstrap, "run") as run,
            ):
                bootstrap.bootstrap_vcpkg(root)
                install.assert_called_once_with(
                    bootstrap.VCPKG_LINUX_X64,
                    root / "vcpkg",
                    executable=True,
                    replace_existing=True,
                )
                run.assert_called_once_with(
                    root / "vcpkg", "version", "--disable-metrics", cwd=root
                )
                self.assertTrue((root / "vcpkg.disable-metrics").is_file())
                install.reset_mock()
                run.reset_mock()
                metadata.write_text(original.replace(bootstrap.VCPKG_LINUX_X64.checksum, "0" * 128))
                with self.assertRaisesRegex(ValueError, "Linux tool SHA-512"):
                    bootstrap.bootstrap_vcpkg(root)
                install.assert_not_called()
                run.assert_not_called()
                metadata.write_text(original.replace(bootstrap.VCPKG_TOOL_TAG, "different-tag"))
                bootstrap.bootstrap_vcpkg(root)
                install.assert_not_called()
                run.assert_called_once_with(root / "bootstrap-vcpkg.sh", "-disableMetrics")

    def test_windows_bootstrap_selects_the_pinned_x64_executable(self):
        with tempfile.TemporaryDirectory() as output:
            root = Path(output)
            metadata = root / "scripts/vcpkg-tool-metadata.txt"
            metadata.parent.mkdir()
            metadata.write_text(f"VCPKG_TOOL_RELEASE_TAG={bootstrap.VCPKG_TOOL_TAG}\n")
            with (
                patch.multiple(
                    bootstrap.platform,
                    system=lambda: "Windows",
                    machine=lambda: "AMD64",
                ),
                patch.dict(os.environ, {"PROCESSOR_ARCHITEW6432": ""}),
                patch.object(bootstrap, "install_release_asset") as install,
                patch.object(bootstrap, "run") as run,
            ):
                bootstrap.bootstrap_vcpkg(root)
                install.assert_called_once_with(
                    bootstrap.VCPKG_WINDOWS_X64,
                    root / "vcpkg.exe",
                    executable=False,
                    replace_existing=True,
                )
                run.assert_called_once_with(
                    root / "vcpkg.exe", "version", "--disable-metrics", cwd=root
                )
                self.assertTrue((root / "vcpkg.disable-metrics").is_file())
                install.reset_mock()
                run.reset_mock()
                with patch.dict(os.environ, {"PROCESSOR_ARCHITEW6432": "ARM64"}):
                    bootstrap.bootstrap_vcpkg(root)
                install.assert_not_called()
                run.assert_called_once()

    def test_falls_back_to_the_official_release_url(self):
        class Response(BytesIO):
            headers = Message()

        for pinned in (asset.PCRE2, LLVM):
            with self.subTest(asset=pinned.filename):
                source = Response(b"archive")
                source.headers["Content-Type"] = "application/octet-stream"
                requests = []

                def open_endpoint(request, *, timeout):
                    requests.append((request.full_url, timeout))
                    if request.full_url == pinned.api:
                        raise HTTPError(request.full_url, 403, "Unavailable", {}, BytesIO())
                    return source

                with patch.object(asset, "build_opener") as build:
                    build.return_value.open.side_effect = open_endpoint
                    self.assertIs(asset.open_release(pinned), source)
                    self.assertEqual(requests, [(pinned.api, 30), (pinned.direct, 30)])

    def test_failure_does_not_expose_signed_cdn_url(self):
        signed = "https://release-assets.githubusercontent.com/releases/file?signature=secret"
        error = HTTPError(signed, 618, "Unavailable", {}, BytesIO())
        with patch.object(asset, "build_opener") as build:
            build.return_value.open.side_effect = error
            with self.assertRaises(RuntimeError) as failure:
                asset.open_release(asset.PCRE2)
        self.assertIn("asset API HTTP 618", str(failure.exception))
        self.assertIn("release download HTTP 618", str(failure.exception))
        self.assertNotIn("signature=", str(failure.exception))

    def test_only_first_https_release_cdn_redirect_is_admitted(self):
        handler = asset.ReleaseRedirect(asset.PCRE2.api)
        cdn = "https://release-assets.githubusercontent.com/pcre2"
        request = handler.redirect_request(Request(asset.PCRE2.api), None, 302, "Found", {}, cdn)
        self.assertEqual(request.full_url, cdn)
        for start, destination in (
            (asset.PCRE2.api, cdn.replace("https:", "http:")),
            (asset.PCRE2.api, "https://other.invalid/file"),
            (asset.PCRE2.api, "https://release-assets.githubusercontent.com@other.invalid/file"),
            (cdn, cdn + "/second-hop"),
        ):
            with self.assertRaisesRegex(ValueError, "Unexpected GitHub release asset redirect"):
                handler.redirect_request(Request(start), None, 302, "Found", {}, destination)


if __name__ == "__main__":
    unittest.main()
