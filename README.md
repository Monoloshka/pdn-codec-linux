# Кодек .pdn (Paint.NET) для Linux

Создано с помошью нейросети Claude.

Позволяет программам на Linux открывать файлы Paint.NET (`.pdn`) как обычные картинки
и показывать для них миниатюры, как у `.png` и `.jpg`.

| Что | Как работает |
|---|---|
| **GTK / gdk-pixbuf** (Xviewer, Eye of GNOME, Nemo, Nautilus, Thunar, gThumb, Pix…) | модуль gdk-pixbuf `libpixbufloader-pdn.so` |
| **Миниатюры** в файловых менеджерах | файл `pdn.thumbnailer` + программа `pdn-thumbnailer` |
| **Qt5 / Qt6** (`QImage`, `QImageReader`, `QPixmap`) | плагин `QImageIOPlugin` `qpdn.so` |
| **KDE** (Gwenview, Dolphin, digiKam, KolourPaint…) | тот же Qt-плагин; для миниатюр в Dolphin нужен `--kde` (см. ниже) |
| Командная строка | `pdn2png файл.pdn результат.png` |

Все слои сводятся в одно изображение с учётом видимости, непрозрачности и режима наложения
каждого слоя (поддержаны все 14 режимов Paint.NET). Скрытые слои не рисуются, как и в самом Paint.NET.

## Установка

Нужны компилятор C, `make`, `pkg-config`, заголовки gdk-pixbuf и zlib. Для плагинов Qt ещё `cmake` и
заголовки Qt5 и/или Qt6 (что есть, то и соберётся).

```sh
# Debian / Ubuntu / Linux Mint:
sudo apt install build-essential pkg-config libgdk-pixbuf-2.0-dev zlib1g-dev
sudo apt install cmake qt6-base-dev qtbase5-dev        # по желанию, для Qt/KDE

./install.sh            # соберёт и установит (попросит sudo)
```

Параметры: `--no-qt` (только GTK), `--kde` / `--no-kde` (определяется автоматически по `XDG_CURRENT_DESKTOP`).
Затем перезапустите файловый менеджер: `nemo -q`, `nautilus -q` или `thunar -q`. Уже открытые просмотрщики
тоже нужно перезапустить.

Удаление: `./uninstall.sh`.

> gdk-pixbuf не умеет загружать модули из домашнего каталога, поэтому установка системная (`/usr`).
> Для другого префикса: `make install PREFIX=/usr/local DESTDIR=...` (для пакетирования).

### Проверка

```sh
xdg-mime query filetype файл.pdn                  # image/x-paintnet
gdk-pixbuf-query-loaders | grep -i pdn            # модуль зарегистрирован
pdn2png файл.pdn проверка.png                     # конвертация
```

## Если миниатюр нет

1. Тип файла должен определяться как `image/x-paintnet` (команда выше). **Это важно:** gdk-pixbuf выбирает
   модуль по MIME-типу из базы shared-mime-info, а не по первым байтам. Установщик регистрирует тип
   (`/usr/share/mime/packages/paintnet.xml`) и запускает `update-mime-database`.
2. Файловые менеджеры помнят неудачные попытки. Установщик чистит `~/.cache/thumbnails/fail`; вручную:
   `rm -rf ~/.cache/thumbnails/fail && nemo -q`.
3. В Nemo/Nautilus не должно быть выключено «Показывать миниатюры» (Настройки → Предпросмотр).
4. Руками: `pdn-thumbnailer -s 128 файл.pdn /tmp/t.png`. Если тут ошибка, она подскажет причину.

### KDE и Dolphin

Плагин Qt даёт Gwenview и остальным открытие `.pdn`. Но Dolphin создаёт миниатюры только для типов из
собственного списка. Для `image/x-paintnet` его там нет, зато KIO идёт вверх по цепочке родительских
типов. Поэтому `--kde` ставит `paintnet-kde.xml`, где `.pdn` объявлен потомком `image/png`
(файл от этого PNG не становится: открывается он по содержимому). Побочный эффект: для `.pdn` будут
предлагаться программы, умеющие открывать PNG. Если это не нужно, не используйте `--kde`.

## Как это устроено

Всё ядро в одном файле `src/pdn.c` (C99 + zlib, около 1100 строк с комментариями), от GTK и Qt оно не зависит.

1. Файл начинается с `PDN3`, длины XML (3 байта) и XML-заголовка с размером и миниатюрой в base64.
2. Дальше идёт граф объектов .NET `BinaryFormatter` (формат MS-NRBF). Он разбирается как обычные
   данные: типы не загружаются, код не исполняется.
3. Из графа берутся `Document → LayerList → BitmapLayer → Surface → MemoryBlock`.
4. Пиксели слоёв лежат уже после графа кусками (gzip или без сжатия, номера кусков в любом порядке).
5. Слои сводятся снизу вверх формулой Paint.NET `G = (a−ab)·A + (b−ab)·B + ab·F(A,B)`.

Для миниатюр размером до 256 px берётся встроенная миниатюра из файла (Paint.NET сам её кладёт): это
мгновенно даже для огромных документов. Нужен размер больше или встроенной нет, значит слои сводятся
заново. Принудительно: `pdn-thumbnailer --full`.

Защита: проверяются все размеры и индексы, есть лимиты (до 65535 px по стороне, 268 Мпикс на слой,
глубина вложенности, число объектов). Пиксели слоёв распаковываются по одному, а не все сразу.

## Источники

Формат и формулы наложения разобраны по материалам: `pypdn/reader.py` (MIT), `Kaint/Pdn.cpp`,
`Pane/PdnFormat.cpp`, `paintnotnet/mod.rs`, фикстуры PaintCraft и описание MS-NRBF. Тестовые файлы в
`tests/data` взяты из pypdn (лицензия в `tests/data/LICENSE-pypdn.txt`).
