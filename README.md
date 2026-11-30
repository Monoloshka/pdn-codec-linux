# pdn-pixbuf: Paint.NET (.pdn) files on Ubuntu, Debian and Linux Mint

**English** | [Русский](README-ru.md)

Created with the help of the Claude AI.

A gdk-pixbuf module for Ubuntu, Debian, Linux Mint and other `.deb` systems based on them.
It plugs into gdk-pixbuf, the standard image library of GTK desktops, so `.pdn` files can be opened,
saved and shown as thumbnails by every program that uses it, not just one:

| Where | Through | What works |
|---|---|---|
| **GTK**: Xviewer, Eye of GNOME, gThumb, Nemo, Nautilus, Thunar, Caja | **gdk-pixbuf** module | opening, **saving** (Ctrl+S), printing |
| **Wallpapers**: Cinnamon, GNOME, MATE, Xfce | gdk-pixbuf | "Set as Desktop Background", the list in "Backgrounds" |
| **Thumbnails** in file managers | `pdn.thumbnailer` | preview icons, like for PNG |
| **File properties** | gdk-pixbuf | image size and resolution (DPI) |
| **System** | `image/x-paintnet` file type | icon, "Open With", double-click opens the image viewer |
| **Command line** | `pdn2png`, `png2pdn` | conversion both ways |

All layers are merged, taking into account visibility, opacity and all 14 Paint.NET blend modes.
Like PNG and JPEG, the resolution (DPI) is preserved. A damaged file (truncated, broken layers,
not a Paint.NET file at all) gives a clear error message instead of a crash. Messages are translated with gettext
(English as the source language, plus Russian, German, Spanish, Arabic, Afrikaans, Swahili, Hindi and Japanese; the language follows the system language, with English as the fallback), see [`po/README.md`](po/README.md).

> **Rotating and flipping keep the layers.** Programs (Xviewer, Eye of GNOME) hand pdn-pixbuf a flat
> picture that no longer has layers. But pdn-pixbuf remembers recently opened multi-layer files:
> if the picture being saved is a rotation or flip of such a file (checked pixel by pixel), every
> layer is rotated and the file is written with all layers, names, visibility, opacity and blend
> modes.
>
> **Edits are saved on a separate layer.** If something was drawn, written or painted over in a
> program (the size did not change), all layers of the file stay as they were and the changed
> pixels are written as a new top layer "Edits"; a notification "changes saved on a new layer"
> appears. Saving again updates that same layer instead of adding another one. The only change
> that cannot be stored this way is one that makes the picture more transparent (erasing an
> opaque area): then the file is saved as a single layer and a warning "Paint.NET layers were
> merged" appears.
>
> **Drawing** opens .pdn through pdn-pixbuf but saves files with an extension it does not know as
> PNG, bypassing pdn-pixbuf. Drawing itself is not modified: pdn-pixbuf runs inside its process,
> remembers the multi-layer file that was opened and, **when Drawing exits**, rewrites the PNG it
> saved back into .pdn: the original layers plus the changes on an "Edits" layer. While Drawing is
> open the file contains PNG (it still opens wherever pdn-pixbuf is installed). Not covered: "Save
> as" under a new .pdn name (pdn-pixbuf does not know that path) and Drawing crashing.
> To disable: environment variable `PDN_NO_REPAIR=1`.

## Installation

### Linux Mint, Ubuntu, Debian (prebuilt package)

