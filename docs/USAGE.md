# Usage

## Installation

Download the archive and matching SHA-256 checksum for your operating system. Extract the full directory. Windows and macOS packages include Qt. Install Tesseract with English language data in its standard location. On Windows use the installer under Program Files. On macOS use `brew install tesseract`. Ubuntu requires `tesseract-ocr libqt6pdf6 libqt6widgets6 libqt6gui6 libx11-6`. For custom installs set `SECRETSIMAGE_TESSERACT` to the executable's absolute path.

## Private capture and review

Run `secretsimage watch` and press **Ctrl+Alt+Shift+S**. Drag across the monitor under the pointer. Press Escape to cancel. `secretsimage capture` offers the same selection once. Zoom in to inspect the protected pixels, drag over any remaining sensitive regions and click **Save image** or **Copy approved image**. The raw capture stays in application memory and the clipboard changes only when you choose Copy. On X11 keep the application open until you paste. macOS needs Screen Recording permission for screen capture. The global shortcut and full-desktop capture on Linux require X11. Use `review` on native Wayland.

```sh
secretsimage capture -o protected.png
secretsimage review received.png -o inspected.png --audit-log review.jsonl
secretsimage watch --timeout 300
```

`watch --observe-clipboard` can review an image another application has already copied. That application and clipboard history may already hold the original. The observer displays a private preview and requires an explicit copy action. `--poll-ms` controls the observation interval.

## Files, PDFs and CI

```sh
secretsimage redact screenshot.png -o screenshot.redacted.png
secretsimage redact attachments/*.png --output-dir redacted
secretsimage scan --json --require-text screenshot.png
secretsimage pdf source.pdf -o protected.pdf --profile team.json
```

Image inputs support static PNG, JPEG and BMP. Animated and unsupported formats fail the scan. Choose distinct inputs, outputs and reports, including across batch files. `redact` creates `<output>.audit.json` unless you provide `--report`. PDFs may contain up to 200 pages, subject to the raster budget. The exported pages preserve page dimensions. Text, forms, links, attachments, original metadata and digital signatures are discarded during reconstruction.

`scan` returns 0 for a completed clean scan, 2 for findings, 3 for incomplete analysis and 1 for processing errors. Scan expects at least two OCR words in one pass by default. Profiles can set `minTextWords` from 1 to 64. Use `--allow-no-text` for graphics where text is optional. An ambiguous key, uncertain barcode, missing required text or exhausted analysis budget blocks unattended approval. `scan --json --stdin` reads a single image from binary standard input. `--fail-on-secret` also makes `redact` return 2 when it finds something.

## Project policy

Pass `--profile team.json`. For the built-in pull-request job commit the policy as `.secretsimage.json` at the repository root. Changes to the profile take effect in PR reviews after they reach the base branch.

```json
{"version":1,"country":"MX","prefixes":["TEAM_","CLIENT-"],"requireText":true}
```

For structured screenshots, add `"textRegions": [[0,0,100,30],[0,70,100,30]]`. Each rectangle uses integer percentages `[x,y,width,height]`. The center of at least one OCR word must fall inside each configured rectangle. A word elsewhere does not cover it.

All fields except `version` are optional. `country` enables Mexican RFC, CURP and CLABE detection. Prefixes are literal, case-sensitive strings of 2–32 letters, digits, underscores or hyphens, with up to 64 entries. Invalid profiles stop processing. Use `requireText` for inputs expected to contain text.

| Other flag | Effect |
|---|---|
| `--ip-mode private`, `all` or `off` | Select the scope of IPv4 detection. |
| `--padding N` | Add a margin around detected regions, in pixels. The default is 4. |
| `--no-high-entropy` | Disable the generic token rule. |
| `--ocr-upscale N` | Add an upscaled OCR pass. The default is 2. Use 1 for native scale. |

## Before pushing screenshots

Export an opaque PNG with the redaction tool before adding it to Git. Install the hook from a trusted release or checkout with Python 3. The scanner path must point to an installed executable. The installer copies the checker and its policies into the Git hooks directory.

    python tools/install_image_hook.py --repo . --scanner /absolute/path/to/secretsimage

The hook checks introduced commits before upload, including images subsequently removed on that branch. Reinstall it when upgrading the release or the trusted image policy. Each clone needs its own installation. GitHub receives objects before it runs the server check.

The PR workflow reads proposed objects by hash, identifies image contents as well as filenames, and runs the base branch's scanner and policy. A clean publication check requires a canonical, opaque PNG or BMP produced by the encoder. Export a JPEG as PNG for publication. The default profile requires text. The base branch can assign another profile to specific paths in `.github/image-review.json`, for example the artwork profile for assets. For a matching local check, run:

    secretsimage scan --canonical --profile .secretsimage.json capture.png

The required GitHub status is named `trusted-image-review`. The report contains file names, categories and coordinates. To enforce it in another repository, require this status from GitHub Actions in the default branch protection. In a public repository, create an active Actions event policy allowing `pull_request_target` for the exact workflow path `.github/workflows/pr-images.yml`. Keep the event restricted for other workflows. [GitHub Actions event policy](https://docs.github.com/en/actions/reference/security/securely-using-pull_request_target#default-policy-for-pull_request_target)

Audit logs open once per desktop session. On POSIX select a directory owned by your account that other users cannot write to. Protected files use owner-only permissions and preserve stricter existing owner permissions. Review records identify manual approvals and distinguish file-byte hashes from clipboard pixel hashes. PDF parsing and rendering run in a separate worker with a 1 GiB memory budget, per-read time limits and a five-minute document budget.
