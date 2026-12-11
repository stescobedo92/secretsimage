"""Scan changed image blobs from a PR. Run this script and the scanner from the trusted base."""
import argparse
import fnmatch
import html
import json
from pathlib import Path
import subprocess
import sys


IMAGE_EXTENSIONS = {
    ".png", ".apng", ".jpg", ".jpeg", ".jfif", ".jpe", ".mpo", ".bmp", ".dib",
    ".gif", ".webp", ".tiff", ".tif", ".avif", ".heic", ".heif", ".svg", ".ico", ".icns",
}
MAX_BYTES = 128 * 1024 * 1024


def image_signature(prefix):
    if prefix.startswith((b"\x89PNG\r\n\x1a\n", b"\xff\xd8", b"BM", b"GIF87a", b"GIF89a",
                          b"II*\0", b"MM\0*", b"II+\0", b"MM\0+", b"icns", b"\0\0\1\0")):
        return True
    if prefix.startswith(b"RIFF") and prefix[8:12] == b"WEBP":
        return True
    if prefix[4:8] == b"ftyp" and any(tag in prefix[8:40] for tag in
                                       (b"avif", b"avis", b"heic", b"heix", b"mif1", b"msf1")):
        return True
    xml = prefix.lstrip(b"\xef\xbb\xbf \t\r\n")
    return xml.startswith(b"<svg") or (xml.startswith(b"<?xml") and b"<svg" in xml)


def blob_prefix(repo, oid):
    # Closing the pipe after the prefix bounds local memory even for unrelated large objects.
    with subprocess.Popen(["git", "-C", str(repo), "cat-file", "blob", oid],
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as reader:
        try:
            prefix = reader.stdout.read(512)
        finally:
            reader.stdout.close()
        if len(prefix) < 512 and reader.wait() != 0:
            raise RuntimeError("could not classify a changed Git object")
        return prefix


def profile_for(name, default, rules):
    for pattern, profile in rules:
        if fnmatch.fnmatchcase(name, pattern):
            return profile
    return default


def read_rules(policy):
    if not policy:
        return []
    config = json.loads(policy.read_text(encoding="utf-8"))
    return [(pattern, (policy.parent / value).resolve()) for pattern, value in config.items()]


def git(repo, *args):
    return subprocess.check_output(["git", "-C", str(repo), *args])


def summarize(repo, base, head, scanner, profile=None, rules=()):
    base, head = (git(repo, "rev-parse", "--verify", "--end-of-options", ref + "^{commit}").decode().strip()
                  for ref in (base, head))
    return scan_commits(repo, [head, "^" + base], scanner, profile, rules)


def scan_commits(repo, revisions, scanner, profile, rules):
    commits = git(repo, "rev-list", "--reverse", *revisions, "--").splitlines()
    rows, seen = [], set()
    for commit in commits:
        # Inspect each introduced revision, including images removed before the branch tip.
        raw = git(repo, "diff-tree", "--root", "--first-parent", "-m", "-r", "--no-commit-id",
                  "--raw", "--no-ext-diff", "--no-textconv", "--no-abbrev", "--no-renames", "-z",
                  "--diff-filter=AMT", commit.decode("ascii"), "--")
        rows.extend(scan_entries(repo, raw, scanner, profile, rules, seen))
    return rows


def scan_entries(repo, raw, scanner, profile=None, rules=(), seen=None):
    entries = raw.rstrip(b"\0").split(b"\0") if raw else []
    results = []
    for header, path in zip(entries[::2], entries[1::2]):
        name = path.decode("utf-8", errors="replace")
        extension = Path(name).suffix.lower()
        _, mode, _, oid, _ = header.decode("ascii").split()
        if seen is not None:
            key = (mode, oid, path)
            if key in seen:
                continue
            seen.add(key)
        regular = mode in ("100644", "100755")
        if extension not in IMAGE_EXTENSIONS and (not regular or not image_signature(blob_prefix(repo, oid))):
            continue
        row = {"file": name, "status": "error", "findings": []}
        results.append(row)
        if not regular or int(git(repo, "cat-file", "-s", oid)) > MAX_BYTES:
            continue
        command = [str(scanner), "scan", "--canonical", "--json", "--stdin"]
        selected = profile_for(name, profile, rules)
        if selected:
            command.extend(["--profile", str(selected)])
            if json.loads(Path(selected).read_text(encoding="utf-8")).get("requireText") is False:
                command.append("--allow-no-text")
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
    parser.add_argument("--repo", type=Path, required=True)
    parser.add_argument("--scanner", type=Path, required=True)
    parser.add_argument("--profile", type=Path)
    parser.add_argument("--policy", type=Path)
    parser.add_argument("--summary", type=Path)
    parser.add_argument("--base")
    parser.add_argument("--head")
    parser.add_argument("--pre-push", metavar="REMOTE")
    args = parser.parse_args()
    rules = read_rules(args.policy)
    scanner = args.scanner.resolve()
    if args.pre_push:
        if not scanner.is_file():
            parser.error("the installed image scanner is missing")
        rows = []
        for line in sys.stdin:
            local_ref, head, remote_ref, base = line.split()
            if set(head) == {"0"}:
                continue
            commit = git(args.repo, "rev-parse", "--verify", "--end-of-options", head + "^{commit}").decode().strip()
            revisions = [commit, "--not", "--remotes=" + args.pre_push]
            if set(base) != {"0"}:
                revisions.append(base)
            rows.extend(scan_commits(args.repo, revisions, scanner, args.profile, rules))
    else:
        if not args.base or not args.head:
            parser.error("--base and --head are required for a PR scan")
        rows = summarize(args.repo, args.base, args.head, scanner, args.profile, rules)
    if args.summary:
        with args.summary.open("a", encoding="utf-8") as out:
            out.write(markdown(rows))
    elif rows:
        print(markdown(rows), file=sys.stderr)
    return int(any(row["status"] != "clean" for row in rows))


if __name__ == "__main__":
    raise SystemExit(main())
