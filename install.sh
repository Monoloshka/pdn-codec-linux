#!/bin/sh
# SPDX-License-Identifier: Zlib
# Installs pdn-pixbuf (Paint.NET .pdn support for gdk-pixbuf) from source.
#
# Installing the .deb package is more convenient (see README.md):
# a package is removed and updated cleanly. This script is for manual installation.
#
#   ./install.sh               build and install
#   ./install.sh --no-assoc    do not declare .pdn a "child" of image/png (see data/paintnet-assoc.xml)
#
# Messages are translated with gettext (domain pdn-pixbuf), see po/README.md.
set -e
cd "$(dirname "$0")"

# ---- message translation ----
export TEXTDOMAIN=pdn-pixbuf
export TEXTDOMAINDIR="$(pwd)/build/locale"
if command -v gettext.sh >/dev/null 2>&1 && command -v msgfmt >/dev/null 2>&1; then
  make -s mo >/dev/null 2>&1 || true          # translations are needed for the very first messages
  . gettext.sh
else
  gettext() { printf '%s' "$1"; }
  eval_gettext() { eval "printf '%s' \"$1\""; }
fi

say()  { printf '\033[1m%s\033[0m\n' "$*"; }
warn() { printf '\033[33m%s\033[0m\n' "$*"; }

ASSOC=1
for a in "$@"; do
  case "$a" in
    --no-assoc) ASSOC=0 ;;
    -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
    *) arg="$a"; warn "$(eval_gettext 'Unknown option: $arg')"; exit 2 ;;
  esac
done

# ---- dependency installation hint ----
hint() {
  [ -r /etc/os-release ] && . /etc/os-release
  case "${ID_LIKE:-} ${ID:-}" in
    *debian*|*ubuntu*|*mint*) echo "  sudo apt install build-essential pkg-config gettext libgdk-pixbuf-2.0-dev zlib1g-dev" ;;
    *)                        gettext "  install: a C compiler, make, pkg-config, gettext, gdk-pixbuf-2.0 and zlib headers"; echo ;;
  esac
}

missing=0
for t in cc make pkg-config msgfmt; do
  command -v $t >/dev/null 2>&1 || { warn "$(eval_gettext 'Not found: $t')"; missing=1; }
done
pkg-config --exists gdk-pixbuf-2.0 2>/dev/null || { warn "$(gettext 'gdk-pixbuf-2.0 development files not found')"; missing=1; }
echo '#include <zlib.h>' | cc -E - >/dev/null 2>&1 || { warn "$(gettext 'zlib development files not found')"; missing=1; }
if [ $missing = 1 ]; then gettext 'Install the dependencies and run again:'; echo; hint; exit 1; fi

SUDO=""; [ "$(id -u)" -ne 0 ] && SUDO="sudo"

say "$(gettext '1/2  Building (gdk-pixbuf loader and thumbnails)')"
make

say "$(gettext '2/2  Installing (administrator rights are required)')"
if [ "$ASSOC" = 0 ]; then $SUDO make install NO_ASSOC=1; else $SUDO make install; fi

# File managers remember failed thumbnails - reset that cache.
rm -rf "$HOME/.cache/thumbnails/fail" 2>/dev/null || true

say "$(gettext 'Done.')"
echo
gettext 'Restart the file manager (nemo -q, nautilus -q or thunar -q) and any open image viewers.'; echo
case "${XDG_CURRENT_DESKTOP:-}" in
  *Cinnamon*|*X-Cinnamon*|*GNOME*|*MATE*|*XFCE*)
    gettext 'Wallpaper: the desktop reads the list of image formats only at login, so log out and log in again (in Cinnamon you can also press Ctrl+Alt+Esc).'; echo ;;
esac
gettext 'Check:  xdg-mime query filetype FILE.pdn   (should print image/x-paintnet)'; echo
