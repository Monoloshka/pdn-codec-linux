{ lib
, stdenv
, pkg-config
, gettext
, cmake
, gdk-pixbuf
, glib
, zlib
, qt6
, libsForQt5
, withQt6 ? true
, withQt5 ? false
}:

stdenv.mkDerivation {
  pname = "pdn-codec";
  version = "1.1.0";

  src = lib.cleanSource ../..;

  nativeBuildInputs = [ pkg-config gettext cmake gdk-pixbuf ];
  buildInputs = [ gdk-pixbuf glib zlib ]
    ++ lib.optional withQt6 qt6.qtbase
    ++ lib.optional withQt5 libsForQt5.qtbase;

  dontUseCmakeConfigure = true;   # основная часть собирается make, cmake нужен только для Qt
  dontWrapQtApps = true;          # плагины, а не программы

  makeFlags = [
    "PREFIX=${placeholder "out"}"
    "MODDIR=${placeholder "out"}/${gdk-pixbuf.moduleDir}"
    "NO_POSTINSTALL=1"            # кэш и базу MIME собирает NixOS, а не пакет
  ];

  postBuild = lib.optionalString withQt6 ''
    cmake -S qt -B build/qt6 -DQT_MAJOR=6 -DCMAKE_BUILD_TYPE=Release \
      -DPDN_QT_PLUGIN_DIR=$out/${qt6.qtbase.qtPluginPrefix} -DPDN_LOCALEDIR=$out/share/locale
    cmake --build build/qt6
  '' + lib.optionalString withQt5 ''
    cmake -S qt -B build/qt5 -DQT_MAJOR=5 -DCMAKE_BUILD_TYPE=Release \
      -DPDN_QT_PLUGIN_DIR=$out/${libsForQt5.qtbase.qtPluginPrefix} -DPDN_LOCALEDIR=$out/share/locale
    cmake --build build/qt5
  '';

  doCheck = true;
  checkTarget = "check-c";

  postInstall = lib.optionalString withQt6 ''
    cmake --install build/qt6
  '' + lib.optionalString withQt5 ''
    cmake --install build/qt5
  '' + ''
    # Собственный loaders.cache, как у других загрузчиков в nixpkgs (webp-pixbuf-loader и т. п.):
    # NixOS объединяет их из programs.gdk-pixbuf.modulePackages.
    GDK_PIXBUF_MODULE_FILE=$out/lib/gdk-pixbuf-2.0/2.10.0/loaders.cache \
    GDK_PIXBUF_MODULEDIR=$out/${gdk-pixbuf.moduleDir} \
      gdk-pixbuf-query-loaders --update-cache
  '';

  meta = {
    description = "Paint.NET image (.pdn) support for GTK, Qt, thumbnails and the desktop";
    license = lib.licenses.zlib;
    platforms = lib.platforms.linux;
    mainProgram = "pdn2png";
  };
}
