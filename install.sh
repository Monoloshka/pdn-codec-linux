#!/bin/sh
# Установка кодека .pdn (Paint.NET) для Linux.
#
#   ./install.sh                установить всё, что получится собрать
#   ./install.sh --no-qt        только GTK/gdk-pixbuf + миниатюры
#   ./install.sh --kde          добавить миниатюры для Dolphin (KDE определяется автоматически)
#   ./install.sh --no-kde       не добавлять KDE-файл, даже если запущен KDE
#
# Скрипт соберёт всё от вашего имени, а для копирования в /usr попросит sudo.
set -e
cd "$(dirname "$0")"

WITH_QT=1; KDE_MODE=auto
for a in "$@"; do
  case "$a" in
    --no-qt) WITH_QT=0 ;;
    --kde) KDE_MODE=yes ;;
    --no-kde) KDE_MODE=no ;;
    -h|--help) sed -n '2,10p' "$0"; exit 0 ;;
    *) echo "Неизвестный параметр: $a"; exit 2 ;;
  esac
done

say()  { printf '\033[1m%s\033[0m\n' "$*"; }
warn() { printf '\033[33m%s\033[0m\n' "$*"; }

# ---- подсказка по установке зависимостей для разных дистрибутивов ----
hint() {
  [ -r /etc/os-release ] && . /etc/os-release
  case "${ID_LIKE:-$ID}$ID" in
    *debian*|*ubuntu*|*mint*) echo "  sudo apt install build-essential pkg-config libgdk-pixbuf-2.0-dev zlib1g-dev" ;;
    *fedora*|*rhel*)          echo "  sudo dnf install gcc make pkgconf-pkg-config gdk-pixbuf2-devel zlib-devel" ;;
    *arch*)                   echo "  sudo pacman -S base-devel pkgconf gdk-pixbuf2 zlib" ;;
    *suse*)                   echo "  sudo zypper install gcc make pkg-config gdk-pixbuf-devel zlib-devel" ;;
    *)                        echo "  установите: компилятор C, make, pkg-config, заголовки gdk-pixbuf-2.0 и zlib" ;;
  esac
}

missing=0
for t in cc make pkg-config; do
  command -v $t >/dev/null 2>&1 || { warn "Не найдено: $t"; missing=1; }
done
pkg-config --exists gdk-pixbuf-2.0 2>/dev/null || { warn "Не найдены заголовки gdk-pixbuf-2.0"; missing=1; }
echo '#include <zlib.h>' | cc -E - >/dev/null 2>&1 || { warn "Не найдены заголовки zlib"; missing=1; }
if [ $missing = 1 ]; then echo "Поставьте зависимости и запустите снова:"; hint; exit 1; fi

SUDO=""; [ "$(id -u)" -ne 0 ] && SUDO="sudo"

# ---- KDE? ----
KDE=""
case "$KDE_MODE" in
  yes) KDE=1 ;;
  auto) case "$XDG_CURRENT_DESKTOP:$DESKTOP_SESSION" in *KDE*|*plasma*|*Plasma*) KDE=1 ;; esac ;;
esac

say "1/3  Сборка (gdk-pixbuf + миниатюры)"
make

# ---- Qt ----
QT_BUILT=""
if [ "$WITH_QT" = 1 ]; then
  say "2/3  Сборка плагинов Qt"
  if command -v cmake >/dev/null 2>&1; then
    for v in 6 5; do
      if pkg-config --exists Qt${v}Gui 2>/dev/null || [ -d "/usr/lib/$(uname -m)-linux-gnu/cmake/Qt${v}Gui" ] || [ -d "/usr/lib64/cmake/Qt${v}Gui" ]; then
        if cmake -S qt -B build/qt$v -DQT_MAJOR=$v -DCMAKE_BUILD_TYPE=Release >build/qt$v.log 2>&1 \
           && cmake --build build/qt$v >>build/qt$v.log 2>&1; then
          echo "  Qt$v: собран"; QT_BUILT="$QT_BUILT $v"
        else
          warn "  Qt$v: сборка не удалась, см. build/qt$v.log"
        fi
      else
        echo "  Qt$v: не найдены заголовки разработки, пропускаю"
      fi
    done
  else
    warn "  cmake не найден, плагины Qt пропущены (sudo apt install cmake qt6-base-dev)"
  fi
  [ -z "$QT_BUILT" ] && warn "  Плагины Qt не собраны: GTK-часть всё равно будет установлена."
else
  echo "2/3  Qt пропущен (--no-qt)"
fi

say "3/3  Установка (нужны права администратора)"
$SUDO make install ${KDE:+KDE=1}

mkdir -p build
: > build/installed-qt.txt
for v in $QT_BUILT; do
  $SUDO cmake --install build/qt$v >build/qt$v.install.log 2>&1 && \
    sed -n 's/^-- Installing: //p' build/qt$v.install.log >> build/installed-qt.txt
done
if [ -s build/installed-qt.txt ]; then
  $SUDO mkdir -p /usr/share/pdn-codec
  $SUDO cp build/installed-qt.txt /usr/share/pdn-codec/installed-qt.txt
  echo "  плагины Qt:"; sed 's/^/    /' build/installed-qt.txt
fi

# Файловые менеджеры запоминают «не удалось сделать миниатюру» - сбросим этот кэш.
for h in "$HOME" $( [ -n "$SUDO_USER" ] && getent passwd "$SUDO_USER" | cut -d: -f6 ); do
  [ -n "$h" ] && rm -rf "$h/.cache/thumbnails/fail" 2>/dev/null || true
done

say "Готово."
cat <<'MSG'

Что дальше:
  * перезапустите файловый менеджер:  nemo -q   |  nautilus -q  |  thunar -q  |  pcmanfm-qt (перезайти)
    (Dolphin: просто закройте и откройте; Xviewer и другие просмотрщики - перезапустить)
  * проверка:   xdg-mime query filetype файл.pdn        # должно быть image/x-paintnet
                pdn2png файл.pdn проверка.png            # конвертация в PNG
                gdk-pixbuf-query-loaders | grep -i pdn   # модуль зарегистрирован
MSG
[ -n "$KDE" ] && echo "  * KDE: миниатюры в Dolphin появятся после перезапуска Dolphin (при необходимости: kquitapp6 dolphin / kbuildsycoca6)"
exit 0
