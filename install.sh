#!/bin/sh
# Установка кодека .pdn (Paint.NET) из исходников.
#
# Удобнее ставить готовый пакет своего дистрибутива (см. packaging/ и README.md):
# пакет корректно удаляется и обновляется. Этот скрипт - для ручной установки.
#
#   ./install.sh               собрать и установить всё, что получится
#   ./install.sh --no-qt       только GTK/gdk-pixbuf + миниатюры
#   ./install.sh --no-assoc    не объявлять .pdn "потомком" image/png (см. data/paintnet-assoc.xml)
#   ./install.sh --no-glycin   не собирать загрузчики glycin (GNOME Loupe), даже если есть Rust
#
# Сообщения переводятся через gettext (домен pdn-codec), см. po/README.md.
set -e
cd "$(dirname "$0")"

# ---- перевод сообщений ----
export TEXTDOMAIN=pdn-codec
export TEXTDOMAINDIR="$(pwd)/build/locale"
if command -v gettext.sh >/dev/null 2>&1 && command -v msgfmt >/dev/null 2>&1; then
  make -s mo >/dev/null 2>&1 || true          # переводы нужны уже для первых сообщений
  . gettext.sh
else
  gettext() { printf '%s' "$1"; }
  eval_gettext() { eval "printf '%s' \"$1\""; }
fi

say()  { printf '\033[1m%s\033[0m\n' "$*"; }
warn() { printf '\033[33m%s\033[0m\n' "$*"; }

WITH_QT=1; ASSOC=1; WITH_GLYCIN=1
for a in "$@"; do
  case "$a" in
    --no-qt) WITH_QT=0 ;;
    --no-assoc) ASSOC=0 ;;
    --no-glycin) WITH_GLYCIN=0 ;;
    -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
    *) arg="$a"; warn "$(eval_gettext 'Unknown option: $arg')"; exit 2 ;;
  esac
done

# ---- подсказка по установке зависимостей для разных дистрибутивов ----
hint() {
  [ -r /etc/os-release ] && . /etc/os-release
  case "${ID_LIKE:-} ${ID:-}" in
    *debian*|*ubuntu*|*mint*) echo "  sudo apt install build-essential pkg-config gettext libgdk-pixbuf-2.0-dev zlib1g-dev cmake qt6-base-dev" ;;
    *fedora*|*rhel*)          echo "  sudo dnf install gcc make pkgconf-pkg-config gettext gdk-pixbuf2-devel zlib-devel cmake qt6-qtbase-devel" ;;
    *arch*)                   echo "  sudo pacman -S --needed base-devel pkgconf gettext gdk-pixbuf2 zlib cmake qt6-base" ;;
    *suse*)                   echo "  sudo zypper install gcc make pkg-config gettext-tools gdk-pixbuf-devel zlib-devel cmake qt6-base-devel" ;;
    *alpine*)                 echo "  sudo apk add build-base pkgconf gettext-dev gdk-pixbuf-dev zlib-dev cmake qt6-qtbase-dev" ;;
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

say "$(gettext '1/3  Building (gdk-pixbuf loader and thumbnails)')"
make

QT_BUILT=""
if [ "$WITH_QT" = 1 ]; then
  say "$(gettext '2/3  Building Qt plugins')"
  if command -v cmake >/dev/null 2>&1; then
    for v in 6 5; do
      if pkg-config --exists Qt${v}Gui 2>/dev/null; then
        if cmake -S qt -B build/qt$v -DQT_MAJOR=$v -DCMAKE_BUILD_TYPE=Release >build/qt$v.log 2>&1 \
           && cmake --build build/qt$v >>build/qt$v.log 2>&1; then
          echo "  Qt$v: OK"; QT_BUILT="$QT_BUILT $v"
        else
          log="build/qt$v.log"; warn "  Qt$v: $(eval_gettext 'build failed, see $log')"
        fi
      else
        echo "  Qt$v: $(gettext 'development files not found, skipped')"
      fi
    done
  else
    warn "  $(gettext 'cmake not found, Qt plugins skipped')"
  fi
  [ -z "$QT_BUILT" ] && warn "  $(gettext 'No Qt plugin was built; the GTK part will still be installed.')"
else
  echo "$(gettext '2/3  Qt skipped (--no-qt)')"
fi

GLYCIN_BUILT=""
if [ "$WITH_GLYCIN" = 1 ]; then
  # Rust >= 1.93: системный cargo или версионный пакет rustc-1.9x (Ubuntu 24.04 / Mint 22)
  rust_ok=""
  for d in /usr/lib/rust-1.9[3-9]/bin; do [ -x "$d/cargo" ] && rust_ok=1; done
  if [ -z "$rust_ok" ] && command -v cargo >/dev/null 2>&1; then
    v=$(cargo --version 2>/dev/null | sed -n 's/^cargo 1\.\([0-9]*\).*/\1/p')
    [ -n "$v" ] && [ "$v" -ge 93 ] && rust_ok=1
  fi
  if [ -n "$rust_ok" ] && pkg-config --exists libseccomp 2>/dev/null; then
    say "$(gettext 'Building glycin loaders (GNOME Image Viewer)')"
    if make glycin >build/glycin.log 2>&1; then GLYCIN_BUILT=1; echo "  glycin: OK"
    else log="build/glycin.log"; warn "  glycin: $(eval_gettext 'build failed, see $log')"; fi
  else
    echo "  glycin: $(gettext 'skipped (needs Rust 1.93 or newer and libseccomp: sudo apt install rustc-1.97 cargo-1.97 libseccomp-dev)')"
  fi
fi

say "$(gettext '3/3  Installing (administrator rights are required)')"
if [ "$ASSOC" = 0 ]; then $SUDO make install NO_ASSOC=1; else $SUDO make install; fi
[ -n "$GLYCIN_BUILT" ] && $SUDO make install-glycin

: > build/installed-qt.txt
for v in $QT_BUILT; do
  $SUDO cmake --install build/qt$v >build/qt$v.install.log 2>&1 && \
    sed -n 's/^-- Installing: //p; s/^-- Up-to-date: //p' build/qt$v.install.log >> build/installed-qt.txt
done
if [ -s build/installed-qt.txt ]; then
  $SUDO mkdir -p /usr/share/pdn-codec
  $SUDO cp build/installed-qt.txt /usr/share/pdn-codec/installed-qt.txt
fi

# Файловые менеджеры запоминают неудачные миниатюры - сбрасываем этот кэш.
rm -rf "$HOME/.cache/thumbnails/fail" 2>/dev/null || true

say "$(gettext 'Done.')"
echo
gettext 'Restart the file manager (nemo -q, nautilus -q or thunar -q) and any open image viewers.'; echo
case "${XDG_CURRENT_DESKTOP:-}" in
  *Cinnamon*|*X-Cinnamon*|*GNOME*|*MATE*|*XFCE*|*KDE*|*LXQt*)
    gettext 'Wallpaper: the desktop reads the list of image formats only at login, so log out and log in again (in Cinnamon you can also press Ctrl+Alt+Esc).'; echo ;;
esac
gettext 'Check:  xdg-mime query filetype FILE.pdn   (should print image/x-paintnet)'; echo
