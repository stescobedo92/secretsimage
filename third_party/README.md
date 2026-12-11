# Vendored third-party code

The application uses the following third-party components. The codec and recognition sources are available in this checkout.

| Component | Location | License | Notes |
|---|---|---|---|
| stb_image, stb_image_write, stb_truetype | `stb/` | Public domain / MIT (see file headers) | Single-header libraries by Sean Barrett et al., pinned at [6b5799b](https://github.com/nothings/stb/tree/6b5799bae8a1fe3792691ef4b72ae26434c3e799). `stb_truetype` is used only by the synthetic corpus renderer. |
| font8x8 (basic) | `../tools/synthetic/font8x8_basic.h` | Public domain | By Daniel Hepper / Marcel Sondaar. Local patch: the glyph array type was changed from `char` to `unsigned char` so 0x80-0xFF bytes are not a narrowing conversion under MSVC/GCC. |
| DejaVu Sans Mono | `../tools/synthetic/fonts/` | Bitstream Vera / public domain (see `DejaVu-LICENSE.txt`) | Runtime input for the synthetic corpus renderer only; never linked into the application. |
| ZXing-C++ | `zxing-readers.tar.gz` | Apache-2.0 | Reader sources from [v3.2.2](https://github.com/zxing-cpp/zxing-cpp/tree/16f1d281f280700abb73ea14b16f6af197a98a09). CMake verifies the archive's SHA-256. |
| QHotkey | `qhotkey/` | BSD-3-Clause | Platform shortcut backends from [4e3a244](https://github.com/Skycoder42/QHotkey/tree/4e3a244d87f1f7e741e1395f2ffe825f3a8ada45). |
| Qt 6 and Qt PDF | system or bundled shared libraries | LGPL-3.0 / GPL-3.0 and component-specific licenses | Bundled kits include SDK SPDX manifests. The build workflow records the exact kit. [Qt sources and notices](https://www.qt.io/development/open-source-lgpl-obligations) |

The local stb PNG reader uses its fixed-size inflation API with an exact scanline budget for both sequential and Adam7 images. The stb allocator enforces a shared 768 MiB decoder limit, including concurrent reads and transient reallocation. Preserve both limits on codec updates.

Tesseract is a separate executable. Tests use small synthetic fixtures with fabricated content. To reproduce the ZXing source archive from the pinned checkout run `git archive --format=tar.gz --prefix=zxing/ -o zxing-readers.tar.gz HEAD core LICENSE zxing.cmake`.
