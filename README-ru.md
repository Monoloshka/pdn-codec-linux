# pdn-codec: файлы Paint.NET (.pdn) в Linux наравне с PNG и JPG

[English](README.md) | **Русский**

Создано с помощью нейросети Claude.

Кодек встраивается в системные механизмы Linux, через которые программы работают с картинками.
Поэтому `.pdn` открывают, сохраняют и показывают миниатюрами все программы, а не одна:

| Где | Через что | Что работает |
|---|---|---|
| **GTK**: Xviewer, Eye of GNOME, gThumb, Nemo, Nautilus, Thunar, Caja | модуль **gdk-pixbuf** | открытие, **сохранение** (Ctrl+S), печать |
| **Обои**: Cinnamon, GNOME, MATE, Xfce | gdk-pixbuf | «Установить как фон», список в «Фоны рабочего стола» |
| **Миниатюры** в файловых менеджерах | `pdn.thumbnailer` | значки-превью, как у PNG |
| **Qt 5 и Qt 6**: Gwenview, Dolphin, KDE Plasma, LXQt, qimgv | плагин **QImageIOPlugin** | открытие, сохранение, обои KDE |
| **GNOME «Изображения» (Loupe)** и другие программы на glycin | загрузчики **glycin** | открытие |
| **Система** | тип `image/x-paintnet` | значок, «Открыть с помощью», двойной клик открывает просмотрщик |
| **Командная строка** | `pdn2png`, `png2pdn` | конвертация в обе стороны |

Все слои сводятся с учётом видимости, непрозрачности и всех 14 режимов наложения Paint.NET.
Как у PNG и JPEG, передаётся разрешение (DPI). Сообщения переведены через gettext (сейчас есть
русский), см. [`po/README.md`](po/README.md).

> **Сохранение всегда даёт один слой.** Программы (Xviewer, Gwenview) передают кодеку плоскую
> картинку, слоёв в ней уже нет. Если открыть многослойный файл в Xviewer и нажать Ctrl+S,
> слои исходника пропадут, как и при сохранении .pdn в PNG. Если слои нужны, работайте с копией.

## Установка

### Linux Mint 22, Ubuntu 24.04 (готовые пакеты)

```sh
sudo apt install ./pdn-codec_1.1.0_amd64.deb ./qt6-image-formats-plugin-pdn_1.1.0_amd64.deb \
                 ./glycin-loaders-pdn_1.1.0_amd64.deb
```

Пакет Qt 5 (`qt5-image-formats-plugin-pdn`) нужен только для программ на Qt 5.
Затем **выйдите из сеанса и войдите снова**: оболочка рабочего стола (обои) и файловый менеджер
читают список форматов только при запуске. В Cinnamon можно просто нажать Ctrl+Alt+Esc.

Удаление: `sudo apt remove pdn-codec qt6-image-formats-plugin-pdn glycin-loaders-pdn`.

### Arch Linux, Manjaro, EndeavourOS, CachyOS (готовый пакет, один файл)

