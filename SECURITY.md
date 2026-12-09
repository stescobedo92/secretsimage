# Security policy

## Reporting a vulnerability

Report security issues privately to the repository maintainer. Include the affected version, operating system and a synthetic example if possible. Use fabricated credentials in reports.

## Security boundaries

Private capture and review keep the original screenshot out of the clipboard. Optional observation starts after another application has copied an image. Existing clipboard history and earlier copies can retain that original.

OCR and barcode recognition depend on image quality. Inspect the preview before sharing material with small, rotated, low-contrast or obscured text. Use a profile with `requireText` when text is expected. An incomplete analysis blocks unattended exports. When required text is absent the editor preserves known barcode masks and requires an additional manual mask before approval. Partial key blocks and processing failures block export.

OCR runs locally with bounded input, output and execution time. Images and text travel through anonymous pipes. Private staging directories hold protected output during file export. A PDF export rasterizes every page into a new document. Audit records omit matched text, barcode payloads and window titles. User-chosen file names and geometries may still be sensitive.

Install Tesseract and the application in trusted locations. `SECRETSIMAGE_TESSERACT` explicitly designates a trusted executable. The default search uses system installation directories.

## Supported versions

The latest release on the default branch receives fixes. Rotate credentials if an original has already been shared.
