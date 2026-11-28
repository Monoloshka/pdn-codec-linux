# Пакеты pdn-codec для дистрибутивов

Кодек имеет смысл только как **системный** пакет: модуль gdk-pixbuf, плагин Qt, тип файла и
программа миниатюр должны лежать в общих каталогах системы, где их находят все программы
(Xviewer, Nemo, Cinnamon, Gwenview, Dolphin и т. д.). Поэтому сделаны пакеты для системных
пакетных менеджеров, а форматы для изолированных приложений не сделаны (см. ниже).

Все рецепты собирают одно и то же из архива исходников (`make dist`) и делят результат на части:

| Часть | Что внутри |
|---|---|
| `pdn-codec` | модуль gdk-pixbuf, миниатюры, тип `image/x-paintnet`, `pdn2png`/`png2pdn`, переводы, man |
| `…-qt6` | плагин `imageformats/qpdn.so` для Qt 6 (KDE Plasma 6) |
| `…-qt5` | плагин для Qt 5 (KDE Plasma 5, LXQt) |
| `glycin-loaders-pdn` | загрузчики glycin для GNOME «Изображения» (Loupe): deb, rpm, Arch |

## Состояние

| Формат | Дистрибутивы | Файл | Проверка |
|---|---|---|---|
| **.deb** | Debian, Ubuntu, **Linux Mint**, Pop!_OS, Zorin, elementary | `deb-single/` (один файл, `make deb`), `../debian/` (по частям) | **Оба собраны, установлены через apt, проверены и удалены.** Единый пакет проверен в Linux Mint 22.3 Xfce. |
| **.rpm** | Fedora, openSUSE, RHEL/Alma/Rocky, Mageia | `rpm/pdn-codec.spec` | **Собран** rpmbuild (на Ubuntu), rpmlint без ошибок. Не устанавливался на Fedora. |
| **.pkg.tar.zst** | Arch, Manjaro, EndeavourOS | `arch/PKGBUILD-single` (один файл, `make arch`), `arch/PKGBUILD` (по частям, для AUR) | **Оба собраны makepkg и установлены pacman на EndeavourOS**, обои Plasma 6 работают. Часть glycin не собиралась (не было Rust). |
| **.apk** | Alpine, postmarketOS | `alpine/APKBUILD` | Только проверка синтаксиса. |
| **ebuild** | Gentoo, Calculate | `gentoo/media-libs/pdn-codec/` | Только проверка синтаксиса. |
| **.xbps** | Void Linux | `void/srcpkgs/pdn-codec/template` | Только проверка синтаксиса. |
| **.txz** | Slackware, Salix | `slackware/` | Только проверка синтаксиса. |
| **.tazpkg** | SliTaz | `slitaz/receipt` | Только проверка синтаксиса. Только часть для GTK. |
| **Nix** | NixOS, Nix на любом Linux | `nix/` | Не проверено (Nix нет в среде сборки). |

«Только проверка синтаксиса» означает, что рецепт написан по документации дистрибутива, но на нём
не собирался. Ошибки возможны, особенно в именах пакетов-зависимостей.

## Как пакет встраивается в систему

После установки и удаления нужно обновить два общих кэша: список загрузчиков gdk-pixbuf
(`loaders.cache`) и базу типов файлов (`update-mime-database`). Как это происходит:

| Пакеты | Кто обновляет кэши |
|---|---|
| deb | dpkg-триггеры пакетов `libgdk-pixbuf-2.0-0` и `shared-mime-info` (проверено) |
| rpm (Fedora, RHEL) | файловые триггеры `gdk-pixbuf2` и `shared-mime-info` |
| rpm (openSUSE) | сценарии `%post`/`%postun` в spec |
| Arch | хуки pacman из `gdk-pixbuf2` и `shared-mime-info` |
| Alpine | триггеры пакетов `gdk-pixbuf` и `shared-mime-info` |
| Gentoo | `gnome2_gdk_pixbuf_update` и `xdg_pkg_postinst` в ebuild |
| Void | триггеры `gdk-pixbuf-loaders` и `mimedb` |
| Slackware, SliTaz | сценарий после установки (`doinst.sh`, `post_install`) |
| NixOS | сама система из `programs.gdk-pixbuf.modulePackages` |

Плагинам Qt кэш не нужен: Qt просматривает каталог `imageformats` при запуске программы.
Загрузчикам glycin тоже: glycin читает `conf.d/*.conf` при каждом запуске.

### Загрузчики glycin

Для них нужен Rust 1.93 или новее и сеть (зависимости из crates.io по `Cargo.lock`). В Ubuntu 24.04
и Linux Mint 22 подходит пакет `rustc-1.97` (`cargo-1.97`), его `make glycin` находит сам.
Отключить: `DEB_BUILD_PROFILES=pkg.pdn-codec.noglycin` (deb), `rpmbuild --without glycin` (rpm).
В рецептах для Alpine, Gentoo, Void, Slackware, SliTaz и Nix загрузчиков glycin нет: в Loupe
.pdn там не откроется, но всё остальное работает. Добавить вручную: `make glycin install-glycin`.

**Уже запущенные программы** (оболочка Cinnamon/GNOME, открытый файловый менеджер) читают список
форматов только при старте. После установки выйдите из сеанса и войдите снова.

### Nix и NixOS

В Nix программы не видят общих каталогов, поэтому кроме установки пакета нужно указать его
в настройках NixOS (пример в `nix/default.nix`):

```nix
environment.systemPackages = [ pdn-codec ];
programs.gdk-pixbuf.modulePackages = [ pdn-codec ];
```

## Почему нет Flatpak, Snap и AppImage

Эти форматы созданы для того, чтобы **изолировать** программу от системы. Кодек в них не
встраивается в систему, а ведь он нужен ровно для этого:

* **Flatpak**: каждое приложение видит только свою среду выполнения (runtime). Модуль, поставленный
  в систему, программы из Flatpak не видят, а у сред GNOME/KDE/Freedesktop нет точки расширения для
  загрузчиков gdk-pixbuf. Дать .pdn приложению из Flatpak может только его автор, встроив кодек
  в само приложение.
* **Snap**: то же самое: приложения работают в своей оболочке и используют библиотеки из своих
  снапов, системные модули им не видны.
* **AppImage**: переносимая папка с одной программой. Она не устанавливает файлы в систему и не
  умеет регистрировать модули, типы файлов и программы миниатюр.

Обходить эти ограничения (подмешивать модули в чужие среды, править системные каталоги из снапа)
не стоит: это хрупко и ломается при каждом обновлении.

## Если дистрибутива нет в списке

Подойдёт ручная установка из исходников (`../install.sh`) или новый рецепт по образцу любого
выше. Всё делает `make`: важные параметры — `PREFIX`, `DESTDIR`, `MODDIR` (каталог загрузчиков
gdk-pixbuf, по умолчанию берётся из pkg-config), `MANDIR`, `NO_NLS=1`, `NO_POSTINSTALL=1`.
Плагины Qt: `cmake -S qt -B build/qt6 -DQT_MAJOR=6 -DPDN_QT_PLUGIN_DIR=…`.
