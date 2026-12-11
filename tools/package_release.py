"""Create the platform archive and checksum for one tested Release build."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import plistlib
import shutil
import subprocess
import tarfile
import tempfile
import zipfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    parser.add_argument("platform")
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--dist", type=Path, default=Path("dist"))
    args = parser.parse_args()
    stage = args.dist / f"secretsimage-{args.version}-{args.platform}"
    stage.mkdir(parents=True)
    system = platform.system()
    src = args.build / ("secretsimage.exe" if system == "Windows" else "secretsimage")
    for name in ("LICENSE", "README.md", "CHANGELOG.md", "SECURITY.md"):
        shutil.copy2(name, stage)
    shutil.copytree("docs", stage / "docs")
    (stage / "tools").mkdir()
    for helper in ("scan_pr.py", "install_image_hook.py"):
        shutil.copy2(Path("tools") / helper, stage / "tools" / helper)
    shutil.copy2(".secretsimage.json", stage)
    shutil.copytree(".github/profiles", stage / ".github/profiles")
    shutil.copy2(".github/image-review.json", stage / ".github/image-review.json")
    notices = stage / "licenses"
    notices.mkdir()
    for name in ("README.md", "stb-LICENSE", "ZXing-LICENSE", "qhotkey/LICENSE", "qt-LGPL-3.0.txt", "qt-GPL-exception.txt"):
        shutil.copy2(Path("third_party") / name, notices / name.replace("/", "-"))
    if system == "Darwin":
        bundle = stage / "SecretsImage.app"
        contents = bundle / "Contents"
        executable = contents / "MacOS" / "secretsimage"
        executable.parent.mkdir(parents=True)
        (contents / "Resources").mkdir()
        shutil.copy2(src, executable)
        shutil.copy2("assets/secretsimage.icns", contents / "Resources")
        with (contents / "Info.plist").open("wb") as out:
            plistlib.dump({"CFBundleExecutable": "secretsimage", "CFBundleName": "SecretsImage",
                           "CFBundleIdentifier": "org.secretsimage.desktop", "CFBundlePackageType": "APPL",
                           "CFBundleIconFile": "secretsimage.icns", "CFBundleShortVersionString": args.version}, out)
        sdk = Path(shutil.which("macdeployqt")).resolve().parents[1]
        platforms = contents / "PlugIns" / "platforms"
        platforms.mkdir(parents=True)
        shutil.copy2(sdk / "plugins" / "platforms" / "libqoffscreen.dylib", platforms)
        subprocess.run(["macdeployqt", str(bundle), "-always-overwrite", "-codesign=-"], check=True)
        (stage / "secretsimage").symlink_to(executable.relative_to(stage))
    else:
        executable = stage / src.name
        shutil.copy2(src, executable)
        if system == "Windows":
            subprocess.run(["windeployqt", "--release", "--no-translations", "--no-opengl-sw",
                            "--include-plugins", "qoffscreen", "--skip-plugin-types", "imageformats,networkinformation,tls,generic",
                            str(executable)], check=True)
    smoke_env = os.environ.copy()
    if system in ("Windows", "Darwin"):
        deploy = shutil.which("windeployqt" if system == "Windows" else "macdeployqt")
        sdk = Path(deploy).resolve().parents[1]
        for manifest in (sdk / "sbom").glob("*.spdx.json"):
            shutil.copy2(manifest, notices)
        smoke_env["PATH"] = os.pathsep.join(p for p in smoke_env["PATH"].split(os.pathsep)
                                           if Path(p).resolve() != (sdk / "bin").resolve())
        for key in ("QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH", "DYLD_FRAMEWORK_PATH"):
            smoke_env.pop(key, None)
    binary = str(executable.resolve())
    subprocess.run([binary, "version"], env=smoke_env, check=True)
    with tempfile.TemporaryDirectory() as temporary:
        sample = Path("tests/fixtures/qr-demo.png").resolve()
        result = subprocess.run([binary, "scan", "--json", sample], cwd=temporary, env=smoke_env,
                                capture_output=True, timeout=100)
        if result.returncode != 2 or not any(hit["kind"] == "qr_code" for hit in json.loads(result.stdout)[0]["findings"]):
            raise RuntimeError("packaged scanner failed the QR fixture")
        subprocess.run([binary, "pdf", str(Path("tests/fixtures/two-pages.pdf").resolve()),
                        "-o", str(Path(temporary) / "protected.pdf")], cwd=temporary, env=smoke_env, check=True, timeout=100)
    if system == "Windows":
        archive = args.dist / (stage.name + ".zip")
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as package:
            for path in sorted(stage.rglob("*")):
                if path.is_file():
                    package.write(path, path.relative_to(args.dist))
    else:
        archive = args.dist / (stage.name + ".tar.gz")
        with tarfile.open(archive, "w:gz") as package:
            package.add(stage, arcname=stage.name)
    with archive.open("rb") as source:
        digest = hashlib.file_digest(source, "sha256").hexdigest()
    (args.dist / (archive.name + ".sha256")).write_text(f"{digest}  {archive.name}\n", encoding="ascii")


if __name__ == "__main__":
    main()
