# pdn-codec: Paint.NET (.pdn) files on Linux, just like PNG and JPG

**English** | [Русский](README-ru.md)

Created with the help of the Claude AI.

The codec plugs into the standard Linux mechanisms that programs use to handle images.
That is why `.pdn` files can be opened, saved and shown as thumbnails by every program, not just one:

| Where | Through | What works |
|---|---|---|
| **GTK**: Xviewer, Eye of GNOME, gThumb, Nemo, Nautilus, Thunar, Caja | **gdk-pixbuf** module | opening, **saving** (Ctrl+S), printing |
| **Wallpapers**: Cinnamon, GNOME, MATE, Xfce | gdk-pixbuf | "Set as Desktop Background", the list in "Backgrounds" |
| **Thumbnails** in file managers | `pdn.thumbnailer` | preview icons, like for PNG |
| **Qt 5 and Qt 6**: Gwenview, Dolphin, KDE Plasma, LXQt, qimgv | **QImageIOPlugin** plugin | opening, saving, KDE wallpapers |
| **GNOME Image Viewer (Loupe)** and other glycin-based programs | **glycin** loaders | opening |
| **System** | `image/x-paintnet` file type | icon, "Open With", double-click opens the image viewer |
| **Command line** | `pdn2png`, `png2pdn` | conversion both ways |

All layers are merged, taking into account visibility, opacity and all 14 Paint.NET blend modes.
Like PNG and JPEG, the resolution (DPI) is preserved. Messages are translated with gettext
(English as the source language, plus Russian, German, Spanish, Arabic, Afrikaans, Swahili, Hindi and Japanese; the language follows the system language, with English as the fallback), see [`po/README.md`](po/README.md).

> **Rotating and flipping keep the layers.** Programs (Xviewer, Gwenview) hand the codec a flat
> picture that no longer has layers. But the codec remembers recently opened multi-layer files:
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
> **Drawing** opens .pdn through the codec but saves files with an extension it does not know as
> PNG, bypassing the codec. Drawing itself is not modified: the codec runs inside its process,
> remembers the multi-layer file that was opened and, **when Drawing exits**, rewrites the PNG it
> saved back into .pdn: the original layers plus the changes on an "Edits" layer. While Drawing is
> open the file contains PNG (it still opens wherever the codec is installed). Not covered: "Save
> as" under a new .pdn name (the codec does not know that path) and Drawing crashing.
> To disable: environment variable `PDN_NO_REPAIR=1`.

## Installation

### Linux Mint 22, Ubuntu 24.04 (prebuilt package, one file)

Download `pdn-codec_1.1.0_amd64.deb` and run (or double-click the file):

```sh
sudo apt install ~/Downloads/pdn-codec_1.1.0_amd64.deb
```

Everything is in this one package: GTK (Xviewer, Thunar, Nemo, wallpapers), thumbnails, the file
type, `pdn2png`/`png2pdn`, the Qt 6 and Qt 5 plugins (used when Qt is installed; Qt is not pulled
in as a dependency) and the glycin loaders.
Then **log out and log back in**: the desktop shell (wallpapers) and the file manager read the
list of image formats only at startup (Cinnamon: Ctrl+Alt+Esc; Xfce: `thunar -q`,
`xfdesktop --quit` and `xfdesktop &` again).

Removal: `sudo apt remove pdn-codec`.

Build such a file yourself: `make deb` (output in `build/deb/`, needs the packages listed below).
Split packages for Debian itself are in `debian/`.

### Arch Linux, Manjaro, EndeavourOS, CachyOS (prebuilt package, one file)

