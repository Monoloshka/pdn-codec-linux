#!/bin/sh
# Удаление кодека .pdn.
set -e
cd "$(dirname "$0")"
SUDO=""; [ "$(id -u)" -ne 0 ] && SUDO="sudo"
if [ -f /usr/share/pdn-codec/installed-qt.txt ]; then
  while read -r f; do [ -n "$f" ] && $SUDO rm -f "$f"; done < /usr/share/pdn-codec/installed-qt.txt
  $SUDO rm -rf /usr/share/pdn-codec
fi
$SUDO make uninstall
echo "Удалено. Перезапустите файловый менеджер."
