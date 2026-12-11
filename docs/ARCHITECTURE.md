# Architecture

## Capture and publication

`capture` and the global shortcut use Qt to snapshot the screen into memory. A region selector crops the snapshot, then releases the full frame. The reviewer sees the automatically masked pixels, can add solid rectangles, and controls each save or clipboard copy. AppKit, Win32 and the Qt Linux clipboard backend publish the approved pixels. On X11 the owning application serves clipboard requests until the paste completes.

Optional observation through `IClipboard` uses the OS change counter where one exists and pixel fingerprints otherwise. A changed counter discards an obsolete preview. Without a counter, the observer reads the current image again and compares its dimensions and fingerprint after OCR. A read or OCR error leaves the change eligible for retry. The observer can present protected pixels but cannot revoke copies made by another application.

## Image analysis

1. Validate container size, frame type and raster dimensions before decoding. Accept static PNG, JPEG and BMP, up to 128 MiB encoded, 32 million pixels and 32,768 pixels per side.
2. Composite alpha onto white to give OCR, machine-code detection and export the same visible content. ZXing-C++ supplies positions for QR codes and linear or other readable symbols. Payloads stay out of reports.
3. Launch the configured absolute Tesseract executable directly with a restricted environment and its own install directory as its working directory. Send PNG on standard input and receive TSV on standard output. Each pass has a 30-second deadline and an 8 MiB output limit.
4. Group word boxes into lines. Match vendor patterns and checksum rules, team identifiers and enabled regional rules. Merge native and upscaled detections while preserving partially overlapping regions. A complete PEM block covers the span between anchored delimiters with matching labels. The detector corroborates ambiguous OCR dash glyphs against an exact reading at the same position. A partial block requires review.
5. Clip and pad rectangles, paint solid pixels and re-encode. JSON audits contain types, positions, lengths, fingerprints and timing. User-supplied file names may appear. Window titles and OCR text are excluded.

## Files and documents

Validate all batch destinations before writing. Protected files are staged privately beside the destination. On POSIX they publish with owner-only access and preserve stricter owner permissions. The audit log holds a verified descriptor for the session.

PDF parsing and rendering run in a budgeted worker. The parent requests one page at a time over private pipes, validates its geometry and protects its pixels before adding them to a new PDF. A failed page or an expired document deadline discards the staged output.

## Git publication

The local pre-push check examines the commits before transmission. The PR workflow builds the scanner from the trusted base, fetches proposed objects without a checkout, and inspects their signatures and canonical raster representations. Only isolated status-reporting jobs can write commit statuses. The release job compares the SemVer tag with CMake and the changelog before building and publishing the checksummed packages on Windows, Linux and macOS.