Download `pdn-codec-1.1.0-1-x86_64.pkg.tar.zst` from the [Releases](https://github.com/Monoloshka/pdn-codec-linux/releases) page and run:

```sh
sudo pacman -U ~/Downloads/pdn-codec-1.1.0-1-x86_64.pkg.tar.zst
```

On Manjaro you can simply double-click the file: the Pamac installer opens.
Then **log out and log back in** (KDE Plasma: `systemctl --user restart plasma-plasmashell`).

Removal: `sudo pacman -R pdn-codec`.

Build such a file yourself: `make arch` (output in `build/arch/`). The recipe for split packages
(for the AUR): `packaging/arch/PKGBUILD`.

### Other distributions

Package recipes are in [`packaging/`](packaging/README.md): Debian/Ubuntu (`debian/`),
Fedora/openSUSE (RPM), Arch, Alpine, Gentoo, Void, Slackware, SliTaz, Nix. That page also says
which ones have been tested and why there is no Flatpak, Snap or AppImage.

Building the .deb yourself (for example, for Linux Mint 21 / Ubuntu 22.04):

```sh
sudo apt install build-essential debhelper cmake gettext pkgconf libgdk-pixbuf-2.0-dev \
                 zlib1g-dev qt6-base-dev qtbase5-dev
make deb                         # one package with everything: build/deb/pdn-codec_1.1.0_amd64.deb
```

The glycin loaders need Rust 1.93 or newer (`sudo apt install rustc-1.97 cargo-1.97 libseccomp-dev`)
and internet access for dependencies; then build without `DEB_BUILD_PROFILES`.

### Without a package

```sh
./install.sh            # builds and installs the GTK part and the Qt plugins (if headers are present)
make glycin && sudo make install-glycin    # optional: glycin loaders
```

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
  The shell was started before the codec was installed: log out and log back in (Cinnamon:
  Ctrl+Alt+Esc, KDE Plasma: `systemctl --user restart plasma-plasmashell`).
* **Double-click does not open the image viewer.** Check that
  `/usr/share/mime/packages/paintnet-assoc.xml` is installed (see below) and that
  `xdg-mime query filetype` prints `image/x-paintnet`.

## How it works

* **`src/pdn.c`**: the decoder in C99 + zlib (1200 lines), shared by all parts.
  It parses the `PDN3` header, the .NET BinaryFormatter (MS-NRBF) object graph as plain data
  (no code is executed) and the compressed layers after it, then merges the layers with the
  Paint.NET formula. It has size limits and protection against damaged files.
* **`src/pdn_write.c`**: writes a single-layer document the way Paint.NET 5 does.
* **`src/io-pdn.c`**: gdk-pixbuf module (reading, writing, `x-dpi`/`y-dpi`, `compression` 0–9).
* **`qt/`**: Qt 5/6 plugin (reading, writing, `dotsPerMeter`, `setCompression`).
* **`glycin/`**: glycin loaders in Rust for protocols "1+" and "2+" ([details](glycin/README.md)).
* **`src/pdn-thumbnailer.c`**: thumbnails, `pdn2png`, `png2pdn`. For small thumbnails it uses the
  preview that Paint.NET itself stores in the file, which is instant even for huge documents.
* **`data/paintnet.xml.in`**: the `image/x-paintnet` type (the same name that `file` from libmagic reports).
* **`data/paintnet-assoc.xml`**: declares `.pdn` a "subclass" of `image/png`. This is a standard
  shared-mime-info mechanism: thanks to it, double-click opens the viewer assigned to PNG and
  Dolphin builds thumbnails. Programs open the file by its content, so it does not become a PNG.
  Not wanted? Build with `NO_ASSOC=1`.

## Tests

```sh
make check PYTHON=python3        # Paint.NET references, gdk-pixbuf module, write/read under ASan
make check-c                     # the same without Python (run during package builds)
tests/run_qt_test.sh file.pdn same_picture.png    # Qt 5 and Qt 6
```

Optional tests against a real environment: `tests/test_cinnamon.py` (Cinnamon wallpapers, the code
of cinnamon-settings and libcinnamon-desktop) and `glycin/check*` (glycin as used by Loupe).

## What has been tested and what has not

Tested on Ubuntu 24.04 (the base of Linux Mint 22): gdk-pixbuf 2.42, Qt 5.15 and 6.4,
libcinnamon-desktop 6.0, glycin 1.0.1 and glycin 4.0.5 (in a bubblewrap + seccomp sandbox),
installing and removing the packages with apt, real user files in all paths
(deviation from the PNG exported by Paint.NET is at most 2 out of 255).

Tested on EndeavourOS (Arch): gdk-pixbuf 2.44 (glycin-based build), Qt 5.15 and 6.11,
KDE Plasma 6.7, GCC 16; building with `makepkg`, installing with pacman, Plasma wallpapers.

Tested live on Linux Mint 22.3 Xfce (the program windows, not just the libraries): installing the
single `.deb` with apt; thumbnails in Thunar (tumbler); Thunar "Properties → Image" shows the
resolution; Xviewer opens .pdn, rotates and saves it with all layers; damaged files give a clear
error instead of a crash; desktop wallpaper from .pdn via Thunar and Xviewer; the "layers were
merged" notification in xfce4-notifyd. Drawing 1.0.2 (Drawing itself unmodified): open, draw,
save, close (Ctrl+Q and Alt+F4), two sessions in a row: the file is .pdn again, the 9 original
layers untouched, both edits on one "Edits" layer.

**Not tested live**: the Nemo, Loupe, Gwenview and Dolphin windows (their libraries and their own
code were tested, not the program windows). Reading files from
Paint.NET 5.x (tested were 3.5, 3.36 and 4.19; writing follows the Paint.NET 5.1 format, but
opening the result in Paint.NET itself has not been checked). Packages other than .deb, .rpm and
Arch: see `packaging/README.md`.

**Limitations**: layers are kept on rotating, flipping and same-size edits (edits go to a separate
layer); cropping, resizing or erasing to transparency saves one layer; if the merged picture is symmetric (e.g. a single colour), the rotation of hidden layers may be
guessed wrong; metadata other than resolution, and color profiles,
are not carried over; images up to 65535 pixels per side.

## License

[zlib](LICENSE). In short:

* you may do anything with the code, including selling it and building it into your own programs;
* you must not claim that you wrote the original;
* a modified version (a fork) must be plainly marked as modified;
* the software is provided "as is"; the author is not liable for anything.

The test files in `tests/data` come from pypdn and are distributed under MIT (`tests/data/LICENSE-pypdn.txt`).
