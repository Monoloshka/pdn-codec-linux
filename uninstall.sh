#!/bin/sh
# Удаление кодека .pdn, установленного через install.sh.
# (Если ставили пакет, удаляйте пакетным менеджером: sudo apt remove pdn-codec и т. п.)
set -e
cd "$(dirname "$0")"

export TEXTDOMAIN=pdn-codec
export TEXTDOMAINDIR="$(pwd)/build/locale"
if command -v gettext.sh >/dev/null 2>&1; then . gettext.sh; else gettext() { printf '%s' "$1"; }; fi

SUDO=""; [ "$(id -u)" -ne 0 ] && SUDO="sudo"
if [ -f /usr/share/pdn-codec/installed-qt.txt ]; then
  while read -r f; do [ -n "$f" ] && $SUDO rm -f "$f"; done < /usr/share/pdn-codec/installed-qt.txt
  $SUDO rm -rf /usr/share/pdn-codec
fi
$SUDO make uninstall
$SUDO make uninstall-glycin
gettext 'Removed. Restart the file manager.'; echo
