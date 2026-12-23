<p align="center">
  <img src="assets/icon.png" width="160" height="160" alt="secretsimage icon">
</p>

<h1 align="center">secretsimage</h1>

<p align="center">
  Automatic, irreversible redaction of secrets and personal data in screenshots.
</p>

<p align="center">
  <a href="https://github.com/stescobedo92/secretsimage/actions/workflows/ci.yml"><img src="https://github.com/stescobedo92/secretsimage/actions/workflows/ci.yml/badge.svg?branch=master" alt="CI"></a>
  <a href="https://github.com/stescobedo92/secretsimage/releases/latest"><img src="https://img.shields.io/github/v/release/stescobedo92/secretsimage" alt="Latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/stescobedo92/secretsimage" alt="License: GPL-3.0"></a>
  <img src="https://img.shields.io/badge/platform-Windows%20%7C%20Linux%20%7C%20macOS-blue" alt="Windows | Linux | macOS">
</p>

Capture a screen region privately, cover credentials and personal data, and review the pixels before sharing. The desktop editor, file commands and PDF exporter run local OCR and barcode detection. They paint permanent solid masks. An optional audit records locations and categories.

## Before / after

![A screenshot full of fake example secrets, then the same screenshot after secretsimage redacted it](docs/images/before-after.png)

The left panel is a synthetic screenshot with fake example data (the AWS
documentation key, a sequential placeholder token, an `@example.com`
address). The right panel is the unedited output of
`secretsimage redact` on it: six findings — AWS key, high-entropy secret,
GitHub token, password, e-mail and private IP — covered with solid fill,
while clean text stays readable. A second `secretsimage scan` of the
redacted image finds nothing. Individual panels:
[before](docs/images/screenshot-before.png) ·
[after](docs/images/screenshot-after.png). Regenerate them with
`python tools/assets/generate_screenshots.py`.

## Download

Prebuilt binaries for **Windows (x86_64)**, **Linux (x86_64)** and
**macOS (arm64)** are published on the
[Releases page](https://github.com/stescobedo92/secretsimage/releases/latest)
with SHA-256 checksums. Releases follow
[Semantic Versioning](https://semver.org/): pushing a `vMAJOR.MINOR.PATCH`
tag that matches `CMakeLists.txt` and `CHANGELOG.md` builds, tests and
publishes all three platforms. Every other commit is built and tested by
CI on the same three OSes, and the binaries are kept as run artifacts.

Before sharing screenshots through Git, install the local pre-push checker and use the protected image workflow. [Local and repository setup](docs/USAGE.md#before-pushing-screenshots)

Install Tesseract OCR with its English language data. Windows and macOS archives include the Qt runtime. On Ubuntu, install `tesseract-ocr libqt6pdf6 libqt6widgets6 libqt6gui6 libx11-6`.

## Modes

| Command | Workflow |
|---|---|
| `secretsimage watch` | Press **Ctrl+Alt+Shift+S**, select a region, review and approve a copy. |
| `secretsimage capture` | Capture and select a region once. |
| `secretsimage review shot.png` | Open the local editor, zoom and drag to add masks before saving or copying. |
| `secretsimage redact shot.png -o safe.png` | Save a protected image and a JSON audit. |
| `secretsimage scan --json shot.png` | Get machine-readable categories, coordinates and status. |
| `secretsimage pdf source.pdf -o safe.pdf` | Render and redact every page, then build a fresh image-only PDF. |

File and CI operations distinguish success (0), processing error (1), findings (2 for `scan` or `redact --fail-on-secret`) and incomplete analysis (3). The PR image workflow scans changed Git blobs with the base branch's tool and policy. It reports regions in the Actions summary.

## What gets covered

Local rules recognize common vendor tokens, connection strings, labelled secrets, private key blocks, email addresses, IPs, validated card and IBAN numbers, US SSNs and high-entropy tokens. All recognized QR codes and barcodes are covered. A version 1 policy can add literal team prefixes and Mexican RFC, CURP and checksum-validated CLABE identifiers. `--require-text` makes an empty OCR result require review.

## Build and test

Use a C++23 compiler, CMake, Python 3 for the tests, Tesseract, Qt 6.4 or newer with Widgets, Test and PDF, and the X11 development headers on Linux. For a separate Qt SDK, point `CMAKE_PREFIX_PATH` at its kit directory.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

## Measured coverage

The synthetic regression corpus contains 60 screenshots with examples and 20 clean screenshots. Release checks require full coverage of the annotated regions, limit masking of clean words, and scan the protected pixels again with real Tesseract. Additional regressions exercise document reconstruction, the review interface and machine-readable codes. [Test plan](docs/TEST_PLAN.md)

## Documentation

- [Usage guide](docs/USAGE.md) — installation, desktop capture, policies and CI.
- [Architecture](docs/ARCHITECTURE.md) — how capture, detection and
  redaction fit together, and the failure policy.
- [Test plan](docs/TEST_PLAN.md) — the human review protocol (PR-3), the
  automated matrix (PR-4), and metric definitions.
- [Security policy](SECURITY.md) — scope, limitations and how to report issues.
- [Privacy policy](PRIVACY.md) — what is processed and stored, and how to delete it.

## License

GPL-3.0. See [LICENSE](LICENSE). Vendored third-party components keep their
own licenses; see [third_party/README.md](third_party/README.md).