Скачайте `pdn-codec-1.1.0-1-x86_64.pkg.tar.zst` со страницы [Releases](https://github.com/Monoloshka/pdn-codec-linux/releases) и выполните:

```sh
sudo pacman -U ~/Загрузки/pdn-codec-1.1.0-1-x86_64.pkg.tar.zst
```

В Manjaro можно просто дважды щёлкнуть по файлу: откроется установщик Pamac.
Затем **выйдите из сеанса и войдите снова** (KDE Plasma: `systemctl --user restart plasma-plasmashell`).

Удаление: `sudo pacman -R pdn-codec`.

Собрать такой файл самому: `make arch` (результат в `build/arch/`). Рецепт пакетов по частям
(для AUR): `packaging/arch/PKGBUILD`.

### Другие дистрибутивы

Рецепты пакетов лежат в [`packaging/`](packaging/README.md): Debian/Ubuntu (`debian/`),
Fedora/openSUSE (RPM), Arch, Alpine, Gentoo, Void, Slackware, SliTaz, Nix. Там же сказано,
какие проверены, и почему нет Flatpak, Snap и AppImage.

Собрать .deb самому (например, для Linux Mint 21 / Ubuntu 22.04):

```sh
sudo apt install build-essential debhelper cmake gettext pkgconf libgdk-pixbuf-2.0-dev \
                 zlib1g-dev qt6-base-dev qtbase5-dev
make dist && tar xzf build/pdn-codec-1.1.0.tar.gz && cd pdn-codec-1.1.0
DEB_BUILD_PROFILES=pkg.pdn-codec.noglycin dpkg-buildpackage -us -uc -b
```

Загрузчикам glycin нужен Rust 1.93 или новее (`sudo apt install rustc-1.97 cargo-1.97 libseccomp-dev`)
и интернет для зависимостей; тогда сборка идёт без `DEB_BUILD_PROFILES`.

### Без пакета

```sh
./install.sh            # соберёт и поставит GTK-часть, плагины Qt (если есть заголовки)
make glycin && sudo make install-glycin    # по желанию: загрузчики glycin
```

## Проверка

```sh
xdg-mime query filetype файл.pdn                  # image/x-paintnet
gdk-pixbuf-query-loaders | grep -i pdn            # модуль gdk-pixbuf зарегистрирован
pdn2png файл.pdn проверка.png                     # конвертация
```

### Если что-то не работает

* **Миниатюр нет.** Файловые менеджеры помнят неудачные попытки:
  `rm -rf ~/.cache/thumbnails/fail && nemo -q`. И проверьте, что превью не выключены в настройках.
* **Фон рабочего стола становится однотонным или .pdn нет в списке обоев.** Оболочка запущена
  до установки кодека: выйдите из сеанса и войдите снова (в Cinnamon — Ctrl+Alt+Esc,
  в KDE Plasma — `systemctl --user restart plasma-plasmashell`).
* **Двойной клик не открывает просмотрщик.** Проверьте, что установлен
  `/usr/share/mime/packages/paintnet-assoc.xml` (см. ниже) и `xdg-mime query filetype` выдаёт
  `image/x-paintnet`.

## Как это устроено

* **`src/pdn.c`**: декодер на C99 + zlib (1200 строк), общий для всех частей.
  Разбирает заголовок `PDN3`, граф объектов .NET BinaryFormatter (MS-NRBF) как обычные данные (без
  исполнения кода) и сжатые слои после него, затем сводит слои формулой Paint.NET.
  Есть ограничения размеров и защита от повреждённых файлов.
* **`src/pdn_write.c`**: запись однослойного документа в том виде, в каком пишет Paint.NET 5.
* **`src/io-pdn.c`**: модуль gdk-pixbuf (чтение, запись, `x-dpi`/`y-dpi`, `compression` 0–9).
* **`qt/`**: плагин Qt 5/6 (чтение, запись, `dotsPerMeter`, `setCompression`).
* **`glycin/`**: загрузчики glycin на Rust для протоколов «1+» и «2+» ([подробнее](glycin/README.md)).
* **`src/pdn-thumbnailer.c`**: миниатюры, `pdn2png`, `png2pdn`. Для маленьких миниатюр берётся
  превью, которое Paint.NET сам кладёт в файл: это мгновенно даже для огромных документов.
* **`data/paintnet.xml.in`**: тип `image/x-paintnet` (то же имя, что даёт `file` из libmagic).
* **`data/paintnet-assoc.xml`**: объявляет `.pdn` «потомком» `image/png`. Это штатный механизм
  shared-mime-info: благодаря ему двойной клик открывает просмотрщик, назначенный для PNG,
  а Dolphin строит миниатюры. Программы открывают файл по содержимому, так что PNG он от
  этого не становится. Не нужно — `NO_ASSOC=1` при сборке.

## Тесты

```sh
make check PYTHON=python3        # эталоны Paint.NET, модуль gdk-pixbuf, запись/чтение под ASan
make check-c                     # то же без Python (запускается при сборке пакетов)
tests/run_qt_test.sh файл.pdn тот_же_рисунок.png    # Qt 5 и Qt 6
```

Необязательные тесты с настоящим окружением: `tests/test_cinnamon.py` (обои Cinnamon, код
cinnamon-settings и libcinnamon-desktop) и `glycin/check*` (glycin как в Loupe).

## Что проверено, а что нет

Проверено в Ubuntu 24.04 (основа Linux Mint 22): gdk-pixbuf 2.42, Qt 5.15 и 6.4,
libcinnamon-desktop 6.0, glycin 1.0.1 и glycin 4.0.5 (в песочнице bubblewrap + seccomp),
установка и удаление пакетов через apt, реальные файлы пользователя во всех путях
(отклонение от PNG из Paint.NET не больше 2 из 255).

Проверено в EndeavourOS (Arch): gdk-pixbuf 2.44 (сборка на glycin), Qt 5.15 и 6.11, KDE Plasma 6.7,
GCC 16; сборка `makepkg`, установка через pacman, обои Plasma.

**Не проверено вживую**: сами программы Xviewer, Nemo, Loupe, Gwenview, Dolphin (проверены их
библиотеки и их собственный код, а не окна программ). Файлы из Paint.NET 5.x на чтение
(были 3.5, 3.36 и 4.19; запись повторяет формат Paint.NET 5.1, но открытие в самом Paint.NET
не проверялось). Пакеты кроме .deb, .rpm и Arch — см. `packaging/README.md`.

**Ограничения**: сохранение — один слой; метаданные кроме разрешения и цветовые профили не
переносятся; изображение до 65535 пикселей по стороне.

## Лицензия

[zlib](LICENSE). Коротко:

* с кодом можно делать что угодно, в том числе продавать и встраивать в свои программы;
* нельзя выдавать себя за автора оригинала;
* изменённая версия (форк) должна быть явно помечена как изменённая;
* программа даётся «как есть», автор ни за что не отвечает и претензий не принимает.

Тестовые файлы в `tests/data` взяты из pypdn и распространяются под MIT (`tests/data/LICENSE-pypdn.txt`).
