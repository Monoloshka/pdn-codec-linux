# Paint.NET (.pdn) Codec for Linux

Created with the help of the Claude AI.

Allows Linux programs to open Paint.NET (`.pdn`) files as regular images and display thumbnails for them, just like `.png` and `.jpg` files.

| What | How it works |
|---|---|
| **GTK / gdk-pixbuf** (Xviewer, Eye of GNOME, Nemo, Nautilus, Thunar, gThumb, Pix…) | gdk-pixbuf module `libpixbufloader-pdn.so` |
| **Thumbnails** in file managers | `pdn.thumbnailer` file + `pdn-thumbnailer` program |
| **Qt5 / Qt6** (`QImage`, `QImageReader`, `QPixmap`) | `QImageIOPlugin` plugin `qpdn.so` |
| **KDE** (Gwenview, Dolphin, digiKam, KolourPaint…) | The same Qt plugin; for thumbnails in Dolphin, use `--kde` (see below) |
| Command line | `pdn2png file.pdn output.png` |

All layers are merged into a single image, taking into account each layer's visibility, opacity, and blending mode (all 14 Paint.NET blending modes are supported). Hidden layers are not rendered, just as in Paint.NET.

## Installation

Requirements: a C compiler, `make`, `pkg-config`, gdk-pixbuf headers, and zlib. For Qt plugins, you also need `cmake` and Qt5 and/or Qt6 headers (whichever is available will be built).

```sh
# Debian / Ubuntu / Linux Mint:
sudo apt install build-essential pkg-config libgdk-pixbuf-2.0-dev zlib1g-dev
sudo apt install cmake qt6-base-dev qtbase5-dev        # optional, for Qt/KDE

./install.sh            # builds and installs (will ask for sudo)
```

Options: `--no-qt` (GTK only), `--kde` / `--no-kde` (automatically detected via `XDG_CURRENT_DESKTOP`).

Then restart your file manager: `nemo -q`, `nautilus -q`, or `thunar -q`. Already-open image viewers must also be restarted.

Uninstallation: `./uninstall.sh`.

> gdk-pixbuf cannot load modules from a home directory, so installation is system-wide (`/usr`).
> To use a different prefix: `make install PREFIX=/usr/local DESTDIR=...` (for packaging).

### Verification

```sh
xdg-mime query filetype file.pdn                  # image/x-paintnet
gdk-pixbuf-query-loaders | grep -i pdn            # module is registered
pdn2png file.pdn test.png                         # conversion
```

## If thumbnails are missing

1. The file type must be recognized as `image/x-paintnet` (see the command above). **This is important:** gdk-pixbuf selects modules based on the MIME type from the shared-mime-info database, not based on the file's initial bytes. The installer registers the type (`/usr/share/mime/packages/paintnet.xml`) and runs `update-mime-database`.
2. File managers remember failed thumbnail-generation attempts. The installer clears `~/.cache/thumbnails/fail`. To do it manually:

   `rm -rf ~/.cache/thumbnails/fail && nemo -q`

3. In Nemo/Nautilus, the “Show thumbnails” option must not be disabled (Settings → Preview).
4. Manually: `pdn-thumbnailer -s 128 file.pdn /tmp/t.png`. If this fails, the error message will help identify the cause.

### KDE and Dolphin

The Qt plugin allows Gwenview and other applications to open `.pdn` files. However, Dolphin only generates thumbnails for file types in its own list. `image/x-paintnet` is not included in that list, but KIO checks parent types in the hierarchy.

Therefore, `--kde` installs `paintnet-kde.xml`, which declares `.pdn` as a subtype of `image/png` (the file is not actually converted into PNG; it is still opened based on its contents). As a side effect, applications capable of opening PNG files will also be offered for `.pdn` files. If this is undesirable, do not use `--kde`.

## How it works

The entire core is contained in a single file, `src/pdn.c` (C99 + zlib, approximately 1,100 lines including comments), and is independent of GTK and Qt.

1. The file begins with `PDN3`, a 3-byte XML length, and an XML header containing the image dimensions and a base64-encoded thumbnail.
2. Next comes a .NET object graph serialized using `BinaryFormatter` (the MS-NRBF format). It is parsed as data: types are not loaded, and code is not executed.
3. The data is extracted from `Document → LayerList → BitmapLayer → Surface → MemoryBlock`.
4. Layer pixel data is stored after the object graph in chunks (gzip-compressed or uncompressed, with chunks appearing in any order).
5. Layers are composited from bottom to top using the Paint.NET formula:

   `G = (a−ab)·A + (b−ab)·B + ab·F(A,B)`

For thumbnails up to 256 px, the embedded thumbnail from the file is used (Paint.NET generates it automatically). This is instant, even for very large documents. If a larger thumbnail is needed, or if no embedded thumbnail exists, the layers are composited again. To force this: `pdn-thumbnailer --full`.

Security: all sizes and indices are validated, with limits (up to 65,535 px per side, 268 megapixels per layer, limits on nesting depth and object count). Layer pixels are decompressed one at a time rather than all at once.

## Sources

The format and blending formulas were analyzed using: `pypdn/reader.py` (MIT), `Kaint/Pdn.cpp`, `Pane/PdnFormat.cpp`, `paintnotnet/mod.rs`, PaintCraft test fixtures, and the MS-NRBF specification. The test files in `tests/data` were taken from pypdn (license in `tests/data/LICENSE-pypdn.txt`).

## Issues detected

Unable to set a .pdn image as desktop background in Linux Mint.

Unable to save .pdn image rotation in Xviewer
