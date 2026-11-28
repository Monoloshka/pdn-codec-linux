# Загрузчики glycin

**glycin** — новая система загрузки изображений GNOME. Через неё работают просмотрщик
«Изображения» (Loupe, стандартный в Ubuntu с 24.04) и всё больше программ GNOME. Модули
gdk-pixbuf glycin **не использует**: у неё свои загрузчики, отдельные программы, которые
запускаются в песочнице (bubblewrap + seccomp).

Протокол загрузчиков менялся, поэтому здесь два загрузчика с общим декодером (`../src/pdn.c`):

| Каталог | glycin | Где | Каталог в системе |
|---|---|---|---|
| `loader-1` | 1.x–2.x | GNOME 46–47: Ubuntu 24.04, **Linux Mint 22**, Debian 13 | `/usr/libexec/glycin-loaders/1+/` |
| `loader-2` | 3.x и новее | GNOME 48+: Ubuntu 25.04+, Fedora 42+ | `/usr/libexec/glycin-loaders/2+/` |

Ставятся оба: каждая версия glycin смотрит только в свой каталог.

## Сборка

Нужны Rust 1.93 или новее, `libseccomp` и доступ к crates.io (зависимости закреплены в `Cargo.lock`).

```sh
sudo apt install rustc-1.97 cargo-1.97 libseccomp-dev    # Ubuntu 24.04 / Linux Mint 22
make glycin
sudo make install-glycin
```

`make` сам находит Rust из пакетов `rustc-1.9x` (`/usr/lib/rust-1.9x`). Свой компилятор:
`make glycin CARGO=... RUSTC=...`.

Тип файла `image/x-paintnet` должен быть зарегистрирован (пакет `pdn-codec` или `make install`):
glycin выбирает загрузчик по MIME-типу.

## Проверка

`check/` (клиент glycin 1.0.1, как у Loupe 46) и `check-2/` (клиент glycin 4) открывают файл
через установленные в систему загрузчики, в песочнице и без неё, и сравнивают с эталоном:

```sh
cargo build --release --manifest-path glycin/check/Cargo.toml       # нужен libgtk-4-dev
glycin/check/target/release/glycin-pdn-check файл.pdn тот_же_рисунок.png
```

## Ограничения

* Сообщения об ошибках в glycin всегда на английском: glycin запускает загрузчик с пустым
  окружением, и язык пользователя загрузчику неизвестен. Так же ведут себя штатные загрузчики glycin.
* Сохранение в .pdn через glycin не сделано: Loupe ничего не сохраняет.
