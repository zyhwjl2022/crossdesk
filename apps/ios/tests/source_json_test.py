"""Check the AltStore/SideStore source written for each unsigned build.

SideStore re-signs the IPA, then verifies the installed bundle against the source
entry. A source that names a different version, build or size is rejected after
the download, so this test pins those fields to the bundle they came from.
"""

from pathlib import Path
import json
import plistlib
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts" / "write_source_json.py"


class SourceJsonTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="crossdesk-source-json-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.app = self.root / "CrossDeskMobile.app"
        self.app.mkdir()
        (self.app / "Info.plist").write_bytes(plistlib.dumps({
            "CFBundleShortVersionString": "1.7.8",
            "CFBundleVersion": "8",
            "CFBundleIdentifier": "com.chunkdash.crossdesk",
            "MinimumOSVersion": "16.0",
        }))
        self.ipa = self.root / "build.ipa"
        self.ipa.write_bytes(b"ipa" * 100)

    def run_script(self, output_name="source.json", **overrides):
        output = self.root / output_name
        args = {
            "--app": str(self.app),
            "--ipa": str(self.ipa),
            "--download-url": "https://example.test/app.ipa",
            "--icon-url": "https://example.test/icon.png",
            "--repository": "zyhwjl2022/crossdesk",
            "--version": "1.7.8-1-20261201",
            "--output": str(output),
            "--date": "2026-12-06",
        }
        args.update(overrides)
        command = [sys.executable, str(SCRIPT)]
        for key, value in args.items():
            command += [key, value]
        result = subprocess.run(command, capture_output=True, text=True)
        return result, output

    def test_writes_a_source_side_store_accepts(self):
        result, output = self.run_script()
        self.assertEqual(result.returncode, 0, result.stderr)
        source = json.loads(output.read_text())

        for key in ("name", "identifier", "subtitle", "iconURL", "tintColor", "apps"):
            self.assertIn(key, source)
        app = source["apps"][0]
        for key in ("name", "bundleIdentifier", "developerName", "localizedDescription",
                    "iconURL", "versions"):
            self.assertIn(key, app)
        self.assertEqual(app["bundleIdentifier"], "com.chunkdash.crossdesk")

        version = app["versions"][0]
        for key in ("version", "buildVersion", "date", "downloadURL", "size"):
            self.assertIn(key, version)
        # These must match the bundle or SideStore rejects the install.
        self.assertEqual(version["version"], "1.7.8")
        self.assertEqual(version["buildVersion"], "8")
        self.assertEqual(version["size"], self.ipa.stat().st_size)
        self.assertEqual(version["downloadURL"], "https://example.test/app.ipa")
        self.assertEqual(version["minOSVersion"], "16.0")

    def test_refuses_a_bundle_without_a_version(self):
        (self.app / "Info.plist").write_bytes(plistlib.dumps({
            "CFBundleIdentifier": "com.chunkdash.crossdesk",
        }))
        result, _ = self.run_script()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("CFBundleShortVersionString", result.stderr)

    def test_refuses_a_missing_ipa(self):
        self.ipa.unlink()
        result, _ = self.run_script()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("missing IPA", result.stderr)


if __name__ == "__main__":
    unittest.main()
