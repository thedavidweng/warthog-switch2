"""The original Switch guest must use the engine's pinned musl bytes, even on fallback."""

import hashlib
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]

with patch.object(sys, "path", [str(ROOT), str(ROOT / "chupathingyce"), *sys.path]):
    from port.switch import build


class SwitchDownloadTests(unittest.TestCase):
    def setUp(self):
        self.archive_name = f"musl-{build.MUSL_VERSION}.tar.gz"
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        (self.root / "SDL3").mkdir()

    def download(self, *responses):
        self.urls = []
        self.extracted = False
        replies = iter(responses)

        def run(cmd, *, check, cwd=None):
            self.assertTrue(check)
            if cmd[0] == "tar":
                self.assertEqual(cwd, self.root)
                self.assertEqual(cmd[-1], self.archive_name)
                self.extracted = True
                return
            self.assertEqual(cmd[0], "curl")
            self.urls.append(cmd[-1])
            data = next(replies)
            if data is None:
                raise subprocess.CalledProcessError(28, cmd)
            Path(cmd[cmd.index("-o") + 1]).write_bytes(data)

        digest = hashlib.sha256(b"pinned").hexdigest()
        with patch.object(subprocess, "run", run), patch.object(build, "MUSL_SHA256", digest):
            build.fetch_third_party(self.root)

    def test_primary_needs_no_mirror(self):
        self.download(b"pinned")
        self.assertEqual(self.urls, [build.MUSL_URL])
        self.assertTrue(self.extracted)

    def test_timeout_uses_same_archive_from_mirror(self):
        self.download(None, b"pinned")
        self.assertEqual(self.urls, [build.MUSL_URL, build.MUSL_MIRRORS[0]])
        self.assertTrue(self.extracted)

    def test_checksum_failure_never_retries_or_extracts(self):
        for replies in [(b"bad",), (None, b"bad")]:
            with self.subTest(replies=replies), self.assertRaisesRegex(SystemExit, "SHA-256"):
                self.download(*replies)
            self.assertFalse(self.extracted)
            self.assertFalse((self.root / self.archive_name).exists())

    def test_all_downloads_failed(self):
        urls = (build.MUSL_URL, *build.MUSL_MIRRORS)
        with self.assertRaises(subprocess.CalledProcessError):
            self.download(*([None] * len(urls)))
        self.assertEqual(self.urls, list(urls))
        self.assertFalse(self.extracted)
