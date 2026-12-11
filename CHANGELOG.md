# Changelog

All notable changes to this project are documented here. The format is
based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and
this project adheres to [Semantic Versioning](https://semver.org/).

## [Unreleased]

## [0.2.1] - 2026-12-11

### Security

- Bound PNG inflation to the exact scanline geometry, cap native image decoder allocations across the process and reject multi-picture JPEG inputs. Publication checks verify opaque, canonical image bytes.
- Pair PEM delimiters by label, reconstruct fragmented regional and team identifiers, and require OCR evidence in configured regions.
- Update ZXing-C++ to 3.2.2 and send uncertain barcode regions to private review.
- Isolate PDF parsing and rendering behind memory and document deadlines. Keep prior output intact on failure.
- Pin open audit descriptors, preserve private file permissions, protect the active profile and log the exact saved-file hash and review decision.
- Recheck X11 clipboard contents after recognition. Review Git image objects by content and offer an installable pre-push check. The trusted PR workflow reports its verdict on the proposed commit.

## [0.2.0] - 2026-12-09

### Added

- Private regional capture with a global shortcut and a local review editor with zoom, permanent manual masks and explicit approval.
- Versioned project policies, team identifier prefixes and Mexican RFC, CURP and CLABE detection.
- Local QR and barcode masking, changed-image PR summaries and raster-only multipage PDF export.

### Security

- Replaced automatic clipboard rewriting with private capture. External clipboard observation is opt-in. Stale copies and failed native writes are handled explicitly.
- Preserved overlapping regions and complete PEM bodies. Incomplete scans, OCR timeouts and missing required text block unattended export.
- Isolated Tesseract execution with a trusted absolute path and anonymous pipes. Bounded file, image, clipboard, PDF and OCR resource use.
- Updated image codecs, restricted input to supported static images and flattened transparency before recognition and export.
- Rejected aliasing paths and colliding batch destinations, staged protected files, surfaced audit errors and removed window titles from audits.
- Pinned CI actions, restricted release write permission and required real OCR and package smoke tests on all three platforms.

## [0.1.1] - 2026-11-06

### Changed

- Windows executable now carries complete VERSIONINFO metadata (product,
  company, file/product version, description, copyright) generated from
  the project version alongside the embedded icon. Unsigned binaries with
  blank version metadata are a classic Microsoft Defender ML
  false-positive trigger; the 0.1.0 package was flagged this way during
  winget Installation Validation even though signature scans are clean.
- End-user release archives no longer bundle `gen_synthetic`. It is a
  test-corpus development tool that embeds fake credential strings by
  design; it remains available in per-commit CI artifacts and from source
  builds (`SECRETSIMAGE_BUILD_TOOLS`).

## [0.1.0] - 2026-11-05

### Added

- C++23 core library: PNG/JPEG/BMP image handling, multi-scale OCR via an
  external Tesseract process, and a secret/PII detector (vendor tokens,
  JWTs, connection strings, labelled assignments, e-mail, private IPs,
  IPv6, Luhn-validated cards, mod-97-validated IBANs, SSNs, high-entropy
  tokens) with OCR-noise tolerance for split tokens and `=` misread as `-`.
- Irreversible solid-fill redactor with padded, merged boxes, and an
  audit log (JSON) that records kinds and locations but never values.
- Clipboard watch mode for Windows (Win32), macOS (NSPasteboard) and
  Linux/X11, with foreground-application identification for the log.
- CLI modes `redact` (file/CI), `scan` (CI gate, exit code 2) and `watch`.
- Deterministic synthetic corpus generator and metrics suite covering the
  PR-3 human-review corpus and the PR-4 automated matrix.
- GitHub Actions pipelines: build + test matrix (Linux, Windows, macOS)
  and a SemVer-tag release workflow with checksummed artifacts.
