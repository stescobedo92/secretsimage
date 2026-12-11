"""Install a local pre-push image review from a trusted copy of the project."""
import argparse
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import shlex

SOURCE = Path(__file__).resolve().parents[1]
MARKER = "# secretsimage managed pre-push hook"


def install(repo, scanner):
    if not scanner.is_file():
        raise ValueError("supply the absolute path to an installed secretsimage executable")
    hooks = Path(subprocess.check_output(
        ["git", "-C", str(repo), "rev-parse", "--path-format=absolute", "--git-path", "hooks"],
        text=True).strip())
    common = Path(subprocess.check_output(
        ["git", "-C", str(repo), "rev-parse", "--path-format=absolute", "--git-common-dir"],
        text=True).strip()).resolve()
    if not hooks.resolve().is_relative_to(common):
        raise ValueError("this repository uses an external hooks directory; integrate the pre-push checker there")
    hooks.mkdir(parents=True, exist_ok=True)
    target = hooks / "pre-push"
    if target.exists() and MARKER not in target.read_text(encoding="utf-8").splitlines():
        raise ValueError("an existing pre-push hook must be integrated before installation")
    # Install the reviewed code and policies outside the checkout. Switching branches
    # cannot replace the Python program that Git executes.
    data = Path(tempfile.mkdtemp(prefix="secretsimage-policy-", dir=hooks))
    try:
        shutil.copy2(SOURCE / "tools/scan_pr.py", data / "scan_pr.py")
        shutil.copy2(SOURCE / ".secretsimage.json", data / "profile.json")
        shutil.copy2(SOURCE / ".github/image-review.json", data / "rules.json")
        shutil.copytree(SOURCE / ".github/profiles", data / "profiles")
        command = [Path(sys.executable), data / "scan_pr.py", "--repo", ".", "--scanner",
                   scanner.resolve(), "--profile", data / "profile.json", "--policy", data / "rules.json"]
        line = " ".join(shlex.quote(x.as_posix() if isinstance(x, Path) else x) for x in command)
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", newline="\n",
                                         dir=hooks, delete=False) as out:
            out.write("#!/bin/sh\n" + MARKER + "\nexec " + line + ' --pre-push "$1"\n')
            staging = Path(out.name)
        try:
            staging.chmod(0o700)
            os.replace(staging, target)
        finally:
            staging.unlink(missing_ok=True)
    except Exception:
        shutil.rmtree(data)
        raise
    print("Installed", target)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", type=Path, default=Path.cwd())
    parser.add_argument("--scanner", type=Path, required=True)
    args = parser.parse_args()
    install(args.repo, args.scanner.resolve())
