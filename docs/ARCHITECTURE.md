# Architecture

## Capture and publication

`capture` and the global shortcut use Qt to snapshot the screen into memory. A region selector crops the snapshot, then releases the full frame. The reviewer sees the automatically masked pixels, can add solid rectangles, and controls each save or clipboard copy. AppKit, Win32 and the Qt Linux clipboard backend publish the approved pixels. On X11 the owning application serves clipboard requests until the paste completes.

Optional observation through `IClipboard` uses the OS change counter where one exists and pixel fingerprints otherwise. A changed counter discards an obsolete preview. A read or OCR error leaves the change eligible for retry. The observer can present protected pixels but cannot revoke copies made by another application.

## Image analysis

1. Validate container size, frame type and raster dimensions before decoding. Accept static PNG, JPEG and BMP, up to 128 MiB encoded, 32 million pixels and 32,768 pixels per side.
2. Composite alpha onto white to give OCR, machine-code detection and export the same visible content. ZXing-C++ supplies positions for QR codes and linear or other readable symbols. Payloads stay out of reports.
3. Launch the configured absolute Tesseract executable directly with a restricted environment and its own install directory as its working directory. Send PNG on standard input and receive TSV on standard output. Each pass has a 30-second deadline and an 8 MiB output limit.
4. Group word boxes into lines. Match vendor patterns and checksum rules, team identifiers and enabled regional rules. Merge native and upscaled detections while preserving partially overlapping regions. A complete PEM block covers the span from header through footer. A partial block requires review.
5. Clip and pad rectangles, paint solid pixels and re-encode. JSON audits contain types, positions, lengths, fingerprints and timing. User-supplied file names may appear. Window titles and OCR text are excluded.

## Files and documents

Validate all batch destinations, including reports, against every source and each other. This includes existing hard links and canonical paths. Stage protected data beside the destination and use atomic replacement. A PDF is read into a bounded buffer and rendered at 144 dpi by Qt PDF. Each page goes through the image pipeline. The writer builds a fresh PDF from sanitized rasters and publishes after the final page succeeds. The document limit is 200 pages and 200 million total rendered pixels.

## Pull requests and releases

The PR job checks out the trusted base and reads changed Git objects from the proposed revision. The base scanner and policy run with a read-only job token. Output contains statuses and coordinates. CI on Windows, Linux and macOS builds, tests and exercises the packaged tool. The release job compares the SemVer tag with CMake and the changelog before publishing the archives and SHA-256 sums.
