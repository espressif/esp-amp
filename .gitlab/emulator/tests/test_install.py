# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Release selection and integrity checks without network access."""
import hashlib
import io
import json
import os
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import install


class EmulatorInstall(unittest.TestCase):
    def setUp(self):
        self.env = patch.dict(os.environ, {}, clear=True)
        self.env.start()
        self.addCleanup(self.env.stop)
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.release = {"tag_name": "v1.2.0", "html_url": "https://example/release",
                        "draft": False, "prerelease": False, "assets": []}
        data = f'#!{sys.executable}\nprint("esp-emu 1.2.0")\n'.encode()
        buffer = io.BytesIO()
        with tarfile.open(fileobj=buffer, mode="w:gz") as archive:
            member = tarfile.TarInfo("esp-emu")
            member.size = len(data)
            archive.addfile(member, io.BytesIO(data))
        self.archive = buffer.getvalue()
        self.release["assets"].append({
            "name": "esp-emu-1.2.0-test-platform.tar.gz",
            "browser_download_url": "https://example/archive",
            "digest": "sha256:" + hashlib.sha256(self.archive).hexdigest(),
        })

    def select(self):
        return patch.object(install, "release_info", return_value=self.release)

    def test_latest_release_resolution(self):
        with patch.object(install.urllib.request, "urlopen", return_value=io.BytesIO(json.dumps(self.release).encode())) as request:
            self.assertEqual(install.release_info(), self.release)
        self.assertTrue(request.call_args.args[0].full_url.endswith("/latest"))

    def test_explicit_release_for_reproduction(self):
        os.environ["ESP_EMULATOR_VERSION"] = "1.1.0"
        self.release["tag_name"] = "v1.1.0"
        with patch.object(install.urllib.request, "urlopen", return_value=io.BytesIO(json.dumps(self.release).encode())) as request:
            install.release_info()
        self.assertTrue(request.call_args.args[0].full_url.endswith("/tags/v1.1.0"))

    def test_shared_selection_does_not_query_latest(self):
        metadata = self.root / "release.json"
        metadata.write_text(json.dumps(self.release))
        os.environ["ESP_EMULATOR_RELEASE_FILE"] = str(metadata)
        with patch.object(install.urllib.request, "urlopen") as request:
            self.assertEqual(install.release_info(), self.release)
            request.assert_not_called()
        os.environ["ESP_EMULATOR_VERSION"] = "1.1.0"
        with self.assertRaisesRegex(RuntimeError, "match"):
            install.release_info()
        metadata.unlink()
        with self.assertRaises(FileNotFoundError):
            install.release_info()

    def test_prerelease_rejected(self):
        self.release["prerelease"] = True
        with patch.object(install.urllib.request, "urlopen", return_value=io.BytesIO(json.dumps(self.release).encode())):
            with self.assertRaisesRegex(RuntimeError, "stable"):
                install.release_info()

    def test_install_replaces_stale_binary_and_records_identity(self):
        stale = self.root / "esp-emulator/esp-emu"
        stale.parent.mkdir()
        stale.write_bytes(b"stale binary")
        with self.select(), patch.object(install, "platform_asset", return_value="test-platform"), patch.object(install.urllib.request, "urlopen", return_value=io.BytesIO(self.archive)):
            binary = install.resolve(self.root)
        self.assertEqual(install.verify_binary(binary), "1.2.0")
        info = json.loads((self.root / "emulator-info.json").read_text())
        self.assertEqual(info["version"], "1.2.0")
        self.assertEqual(info["binary_sha256"], hashlib.sha256(binary.read_bytes()).hexdigest())
        self.assertEqual(info["archive_sha256"], hashlib.sha256(self.archive).hexdigest())

    def test_bad_digest_cannot_replace_binary(self):
        binary = self.root / "esp-emulator/esp-emu"
        binary.parent.mkdir()
        binary.write_bytes(b"preserve")
        self.release["assets"][0]["digest"] = "sha256:" + "0" * 64
        with self.select(), patch.object(install, "platform_asset", return_value="test-platform"), patch.object(install.urllib.request, "urlopen", return_value=io.BytesIO(self.archive)):
            with self.assertRaisesRegex(RuntimeError, "mismatch"):
                install.install(self.root)
        self.assertEqual(binary.read_bytes(), b"preserve")
        self.assertFalse((self.root / "emulator-info.json").exists())

    def test_missing_digest_rejected(self):
        self.release["assets"][0]["digest"] = None
        with self.select(), patch.object(install, "platform_asset", return_value="test-platform"):
            with self.assertRaisesRegex(RuntimeError, "SHA256"):
                install.install(self.root)

    def test_exact_version_match_and_local_override(self):
        binary = self.root / "local-emu"
        binary.write_text(f'#!{sys.executable}\nprint("esp-emu 1.2.0")\n')
        binary.chmod(0o755)
        os.environ["ESP_EMULATOR"] = str(binary)
        with patch.object(install.urllib.request, "urlopen") as request:
            self.assertEqual(install.resolve(self.root), binary.resolve())
            request.assert_not_called()
        os.environ["ESP_EMULATOR_VERSION"] = "1.1.0"
        with self.assertRaisesRegex(RuntimeError, "version"):
            install.resolve(self.root)

    def test_local_override_cannot_bypass_shared_selection(self):
        binary = self.root / "local-emu"
        binary.write_text(f'#!{sys.executable}\nprint("esp-emu 1.1.0")\n')
        binary.chmod(0o755)
        metadata = self.root / "release.json"
        metadata.write_text(json.dumps(self.release))
        os.environ["ESP_EMULATOR"] = str(binary)
        os.environ["ESP_EMULATOR_RELEASE_FILE"] = str(metadata)
        with self.assertRaisesRegex(RuntimeError, "version"):
            install.resolve(self.root)
