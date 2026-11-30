#!/bin/sh
# SPDX-License-Identifier: Zlib
# Removes pdn-pixbuf installed with install.sh.
# (If you installed the package, remove it with the package manager: sudo apt remove pdn-pixbuf)
set -e
cd "$(dirname "$0")"

export TEXTDOMAIN=pdn-pixbuf
export TEXTDOMAINDIR="$(pwd)/build/locale"
if command -v gettext.sh >/dev/null 2>&1; then . gettext.sh; else gettext() { printf '%s' "$1"; }; fi

SUDO=""; [ "$(id -u)" -ne 0 ] && SUDO="sudo"
$SUDO make uninstall

gettext 'Removed. Restart the file manager.'; echo
