#!/usr/bin/env python3
"""Verify the bounded native asset cache and official redirect boundary."""

import _support  # noqa: F401 - install the shared tooling import path

import hashlib
import tempfile
from pathlib import Path
import unittest
from unittest.mock import patch
from urllib.request import Request

import prefetch_native_assets as asset


class PrefetchControls(unittest.TestCase):
    def test_digest_checks_size_and_bytes(self):
        data = b"fixture"
        with patch.multiple(asset, SIZE=len(data), SHA512=hashlib.sha512(data).hexdigest()):
            asset.verify(data)
            for invalid in (b"tamper!", data + b"x", b""):
                with self.assertRaisesRegex(ValueError, "pinned vcpkg SHA-512"):
                    asset.verify(invalid)

    def test_reuses_verified_asset_and_rejects_replaced_cache(self):
        data = b"fixture"
        with tempfile.TemporaryDirectory() as output:
            root = Path(output)
            with (
                patch.dict(asset.os.environ, {"VCPKG_DOWNLOADS": output}),
                patch.object(asset, "uses_pinned_release", return_value=True),
                patch.object(asset, "fetch", return_value=data) as fetch,
                patch.multiple(asset, SIZE=len(data), SHA512=hashlib.sha512(data).hexdigest()),
            ):
                cache = root / asset.FILENAME
                asset.prefetch(root, root)
                self.assertEqual(cache.read_bytes(), data)
                asset.prefetch(root, root)
                fetch.assert_called_once_with()
                cache.write_bytes(b"tamper!")
                with self.assertRaisesRegex(ValueError, "pinned vcpkg SHA-512"):
                    asset.prefetch(root, root)
                self.assertEqual(cache.read_bytes(), b"tamper!")
                self.assertEqual(list(root.iterdir()), [cache])

    def test_only_first_https_release_cdn_redirect_is_admitted(self):
        handler = asset.ReleaseRedirect()
        cdn = "https://release-assets.githubusercontent.com/pcre2"
        request = handler.redirect_request(Request(asset.API), None, 302, "Found", {}, cdn)
        self.assertEqual(request.full_url, cdn)
        for start, destination in (
            (asset.API, cdn.replace("https:", "http:")),
            (asset.API, "https://other.invalid/file"),
            (asset.API, "https://release-assets.githubusercontent.com@other.invalid/file"),
            (cdn, cdn + "/second-hop"),
        ):
            with self.assertRaisesRegex(ValueError, "Unexpected PCRE2 release asset redirect"):
                handler.redirect_request(Request(start), None, 302, "Found", {}, destination)


if __name__ == "__main__":
    unittest.main()
