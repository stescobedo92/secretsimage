# Privacy policy

This policy covers the `secretsimage` program, version 0.1.0 and later.
Last updated: 22 December 2026.

## Summary

- `secretsimage` works entirely on your computer. It makes no network
  connections. It has no accounts, telemetry, crash reports or update checks.
- Images, recognized text and audit data are never sent to the developer or to
  anyone else.
- Files stay on your computer until you delete them. Versions 0.1.x can leave
  an unredacted temporary copy behind if they are interrupted. See
  [Temporary files](#temporary-files).

## What the program processes

| Source | When |
|---|---|
| Image files, and PDF files from 0.2.0 | You pass them to a command. |
| Images on the clipboard | While `watch` runs in 0.1.x. From 0.2.0, only with `watch --observe-clipboard`. |
| The screen | From 0.2.0, when you use `capture` or press the `watch` shortcut. The program takes a picture of the monitor under the pointer in memory and keeps only the region you select. |

Text recognition is done by Tesseract OCR, a separate program installed on your
computer.

## What the program stores

| Data | Where | How long |
|---|---|---|
| Redacted images and PDF files | The path you choose | Until you delete them |
| Audit report of `redact` | `<output>.audit.json`, or the path in `--report` | Until you delete it |
| Audit log | The path in `--audit-log`. Without that option there is no log. | Until you delete it. New entries are added at the end, with no size or age limit. |
| Temporary files | See below | Normally until the operation ends |

The program has no settings file. The window for saving files, from 0.2.0, is
provided by Qt and the operating system, which may remember the last folder you
used.

### Audit data

An audit entry contains the program version, the time, the input and output file
names without their folders, the image size, SHA-256 fingerprints of the input
and the output, the processing time, and the type, position and length of each
finding. From 0.2.0 it also records how the image was approved and a fingerprint
of the profile.

With `watch --audit-log`, versions 0.1.x also record the name of the active
application and the title of its window. Later versions do not record window
titles.

Audit data never contains the image, the recognized text or the detected values.
File names and window titles can still reveal something, so check an audit file
before you share it.

### Temporary files

**Versions 0.1.x** write the original image and the recognized text, both
unredacted, to the temporary folder of your user account so that Tesseract can
read them. Their names start with `secretsimage-ocr-`. The program deletes them
when each recognition ends. If the program is killed or the computer shuts down
in the middle of a recognition, they can stay there until you delete them.

**From version 0.2.0**, images and text go to Tesseract through memory and are
not written to temporary files. While it saves a result, the program keeps the
already redacted output in a folder whose name starts with `.secretsimage-`, next
to the destination. That folder is deleted at the end, but an interruption can
leave it behind.

## Clipboard

**Versions 0.1.x**: `watch` checks the clipboard at intervals, every 200 ms by
default. When it finds a secret in a new image, it replaces the image with a
redacted copy. Until the check and the text recognition finish, which can take a
few seconds, other programs can read and paste the original. If recognition fails
or finds nothing, the original stays on the clipboard.

**From version 0.2.0**, the clipboard changes only when you choose to copy an
approved image.

In all versions, the clipboard history or clipboard sync of your system may keep
or transmit an image that another program copied. `secretsimage` does not control
or erase those copies.

## Sharing

The program shares nothing. What you do with its output is your decision.

The repository also has optional tools for Git. The pre-push check runs on your
computer. If you set up the pull request workflow, GitHub processes the images of
your pull requests under its own privacy terms, and the run summary shows file
names, categories and positions.

## How to delete your data

- Delete the redacted files, the audit reports and the audit log from the paths
  you chose.
- With 0.1.x, after an interruption, delete the files that start with
  `secretsimage-ocr-` from your temporary folder: `%TEMP%` on Windows, `$TMPDIR`
  or `/tmp` on macOS and Linux.
- From 0.2.0, after an interruption, delete any folder that starts with
  `.secretsimage-` next to your output files.

Uninstalling the program does not delete the files you created with it.

## Limits

Detection depends on text recognition and can miss sensitive data. Look at the
result before you share it. The [security policy](SECURITY.md) explains the
limits.

## Changes and questions

Changes to this policy are published in this file, and its
[history](https://github.com/stescobedo92/secretsimage/commits/master/PRIVACY.md)
is public. For questions, open an
[issue](https://github.com/stescobedo92/secretsimage/issues). Issues are public,
so do not include real screenshots or secrets.
