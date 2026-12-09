# Reproducible test plan

All secrets in every test are **fake but format-real**: credit-card
numbers carry a valid Luhn digit, IBANs a valid mod-97 check pair, tokens
the real vendor lengths. The corpus is regenerated deterministically from
a seed by `gen_synthetic`, so every run sees the same 60 secret + 20
clean screenshots unless parameters say otherwise.

## PR-3 — Human review

Goal: catch what automation cannot — secrets still readable to a person,
and non-sensitive text needlessly covered.

1. Generate the corpus:
   `gen_synthetic --out corpus --secret-cases 60 --clean-cases 20 --seed 20261105`
2. Redact it:
   `secretsimage redact corpus/*.png --output-dir corpus-redacted`
3. A reviewer opens each original/redacted pair side by side at **200%
   zoom** and records, per image:
   - any secret (from `corpus/manifest.json`) still legible, even
     partially, after redaction;
   - any non-sensitive text that was covered.
4. Acceptance: zero legible secrets; covered clean text within the
   over-redaction budget below. File every miss as an issue with the case
   name (e.g. `secret-17`) and the OCR text — the case is reproducible
   from the seed.

## PR-4 — Automated matrix

The maintained suite runs under CTest:

| CTest entry | Label | What it proves |
|---|---|---|
| `unit` | `unit` | Detector formats and validators, solid-fill invariants, audit log never leaks values, and the metric gate below at ground-truth OCR level across font sizes 12/18 px and light/dark themes, JPEG q60/q80/q95 geometry. |
| `ocr_e2e` | `ocr`, `requires-ocr` | Real Tesseract at 14 px and 18 px: redact, OCR again, require **zero** recoverable secrets, every painted region a single solid color, and ≥ 90% ground-truth ink coverage. A missing engine fails mandatory CI and release runs. |

```sh
ctest --test-dir build -L unit --output-on-failure
ctest --test-dir build -L ocr  --output-on-failure
```

## Metrics

| Metric | Definition | Target |
|---|---|---|
| Secret recall | ground-truth secrets whose pixels are fully solid-filled / total | report |
| Token/key recall | same, restricted to token & key kinds | ≥ 99% |
| Residual leak | secrets recoverable by OCR after redaction | 0 |
| Over-redaction | clean words covered / clean words total | ≤ 5% |
| Latency p95 | per image, end to end | ≤ 2 s |
| Field signal | images with secrets found in the monthly attachment review | trending down |

### Release acceptance

The 0.2.0 corpus includes complete synthetic PEM documents. The ground-truth matrix covers 132 sensitive regions and the real OCR matrix covers 36. The latter reprocesses protected pixels and checks for residual findings. Set `SECRETSIMAGE_REQUIRE_OCR=1` to make a missing OCR executable fail the required suite.

CTest also exercises the region selector, cancellation, zoom and manual review approval, QR and Code 128 re-scans, strict text policies, Mexican identifiers, conflicting paths, animated images, clipboard changes, and reconstruction of different-sized PDF pages. The PDF test compares page geometry, verifies that selectable text and the source title disappear, inspects masked pixels, and checks an existing export survives a failure on the second page. The PR integration tests use synthetic Git blobs and the native CLI.

Each CI matrix job tests the packaged scanner on a QR image and a two-page PDF before uploading its archive.
