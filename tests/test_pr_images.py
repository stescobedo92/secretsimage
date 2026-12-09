"""Exercise the PR scanner with immutable Git blobs and the built native binary."""
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from scan_pr import markdown, scan_entries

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
            original = store(b"unrelated")
            def entry(path, oid, mode=b"100644"):
                return b":000000 " + mode + b" " + b"0"*40 + b" " + oid + b" A\0" + path + b"\0"
            changes = (entry(b"renamed<sample>.png", image) + entry(b"src/notes.txt", original) +
                       entry(b"another/link.png", original, b"120000"))
            rows = scan_entries(directory, changes, SCANNER)
            self.assertEqual([row["status"] for row in rows], ["findings", "error"])
            self.assertIn("qr_code", [hit["kind"] for hit in rows[0]["findings"]])
            self.assertEqual(set(rows[0]["findings"][0]), {"kind", "x", "y", "width", "height"})
            report = markdown(rows)
            self.assertIn("&lt;sample&gt;", report)
            self.assertNotIn("DEMO-ONLY", report)
            self.assertIn("No changed images", markdown(scan_entries(directory, b"", SCANNER)))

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