Download `pdn-pixbuf_1.2.0-1_amd64.deb` from the [Releases](https://github.com/Monoloshka/pdn-pixbuf/releases)
page and run (or double-click the file):

```sh
sudo apt install ~/Downloads/pdn-pixbuf_1.2.0-1_amd64.deb
```

Then **log out and log back in**: the desktop shell (wallpapers) and the file manager read the
list of image formats only at startup (Cinnamon: Ctrl+Alt+Esc; Xfce: `thunar -q`,
`xfdesktop --quit` and `xfdesktop &` again).

Removal: `sudo apt remove pdn-pixbuf`.

### Building the package yourself

For example, for Linux Mint 21 / Ubuntu 22.04 or another release:

```sh
sudo apt install build-essential debhelper gettext pkgconf libgdk-pixbuf-2.0-dev zlib1g-dev
make deb                         # build/deb/pdn-pixbuf_1.2.0-1_amd64.deb
```

The recipe is in `debian/`.

### Without a package

```sh
./install.sh            # builds and installs; ./uninstall.sh removes it
```

### Other distributions and desktops

The project targets `.deb` systems with gdk-pixbuf only. The code itself is plain C with
`make install`, so if you need it on another distribution, feel free to fork it and adapt it.

## Checking

```sh
xdg-mime query filetype file.pdn                  # image/x-paintnet
gdk-pixbuf-query-loaders | grep -i pdn            # the gdk-pixbuf module is registered
pdn2png file.pdn check.png                        # conversion
```

### If something does not work

* **No thumbnails.** File managers remember failed attempts:
  `rm -rf ~/.cache/thumbnails/fail && nemo -q`. Also check that previews are enabled in the settings.
* **The desktop background turns into a solid color, or .pdn is missing from the wallpaper list.**
  The shell was started before pdn-pixbuf was installed: log out and log back in (Cinnamon:
  Ctrl+Alt+Esc).
* **Double-click does not open the image viewer.** Check that
  `/usr/share/mime/packages/paintnet-assoc.xml` is installed (see below) and that
  `xdg-mime query filetype` prints `image/x-paintnet`.

## How it works

* **`src/pdn.c`**: the decoder in C99 + zlib (1200 lines).
  It parses the `PDN3` header, the .NET BinaryFormatter (MS-NRBF) object graph as plain data
  (no code is executed) and the compressed layers after it, then merges the layers with the
  Paint.NET formula. It has size limits and protection against damaged files.
* **`src/pdn_write.c`**: writes a single-layer document the way Paint.NET 5 does.
* **`src/io-pdn.c`**: gdk-pixbuf module (reading, writing, `x-dpi`/`y-dpi`, `compression` 0–9).
* **`src/pdn_keep.c`**: keeps the layers when a viewer saves a rotated or edited picture.
* **`src/pdn-thumbnailer.c`**: thumbnails, `pdn2png`, `png2pdn`. For small thumbnails it uses the
  preview that Paint.NET itself stores in the file, which is instant even for huge documents.
* **`data/paintnet.xml.in`**: the `image/x-paintnet` type (the same name that `file` from libmagic reports).
* **`data/paintnet-assoc.xml`**: declares `.pdn` a "subclass" of `image/png`. This is a standard
  shared-mime-info mechanism: thanks to it, double-click opens the viewer assigned to PNG. Programs open the file by its content, so it does not become a PNG.
  Not wanted? Build with `NO_ASSOC=1`.

## Security

`.pdn` files come from anywhere, and file managers build thumbnails for them automatically, so every
byte of a file is treated as untrusted:

* the .NET object graph is read as plain data; no types are loaded and no code is executed;
* sizes, layer counts, object counts and nesting depth are limited; every read is bounds-checked;
* a `.pdn` that holds another format is passed only to the PNG, JPEG, GIF, BMP or WebP loader;
* the parsers are tested with crafted files and fuzzed under AddressSanitizer and UBSan
  (`make check`, `make fuzz`);
* the package is built with the usual hardening (PIE, full RELRO, stack protector, FORTIFY);
  `make` adds the same flags for manual builds.

## Tests

```sh
make check PYTHON=python3        # Paint.NET references, gdk-pixbuf module, write/read under ASan
make check-c                     # the same without Python (run during package builds)
make fuzz FUZZ_ITERS=200000      # long fuzzing run of every parser under AddressSanitizer
```

Optional tests against a real environment: `tests/test_cinnamon.py` (Cinnamon wallpapers, the code
of cinnamon-settings and libcinnamon-desktop).

## What has been tested and what has not

Tested on Ubuntu 24.04 (the base of Linux Mint 22): gdk-pixbuf 2.42, libcinnamon-desktop 6.0,
installing and removing the package with apt, real user files in all paths
(deviation from the PNG exported by Paint.NET is at most 2 out of 255).

Tested live on Linux Mint 22.3 Xfce (the program windows, not just the libraries): installing the
`.deb` with apt; thumbnails in Thunar (tumbler); Thunar "Properties → Image" shows the
resolution; Xviewer opens .pdn, rotates and saves it with all layers; damaged files give a clear
error instead of a crash; desktop wallpaper from .pdn via Thunar and Xviewer; the "layers were
merged" notification in xfce4-notifyd. Drawing 1.0.2 (Drawing itself unmodified): open, draw,
save, close (Ctrl+Q and Alt+F4), two sessions in a row: the file is .pdn again, the 9 original
layers untouched, both edits on one "Edits" layer.

**Not tested live**: the Nemo window (its libraries were tested, not the program window). Reading files from
Paint.NET 5.x (tested were 3.5, 3.36 and 4.19; writing follows the Paint.NET 5.1 format, but
opening the result in Paint.NET itself has not been checked).

**Limitations**: layers are kept on rotating, flipping and same-size edits (edits go to a separate
layer); cropping, resizing or erasing to transparency saves one layer; if the merged picture is symmetric (e.g. a single colour), the rotation of hidden layers may be
guessed wrong; metadata other than resolution, and color profiles,
are not carried over; images up to 65535 pixels per side.

**Known issue (Linux Mint Cinnamon):** in the "Backgrounds" settings window, .pdn files are not
listed when you add a folder. Setting a .pdn as the desktop background still works fine, from the
file's menu in the file manager ("Set as Wallpaper") or from the image viewer.

## License

[zlib](LICENSE). In short:

* you may do anything with the code, including selling it and building it into your own programs;
* you must not claim that you wrote the original;
* a modified version (a fork) must be plainly marked as modified;
* the software is provided "as is"; the author is not liable for anything.

The test files in `tests/data` come from pypdn and are distributed under MIT (`tests/data/LICENSE-pypdn.txt`).
