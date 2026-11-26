
Paint.NET (.pdn) Codec for Linux

Created with the help of the Claude AI.
Allows Linux applications to open Paint.NET (.pdn) files as standard images and display thumbnails for them, just like .png and .jpg.

Target / Component	How It Works
GTK / gdk-pixbuf (Xviewer, Eye of GNOME, Nemo, Nautilus, Thunar, gThumb, Pix…)	gdk-pixbuf module libpixbufloader-pdn.so
Thumbnails in file managers	pdn.thumbnailer entry + pdn-thumbnailer binary
Qt5 / Qt6 (QImage, QImageReader, QPixmap)	QImageIOPlugin plugin qpdn.so
KDE (Gwenview, Dolphin, digiKam, KolourPaint…)	Same Qt plugin; Dolphin thumbnails require --kde (see below)
Command line	pdn2png file.pdn output.png

All layers are composited into a single image taking into account each layer's visibility, opacity, and blend mode (all 14 Paint.NET blend modes are supported). Hidden layers are not rendered, just like in Paint.NET itself.

Installation

Requires a C compiler, make, pkg-config, and development headers for gdk-pixbuf and zlib. For Qt plugins, cmake and Qt5 and/or Qt6 development headers are also required (whichever are installed will be built).
sh
# Debian / Ubuntu / Linux Mint:
sudo apt install build-essential pkg-config libgdk-pixbuf-2.0-dev zlib1g-dev
sudo apt install cmake qt6-base-dev qtbase5-dev        # optional, for Qt/KDE

./install.sh            # builds and installs (will prompt for sudo)
Используйте код с осторожностью.
Options: --no-qt (GTK only), --kde / --no-kde (auto-detected via XDG_CURRENT_DESKTOP).
After installation, restart your file manager: nemo -q, nautilus -q, or thunar -q. Any already-open image viewers also need to be restarted.
Uninstall: ./uninstall.sh.
gdk-pixbuf cannot load modules from the home directory, so installation is system-wide (/usr).
For a custom prefix: make install PREFIX=/usr/local DESTDIR=... (for packaging).

Verification

sh
xdg-mime query filetype file.pdn                  # image/x-paintnet
gdk-pixbuf-query-loaders | grep -i pdn            # module is registered
pdn2png file.pdn check.png                        # conversion test
Используйте код с осторожностью.

Troubleshooting Missing Thumbnails

1. The file type must be detected as image/x-paintnet (using the command above). This is important: gdk-pixbuf selects the loader module based on the MIME type from the shared-mime-info database rather than magic bytes. The installer registers this type (/usr/share/mime/packages/paintnet.xml) and runs update-mime-database.
2. File managers cache failed thumbnail attempts. The installer clears ~/.cache/thumbnails/fail; to do it manually:
rm -rf ~/.cache/thumbnails/fail && nemo -q.
3. Make sure "Show thumbnails" is not disabled in Nemo/Nautilus (Preferences → Preview).
4. Test manually: pdn-thumbnailer -s 128 file.pdn /tmp/t.png. If an error occurs here, it will explain the cause.

KDE and Dolphin

The Qt plugin enables Gwenview and other Qt apps to open .pdn files. However, Dolphin only generates thumbnails for MIME types on its own internal allowlist. While image/x-paintnet is not on that list, KIO traverses up the parent MIME type chain. Therefore, --kde installs paintnet-kde.xml, which declares .pdn as a subclass of image/png (this does not turn the file into a PNG—it is still opened based on its actual content). Side effect: applications capable of opening PNGs will be suggested in "Open With" menus for .pdn files. If you do not want this, omit --kde.

How It Works

The entire core resides in a single file, src/pdn.c (C99 + zlib, around 1,100 lines with comments), with zero dependencies on GTK or Qt.
1. The file begins with the PDN3 magic signature, a 3-byte XML length, and an XML header containing dimensions and a base64-encoded thumbnail.
2. This is followed by a .NET BinaryFormatter (MS-NRBF) object graph. It is parsed strictly as raw data: no types are loaded and no code is executed.
3. The parser extracts Document → LayerList → BitmapLayer → Surface → MemoryBlock from the graph.
4. Layer pixel data is stored after the object graph in chunks (gzip-compressed or uncompressed, with chunk indices in arbitrary order).
5. Layers are composited bottom-to-top using the Paint.NET blending formula: G = (a−ab)·A + (b−ab)·B + ab·F(A,B).
For thumbnails up to 256 px, the embedded thumbnail stored inside the file by Paint.NET is used directly—making it instantaneous even for huge documents. If a larger size is requested or no embedded thumbnail exists, the layers are composited from scratch. To force full compositing: pdn-thumbnailer --full.
Security & Limits: All sizes and indices are bounds-checked, with strict limits enforced (up to 65,535 px per side, 268 megapixels per layer, maximum nesting depth, and object count limits). Layer pixel chunks are decompressed one by one rather than all at once.

Credits & References

The file format and blending formulas were reverse-engineered using references from: pypdn/reader.py (MIT), Kaint/Pdn.cpp, Pane/PdnFormat.cpp, paintnotnet/mod.rs, PaintCraft fixtures, and the MS-NRBF specification. Test files in tests/data are taken from pypdn (see tests/data/LICENSE-pypdn.txt).
