"""Exercise the PR scanner with immutable Git blobs and the built native binary."""
import json
import os
from pathlib import Path
import struct
import subprocess
import zlib
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from install_image_hook import install
from scan_pr import image_signature, markdown, scan_entries

SCANNER = Path(sys.argv.pop(1)).resolve()
FIXTURES = ROOT / "tests" / "fixtures"


class PullRequestReview(unittest.TestCase):
    def test_changed_image_blobs(self):
        # A bare object store needs no checkout, commits, author identity or remote.
        with TemporaryDirectory() as directory:
            # The isolated object store uses Git's normal file-based configuration.
            os.environ["GIT_CONFIG_COUNT"] = "0"
            subprocess.run(["git", "init", "--bare", "--quiet", directory], check=True)
            def store(data):
                return subprocess.check_output(
                    ["git", "-C", directory, "hash-object", "-w", "--stdin"], input=data
                ).strip()
            image = store((FIXTURES / "qr-demo.png").read_bytes())
            approved = store((FIXTURES / "reviewed-label").read_bytes())
            original = store(b"unrelated")
            def entry(path, oid, mode=b"100644"):
                return b":000000 " + mode + b" " + b"0"*40 + b" " + oid + b" A\0" + path + b"\0"
            changes = (entry(b"renamed<sample>.png", image) + entry(b"src/notes.txt", original) +
                       entry(b"another/link.png", original, b"120000") + entry(b"attachment", image))
            changes += entry(b"docs/reviewed-label", approved)
            rows = scan_entries(directory, changes, SCANNER, ROOT / ".secretsimage.json")
            self.assertEqual([row["status"] for row in rows], ["findings", "error", "findings", "clean"])
            self.assertEqual(rows[-1]["file"], "docs/reviewed-label")
            self.assertIn("qr_code", [hit["kind"] for hit in rows[0]["findings"]])
            self.assertEqual(set(rows[0]["findings"][0]), {"kind", "x", "y", "width", "height"})
            report = markdown(rows)
            self.assertIn("&lt;sample&gt;", report)
            self.assertNotIn("DEMO-ONLY", report)
            self.assertIn("No changed images", markdown(scan_entries(directory, b"", SCANNER)))

    def test_installed_pre_push_hook_respects_existing_hooks(self):
        with TemporaryDirectory() as directory:
            repo = Path(directory)
            subprocess.run(["git", "init", "--quiet", str(repo)], check=True)
            hooks = repo / ".git" / "hooks"
            subprocess.run(["git", "-C", str(repo), "config", "core.hooksPath", str(hooks)], check=True)
            hook = hooks / "pre-push"
            custom = "#!/bin/sh\n# local checks\n"
            hook.write_text(custom, encoding="utf-8")
            with self.assertRaises(ValueError):
                install(repo, SCANNER)
            self.assertEqual(hook.read_text(encoding="utf-8"), custom)
            hook.unlink()
            install(repo, SCANNER)
            subprocess.run(["git", "-C", str(repo), "hook", "run", "pre-push", "--", "origin"],
                           input=b"", check=True)

    def test_odd_sized_adam7_raster_and_original_policy(self):
        # A standard interlaced, one-bit, all-white 9x7 image exercises all seven passes.
        def chunk(kind, data):
            return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
        width, height = 9, 7
        raw = bytearray()
        for x, y, dx, dy in [(0,0,8,8), (4,0,8,8), (0,4,4,8), (2,0,4,4),
                              (0,2,2,4), (1,0,2,2), (0,1,1,2)]:
            columns = len(range(x, width, dx))
            for _ in range(y, height, dy):
                raw += bytes([0]) + bytes([255]) * ((columns + 7) // 8)
        image = (b"\x89PNG\r\n\x1a\n" +
                 chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 1, 0, 0, 0, 1)) +
                 chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
        self.assertTrue(image_signature(image))
        def scan(data, *args):
            return subprocess.run([SCANNER, "scan", "--json", "--stdin", *args], input=data,
                                  capture_output=True).returncode
        self.assertEqual(scan(image), 3)
        self.assertEqual(scan(image, "--allow-no-text"), 0)
        self.assertEqual(scan(image, "--allow-no-text", "--canonical"), 3)
        with TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "art.png").write_bytes(image)
            subprocess.run([SCANNER, "redact", root / "art.png", "-o", root / "safe.png"], check=True)
            self.assertEqual(scan((root / "safe.png").read_bytes(), "--canonical", "--allow-no-text"), 0)

    def test_cli_refuses_collisions_and_distinguishes_incomplete_scans(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            source = FIXTURES / "qr-demo.png"
            for folder in ("a", "b"):
                (root / folder).mkdir()
                (root / folder / "same.png").write_bytes(source.read_bytes())
            result = subprocess.run([SCANNER, "redact", root/"a/same.png", root/"b/same.png",
                                     "--output-dir", root/"out"], capture_output=True)
            self.assertEqual(result.returncode, 1)
            self.assertFalse(list((root/"out").glob("*.png")))
            pdf_out = root / "rebuilt.pdf"
            result = subprocess.run([SCANNER, "pdf", FIXTURES/"two-pages.pdf", "-o", pdf_out],
                                    capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(pdf_out.read_bytes().startswith(b"%PDF-"))
            result = subprocess.run([SCANNER, "scan", "--json", "--stdin", "--require-text"],
                                    input=(FIXTURES/"blank.png").read_bytes(), capture_output=True)
            self.assertEqual(result.returncode, 3, result.stderr)
            self.assertEqual(json.loads(result.stdout)[0]["status"], "indeterminate")


if __name__ == "__main__":
    unittest.main()
