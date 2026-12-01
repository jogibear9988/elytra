#!/usr/bin/env python3
"""Check shared native app payload selection and unsupported-host packaging refusal without UI."""

import _support

import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from native_package.helper_inventory import helper_inventory
from native_package.payload import copy_application
from package_linux import stage
import package_macos


class AppPayload(unittest.TestCase):
    def fixture(self, source):
        source.mkdir()
        (source / "main.mjs").write_text("// fixture main\n")
        entries = {
            "": {},
            "node_modules/runtime": {"version": "1"},
            "node_modules/build-tool": {"version": "1", "dev": True},
        }
        for name, value in entries.items():
            if not name:
                continue
            directory = source / name
            directory.mkdir(parents=True)
            (directory / "package.json").write_text(json.dumps({"version": "1"}))
            (directory / "LICENSE").write_text("fixture notice")
        (source / "package-lock.json").write_text(
            json.dumps({"lockfileVersion": 3, "packages": entries})
        )

    def test_root_production_and_all_preserve_original(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "source"
            self.fixture(source)
            copy_application(source, root / "prod")
            self.assertTrue((root / "prod/node_modules/runtime/LICENSE").is_file())
            self.assertFalse((root / "prod/node_modules/build-tool").exists())
            copy_application(source, root / "all", "all")
            self.assertTrue((root / "all/node_modules/build-tool/LICENSE").is_file())
            self.assertTrue((source / "node_modules/build-tool/LICENSE").is_file())

    def test_bundled_designer_mode_and_plain_app(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "source"
            source.mkdir()
            (source / "main.mjs").write_text("// fixture main\n")
            copy_application(source, root / "plain")
            (source / "designer-package-lock.json").write_text("{}")
            (source / "BUILD.json").write_text(
                json.dumps({"webAssets": "bundled", "dependencies": {"mode": "production"}})
            )
            copy_application(source, root / "bundled")
            with self.assertRaisesRegex(RuntimeError, "Rebuild bundled Designer"):
                copy_application(source, root / "wrong-mode", "all")
            self.assertFalse((root / "wrong-mode").exists())

    def test_lock_and_platform_refusal(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "source"
            self.fixture(source)
            (source / "package-lock.json").unlink()
            with self.assertRaisesRegex(ValueError, "require a package lock"):
                copy_application(source, root / "unlocked")
            self.assertFalse((root / "unlocked").exists())
            with patch("sys.platform", "darwin"):
                with self.assertRaisesRegex(RuntimeError, "requires native Linux x64"):
                    stage(root, source, root / "unsupported", "0.1.0-dev.1", "fixture")
            self.assertFalse((root / "unsupported").exists())


class MacHelperInventory(unittest.TestCase):
    def test_macos_keeps_engine_resources_without_browser_bundle_branding(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / "sdk"
            source.mkdir()
            (source / "Assets.car").write_bytes(b"browser app assets")
            (source / "app_icon.icns").write_bytes(b"browser app icon")
            engine = source / "ladybird"
            engine.mkdir()
            (engine / "app_icon.icns").write_bytes(b"nested engine resource")
            (engine / "about.html").write_bytes(b"engine page")
            destination = root / "Resources"
            package_macos.stage_browser_resources(source, destination)
            self.assertFalse((destination / "Assets.car").exists())
            self.assertFalse((destination / "app_icon.icns").exists())
            self.assertEqual(
                (destination / "ladybird/app_icon.icns").read_bytes(), b"nested engine resource"
            )
            self.assertEqual((destination / "ladybird/about.html").read_bytes(), b"engine page")
            self.assertTrue((source / "Assets.car").is_file())

    def test_native_helper_inventory_preserves_roles_and_executable_names(self):
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            manifest = build / "firefly-runtime-helpers.txt"
            manifest.write_text(
                "CameraServer|ladybird-camera\nSystemProbe|ladybird-probe\n"
                "WebContent|ladybird-render\n"
            )
            self.assertEqual(
                helper_inventory(build),
                {
                    "CameraServer": "ladybird-camera",
                    "SystemProbe": "ladybird-probe",
                    "WebContent": "ladybird-render",
                },
            )
            for invalid in [
                "WebContent|../ladybird-render\n",
                "RequestServer|ladybird-net\n",
                "WebContent|ladybird-render\nWebContent|other-render\n",
                "WebContent|ladybird-render\nCompositor|ladybird-render\n",
            ]:
                with self.subTest(invalid=invalid):
                    manifest.write_text(invalid)
                    with self.assertRaises(ValueError):
                        helper_inventory(build)

    def test_system_probe_preserves_original_helper_security_metadata(self):
        source, destination = Path("/owned/build/helpers"), Path("/owned/package/helpers")
        seen = []

        def metadata(path):
            seen.append(path)
            return ({"upstream-entitlement": True}, "0x10000")

        with patch("package_macos.signing_state", side_effect=metadata):
            package_macos.check_helpers(source, destination, ["ladybird-probe"])
        self.assertIn(source / "ladybird-probe", seen)
        self.assertIn(destination / "ladybird-probe", seen)

        def changed_metadata(path):
            if path == destination / "ladybird-probe":
                return ({}, "0x0")
            return ({"upstream-entitlement": True}, "0x10000")

        with patch("package_macos.signing_state", side_effect=changed_metadata):
            with self.assertRaisesRegex(RuntimeError, "ladybird-probe"):
                package_macos.check_helpers(source, destination, ["ladybird-probe"])


if __name__ == "__main__":
    unittest.main()
