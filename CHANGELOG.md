# Changelog

## 1.2.0 (2026-11-30)

* Focus on gdk-pixbuf on Ubuntu, Debian, Linux Mint and other .deb systems: the Qt plugins,
  the glycin loaders and the recipes for other distributions were removed.
* Security: the header numbers (width, height, layers) are read within the header; a crafted
  file could make the reader run past the end of the buffer, and oversized numbers wrapped
  around instead of being clamped.
* Security: a .pdn that holds another format is passed only to the PNG, JPEG, GIF, BMP or
  WebP loader, never to any installed loader chosen by content.
* Security: the Drawing repair rewrites the file only if Drawing left a PNG there.
* Security: a header that lies about the image size (e.g. 1x1 for an 800x600 picture) no longer
  makes a thumbnail request scale to a gigantic size (128 px became 102400 x 76800).
* Security: no signed integer overflow for a huge layer count in the header, and the memory limit
  for saving with an "Edits" layer uses the real layer count, not the header's.
* The header's width/height/layers are taken only from the <pdnImage> tag itself, in any order;
  a name inside another attribute's value or in an inner tag (such as <thumb>) is ignored.
* Security: translated format strings are checked by the compiler; hardening flags for manual
  builds; crafted-file tests and a fuzzer (`make fuzz`) run under AddressSanitizer.

## 1.1.0 (2026-11-27)

* Writing .pdn files (saving in Xviewer, the Cinnamon wallpaper cache).
* Resolution (`x-dpi`/`y-dpi`) and `compression` options, like PNG.
* Translations via gettext: Afrikaans, Arabic, German, Spanish, Hindi, Japanese, Russian, Swahili.
* Debian/Ubuntu/Linux Mint package.
* Rotating and flipping a multi-layer file in a viewer keeps all layers; other edits of the same
  size are saved as a separate top layer "Edits".
* The image size is reported from the header (fast file properties; size for damaged files).
* A .pdn file that contains PNG/JPEG is opened and gets a thumbnail.
* Drawing saves .pdn as PNG, bypassing the loader; on exit the loader rewrites the file with layers.
