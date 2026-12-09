"""Scan changed image blobs from a PR. Run this script and the scanner from the trusted base."""
import argparse
import html
import json
from pathlib import Path
import subprocess


IMAGE_EXTENSIONS = {".png", ".apng", ".jpg", ".jpeg", ".bmp", ".gif", ".webp", ".tiff", ".tif"}
MAX_BYTES = 128 * 1024 * 1024


def git(repo, *args):
    return subprocess.check_output(["git", "-C", str(repo), *args])


def summarize(repo, base, head, scanner, profile=None):
    # Resolve refs to commits before passing them to diff. Read immutable Git
    # objects, so checkout filters, symlinks and concurrent edits cannot supply a different image.
    base, head = (git(repo, "rev-parse", "--verify", "--end-of-options", ref + "^{commit}").decode().strip()
                  for ref in (base, head))
    raw = git(repo, "diff", "--raw", "--no-abbrev", "--no-renames", "-z",
              "--diff-filter=AMT", base + "..." + head, "--")
    return scan_entries(repo, raw, scanner, profile)


def scan_entries(repo, raw, scanner, profile=None):
    entries = raw.rstrip(b"\0").split(b"\0") if raw else []
    results = []
    for header, path in zip(entries[::2], entries[1::2]):
        name = path.decode("utf-8", errors="replace")
        extension = Path(name).suffix.lower()
        if extension not in IMAGE_EXTENSIONS:
            continue
        _, mode, _, oid, _ = header.decode("ascii").split()
        row = {"file": name, "status": "error", "findings": []}
        results.append(row)
        if mode not in ("100644", "100755") or int(git(repo, "cat-file", "-s", oid)) > MAX_BYTES:
            continue
        command = [str(scanner), "scan", "--json", "--stdin"]
        if profile:
            command.extend(["--profile", str(profile)])
        with subprocess.Popen(["git", "-C", str(repo), "cat-file", "blob", oid], stdout=subprocess.PIPE) as blob:
            try:
                process = subprocess.run(command, stdin=blob.stdout, capture_output=True, timeout=120)
            except (subprocess.TimeoutExpired, OSError):
                continue
            finally:
                blob.stdout.close()
            if blob.wait() != 0:
                continue
        if process.returncode not in (0, 1, 2, 3):
            continue
        try:
            item, = json.loads(process.stdout)
            expected_status = {0: "clean", 1: "error", 2: "findings", 3: "indeterminate"}
            if item["status"] == expected_status[process.returncode]:
                row.update(status=item["status"], findings=item["findings"])
        except (ValueError, KeyError, TypeError):
            continue
    return results


def markdown(rows):
    lines = ["## Screenshot scan", ""]
    if not rows:
        return "\n".join(lines + ["No changed images.\n"])
    lines += ["<table><tr><th>File</th><th>Review status</th><th>Regions (x, y, width, height)</th></tr>"]
    for row in rows:
        regions = [f"{html.escape(hit['kind'])} ({hit['x']}, {hit['y']}, {hit['width']}, {hit['height']})"
                   for hit in row["findings"][:100]]
        if len(row["findings"]) > 100:
            regions.append(f"{len(row['findings']) - 100} additional regions")
        name = html.escape(row["file"]).replace("\n", "&#10;").replace("\r", "&#13;")
        lines.append(f"<tr><td><code>{name}</code></td><td>{row['status']}</td><td>{'<br>'.join(regions)}</td></tr>")
    return "\n".join(lines + ["</table>", ""])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("repo", "base", "head", "scanner", "summary"):
        parser.add_argument("--" + name, required=True)
    parser.add_argument("--profile")
    args = parser.parse_args()
    rows = summarize(args.repo, args.base, args.head, Path(args.scanner).resolve(), args.profile)
    with open(args.summary, "a", encoding="utf-8") as out:
        out.write(markdown(rows))
    return int(any(row["status"] != "clean" for row in rows))


if __name__ == "__main__":
    raise SystemExit(main())
