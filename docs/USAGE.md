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

`scan` returns 0 for a completed clean scan, 2 for findings, 3 for incomplete analysis and 1 for processing errors. An ambiguous or incomplete private key block, exceeded detector budget or required text missing needs review. `scan --json --stdin` reads a single image from binary standard input. `--fail-on-secret` also makes `redact` return 2 when it finds something.

## Project policy

Pass `--profile team.json`. For the built-in pull-request job commit the policy as `.secretsimage.json` at the repository root. Changes to the profile take effect in PR reviews after they reach the base branch.

```json
{"version":1,"country":"MX","prefixes":["TEAM_","CLIENT-"],"requireText":true}
```

All fields except `version` are optional. `country` enables Mexican RFC, CURP and CLABE detection. Prefixes are literal, case-sensitive strings of 2–32 letters, digits, underscores or hyphens, with up to 64 entries. Invalid profiles stop processing. Use `requireText` for inputs expected to contain text.

| Other flag | Effect |
|---|---|
| `--ip-mode private`, `all` or `off` | Select the scope of IPv4 detection. |
| `--padding N` | Add a margin around detected regions, in pixels. The default is 4. |
| `--no-high-entropy` | Disable the generic token rule. |
| `--ocr-upscale N` | Add an upscaled OCR pass. The default is 2. Use 1 for native scale. |

The **PR image review** workflow reads changed image blobs, reports statuses and boxes, and fails on findings, unsupported content or incomplete analysis. The summary contains file names, categories and coordinates. Originals and decoded values are excluded.
