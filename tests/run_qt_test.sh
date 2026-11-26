#!/bin/sh
# Собирает и запускает tests/qt_test.cpp для Qt6 и Qt5 (какие найдутся).
# Использование: tests/run_qt_test.sh файл.pdn эталон.png
set -e
cd "$(dirname "$0")/.."
PDN="${1:-tests/data/Untitled2.pdn}"; REF="${2:-tests/data/flattenNormalTest.png}"
for v in 6 5; do
  [ -f build/qt$v/qpdn.so ] || continue
  pkg-config --exists Qt${v}Gui || continue
  echo "=== Qt$v ==="
  tmp=$(mktemp -d); mkdir -p "$tmp/imageformats"; cp build/qt$v/qpdn.so "$tmp/imageformats/"
  g++ -std=c++17 -fPIC tests/qt_test.cpp -o "$tmp/qt_test" $(pkg-config --cflags --libs Qt${v}Gui)
  QT_PLUGIN_PATH="$tmp" QT_QPA_PLATFORM=offscreen "$tmp/qt_test" "$PDN" "$REF"
  rm -rf "$tmp"
done
