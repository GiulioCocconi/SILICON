# libqicad worksheet reader

This is a read-only extract of [libqicad at commit e198acfa3ccb9f6cc5577231454a56a1b2d7c935](https://github.com/beelsebob/libqicad/tree/e198acfa3ccb9f6cc5577231454a56a1b2d7c935).
The upstream code and worksheet test fixture are licensed under GPL-3.0-or-later.
See [LIBQICAD_GPL.txt](../../resources/app/licenses/LIBQICAD_GPL.txt).

- `src/Worksheet.cpp` retains the upstream worksheet binder, legacy text conversion and coordinate helpers. Its entry point accepts text and returns `worksheet::Content` directly. The worksheet items are stored by value.
- The supporting headers and sources retain the drawing data types, S-expression reader, validation and opaque data used by the binder. Document editing, serialization, source-layout tracking, and unrelated file formats were removed. The lexer limits nesting to 128 lists.
- The binder retains upstream base64 decoding from `src/Detail/ImageResolution.cpp` and the worksheet's legacy hex decoder. It passes the resulting image bytes to the caller. Qt validates and decodes the image when rendering.
- `tests/full.kicad_wks` is upstream's `Tests/Data/full.kicad_wks`.
