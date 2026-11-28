# Сборка кодека .pdn (Paint.NET) для Linux.
#
#   make                 собрать модуль gdk-pixbuf, утилиту, MIME-описание и переводы
#   make qt              собрать плагины Qt5/Qt6 (нужен cmake и заголовки Qt)
#   make glycin          собрать загрузчики glycin для GNOME Loupe (нужны cargo >= 1.93 и libseccomp)
#   make check           тесты
#   make deb             один пакет .deb со всем (Linux Mint, Ubuntu, Debian)
#   make arch            один пакет для Arch / Manjaro / EndeavourOS
#   sudo make install    установить в систему (PREFIX=/usr по умолчанию)
#   make install DESTDIR=/путь   установить во временный корень (для сборки пакетов)
#   sudo make uninstall  удалить
#
# Переводы (см. po/README.md):
#   make pot             обновить шаблон po/pdn-codec.pot из исходников
#   make update-po       влить новые строки во все po/*.po
#
# Параметры:
#   NO_ASSOC=1           не ставить data/paintnet-assoc.xml (наследование от image/png)
#   NO_NLS=1             собрать без перевода (если в системе нет libintl, например musl без gettext)
#   NO_POSTINSTALL=1     не обновлять кэш загрузчиков и базу MIME после установки
#                        (так делают пакетные менеджеры без DESTDIR, например Nix)
#
# Нужны: компилятор C, make, pkg-config, gdk-pixbuf-2.0 (+ gio-2.0), zlib, gettext (msgfmt).

NAME    := pdn-codec
VERSION := 1.1.0

CC      ?= cc
PYTHON  ?= python3
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu99 -Wall -Wextra -fPIC -pthread
PKG      = gdk-pixbuf-2.0 gio-2.0
PKG_CFLAGS := $(shell pkg-config --cflags $(PKG))
PKG_LIBS   := $(shell pkg-config --libs $(PKG))

PREFIX    ?= /usr
DESTDIR   ?=
BINDIR    ?= $(PREFIX)/bin
DATADIR   ?= $(PREFIX)/share
LOCALEDIR ?= $(DATADIR)/locale
MANDIR    ?= $(DATADIR)/man
LIBEXECDIR ?= $(PREFIX)/libexec
# Миниатюры ищутся только в .../share/thumbnailers каталогов XDG_DATA_DIRS
THUMBNAILERDIR ?= $(DATADIR)/thumbnailers

# Каталог модулей gdk-pixbuf берём у самой системы (с учётом multiarch: /usr/lib/x86_64-linux-gnu/...)
MODDIR  ?= $(shell pkg-config --variable=gdk_pixbuf_moduledir gdk-pixbuf-2.0)
QUERY   := $(shell pkg-config --variable=gdk_pixbuf_query_loaders gdk-pixbuf-2.0)

CPPFLAGS += -D_DEFAULT_SOURCE -DGETTEXT_PACKAGE=\"$(NAME)\" -DPDN_VERSION=\"$(VERSION)\" \
            -DPDN_LOCALEDIR=\"$(LOCALEDIR)\"
LINGUAS := $(shell sed -e 's/\#.*//' po/LINGUAS)
ifdef NO_NLS
CPPFLAGS += -DPDN_DISABLE_NLS
MO_LINGUAS :=
else
MO_LINGUAS := $(LINGUAS)
endif
MOFILES := $(foreach l,$(MO_LINGUAS),build/locale/$(l)/LC_MESSAGES/$(NAME).mo)

CORE_OBJ := build/pdn.o build/pdn_write.o build/pdn_keep.o
HEADERS  := src/pdn.h src/pdn-i18n.h src/pdn_keep.h

all: build/libpixbufloader-pdn.so build/pdn-thumbnailer build/paintnet.xml build/pdn.thumbnailer mo

build:
	mkdir -p build

build/%.o: src/%.c $(HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/libpixbufloader-pdn.so: src/io-pdn.c src/pdn-pixbuf.h $(HEADERS) $(CORE_OBJ) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PKG_CFLAGS) -shared -Wl,-z,defs -o $@ src/io-pdn.c $(CORE_OBJ) $(LDFLAGS) $(PKG_LIBS) -lz -lm

build/pdn-thumbnailer: src/pdn-thumbnailer.c src/pdn-pixbuf.h $(HEADERS) $(CORE_OBJ) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PKG_CFLAGS) -o $@ src/pdn-thumbnailer.c $(CORE_OBJ) $(LDFLAGS) $(PKG_LIBS) -lz -lm
	ln -sf pdn-thumbnailer build/pdn2png
	ln -sf pdn-thumbnailer build/png2pdn

build/pdn.thumbnailer: data/pdn.thumbnailer.in | build
	sed 's|@BINDIR@|$(BINDIR)|g' $< > $@

# ---------- переводы ----------
mo: $(MOFILES)

build/locale/%/LC_MESSAGES/$(NAME).mo: po/%.po
	@mkdir -p $(dir $@)
	msgfmt --check -o $@ $<

# MIME-описание с переводами описания типа из po/*.po
build/paintnet.xml: data/paintnet.xml.in po/LINGUAS $(wildcard po/*.po) | build
	GETTEXTDATADIRS="$(CURDIR)/po" msgfmt --xml --template $< -d po -o $@

XGETTEXT_C = --keyword=_ --keyword=N_ --keyword=fail:3 --keyword=set_err:3 --keyword=BAD:2 \
             --flag=fail:3:c-format --flag=set_err:3:c-format --flag=BAD:2:c-format

POT_C     = $(shell grep -E '\.c$$' po/POTFILES)
POT_SH    = $(shell grep -E '\.sh$$' po/POTFILES)
POT_XML   = $(shell grep -E '\.xml\.in$$' po/POTFILES)
POT_FLAGS = --from-code=UTF-8 --add-comments=TRANSLATORS: --package-name=$(NAME) \
            --package-version=$(VERSION) --msgid-bugs-address=pdn-codec@users.noreply.github.com -o po/$(NAME).pot

# три прохода: C, shell, XML (ключ --its нельзя смешивать с другими языками)
pot:
	xgettext $(POT_FLAGS) -L C $(XGETTEXT_C) $(POT_C)
	xgettext $(POT_FLAGS) -j -L Shell $(POT_SH)
	xgettext $(POT_FLAGS) -j --its=po/its/pdn-mime.its $(POT_XML)

update-po: pot
	for l in $(LINGUAS); do msgmerge --quiet --update --backup=none po/$$l.po po/$(NAME).pot; done

# ---------- Qt ----------
qt:
	for v in 6 5; do \
	  if pkg-config --exists Qt$${v}Gui 2>/dev/null; then \
	    cmake -S qt -B build/qt$$v -DQT_MAJOR=$$v -DCMAKE_BUILD_TYPE=Release && cmake --build build/qt$$v || exit 1; \
	  fi; \
	done

# ---------- glycin (GNOME Loupe и другие программы на glycin) ----------
# Два загрузчика под два протокола glycin: "1+" (glycin 1.x-2.x) и "2+" (glycin 3.x и новее).
# Ставятся оба: каждая версия glycin читает только свой каталог.
# Нужен Rust >= 1.93. В Ubuntu 24.04 / Linux Mint 22 обычный rustc старее (1.75), но есть
# версионные пакеты rustc-1.97 + cargo-1.97: они ставятся в /usr/lib/rust-1.9x и находятся сами.
# Свой компилятор: make glycin CARGO=... RUSTC=...
# CPPFLAGS не передаётся cargo: make дописывает в него -D...=\"...\", а компилятор C внутри
# cargo получает флаги без участия оболочки, и кавычки ломаются. Определения задаёт build.rs.
RUST_DIR ?= $(lastword $(sort $(wildcard /usr/lib/rust-1.9[3-9]/bin)))
CARGO    ?= $(if $(RUST_DIR),$(RUST_DIR)/cargo,cargo)
RUSTC    ?= $(if $(RUST_DIR),$(RUST_DIR)/rustc,rustc)
GLYCIN_PROTOCOLS = 1 2

glycin:
	for p in $(GLYCIN_PROTOCOLS); do \
	  env -u CPPFLAGS PDN_LOCALEDIR=$(LOCALEDIR) RUSTC=$(RUSTC) $(CARGO) build --release --locked \
	    --manifest-path glycin/loader-$$p/Cargo.toml --target-dir build/glycin-$$p || exit 1; \
	done

install-glycin:
	for p in $(GLYCIN_PROTOCOLS); do \
	  install -d "$(DESTDIR)$(LIBEXECDIR)"/glycin-loaders/$$p+ "$(DESTDIR)$(DATADIR)"/glycin-loaders/$$p+/conf.d; \
	  install -m 755 build/glycin-$$p/release/glycin-pdn "$(DESTDIR)$(LIBEXECDIR)"/glycin-loaders/$$p+/glycin-pdn; \
	  sed 's|@LOADERDIR@|$(LIBEXECDIR)/glycin-loaders/'$$p'+|' glycin/common/glycin-pdn.conf.in \
	    > "$(DESTDIR)$(DATADIR)"/glycin-loaders/$$p+/conf.d/glycin-pdn.conf; \
	  chmod 644 "$(DESTDIR)$(DATADIR)"/glycin-loaders/$$p+/conf.d/glycin-pdn.conf; \
	done

uninstall-glycin:
	for p in $(GLYCIN_PROTOCOLS); do \
	  rm -f "$(DESTDIR)$(LIBEXECDIR)"/glycin-loaders/$$p+/glycin-pdn "$(DESTDIR)$(DATADIR)"/glycin-loaders/$$p+/conf.d/glycin-pdn.conf; \
	done

# ---------- установка ----------
install: all
	install -d "$(DESTDIR)$(MODDIR)" "$(DESTDIR)$(BINDIR)" "$(DESTDIR)$(DATADIR)"/mime/packages "$(DESTDIR)$(THUMBNAILERDIR)"
	install -m 644 build/libpixbufloader-pdn.so "$(DESTDIR)$(MODDIR)"/
	install -m 755 build/pdn-thumbnailer "$(DESTDIR)$(BINDIR)"/
	ln -sf pdn-thumbnailer "$(DESTDIR)$(BINDIR)"/pdn2png
	ln -sf pdn-thumbnailer "$(DESTDIR)$(BINDIR)"/png2pdn
	install -m 644 build/paintnet.xml "$(DESTDIR)$(DATADIR)"/mime/packages/paintnet.xml
ifndef NO_ASSOC
	install -m 644 data/paintnet-assoc.xml "$(DESTDIR)$(DATADIR)"/mime/packages/paintnet-assoc.xml
endif
	install -m 644 build/pdn.thumbnailer "$(DESTDIR)$(THUMBNAILERDIR)"/pdn.thumbnailer
	install -d "$(DESTDIR)$(MANDIR)"/man1
	install -m 644 docs/pdn-thumbnailer.1 "$(DESTDIR)$(MANDIR)"/man1/pdn-thumbnailer.1
	ln -sf pdn-thumbnailer.1 "$(DESTDIR)$(MANDIR)"/man1/pdn2png.1
	ln -sf pdn-thumbnailer.1 "$(DESTDIR)$(MANDIR)"/man1/png2pdn.1
	for l in $(MO_LINGUAS); do \
	  install -d "$(DESTDIR)$(LOCALEDIR)"/$$l/LC_MESSAGES; \
	  install -m 644 build/locale/$$l/LC_MESSAGES/$(NAME).mo "$(DESTDIR)$(LOCALEDIR)"/$$l/LC_MESSAGES/; \
	done
ifeq ($(DESTDIR)$(NO_POSTINSTALL),)
	-update-mime-database $(DATADIR)/mime
	-$(QUERY) --update-cache
endif

install-qt:
	for v in 6 5; do [ -d build/qt$$v ] && DESTDIR="$(DESTDIR)" cmake --install build/qt$$v || true; done

uninstall:
	rm -f "$(DESTDIR)$(MODDIR)"/libpixbufloader-pdn.so
	rm -f "$(DESTDIR)$(BINDIR)"/pdn-thumbnailer "$(DESTDIR)$(BINDIR)"/pdn2png "$(DESTDIR)$(BINDIR)"/png2pdn
	rm -f "$(DESTDIR)$(DATADIR)"/mime/packages/paintnet.xml "$(DESTDIR)$(DATADIR)"/mime/packages/paintnet-assoc.xml
	rm -f "$(DESTDIR)$(THUMBNAILERDIR)"/pdn.thumbnailer
	rm -f "$(DESTDIR)$(MANDIR)"/man1/pdn-thumbnailer.1 "$(DESTDIR)$(MANDIR)"/man1/pdn2png.1 "$(DESTDIR)$(MANDIR)"/man1/png2pdn.1
	for l in $(LINGUAS); do rm -f "$(DESTDIR)$(LOCALEDIR)"/$$l/LC_MESSAGES/$(NAME).mo; done
ifeq ($(DESTDIR)$(NO_POSTINSTALL),)
	-update-mime-database $(DATADIR)/mime
	-$(QUERY) --update-cache
endif

# ---------- проверки ----------
check: all
	$(PYTHON) tests/run_tests.py
	$(PYTHON) tests/test_loader.py
	$(PYTHON) tests/test_rotate.py
	$(CC) $(CPPFLAGS) -std=gnu99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	    tests/roundtrip.c src/pdn.c src/pdn_write.c -o build/roundtrip -pthread -lz -lm && build/roundtrip
	$(CC) $(CPPFLAGS) -std=gnu99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	    tests/layers_test.c src/pdn.c src/pdn_write.c src/pdn_keep.c -o build/layers-asan -pthread -lz -lm && \
	    build/layers-asan tests/data/*.pdn

# Проверка без Python и санитайзеров: запускается при сборке пакетов (dh_auto_test, %check)
check-c: | build
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/roundtrip.c src/pdn.c src/pdn_write.c -o build/roundtrip-c $(LDFLAGS) -lz -lm
	build/roundtrip-c
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/decode_refs.c src/pdn.c -o build/decode-refs $(LDFLAGS) -lz -lm
	build/decode-refs tests/data
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/layers_test.c src/pdn.c src/pdn_write.c src/pdn_keep.c -o build/layers-test $(LDFLAGS) -pthread -lz -lm
	build/layers-test tests/data/*.pdn

# ---------- архив исходников (из него собираются все пакеты) ----------
dist:
	rm -rf build/$(NAME)-$(VERSION)
	mkdir -p build/$(NAME)-$(VERSION)
	cp -r LICENSE README.md README-ru.md Makefile install.sh uninstall.sh src qt data po tests docs debian packaging build/$(NAME)-$(VERSION)/
	mkdir -p build/$(NAME)-$(VERSION)/glycin
	for d in common loader-1 loader-2 check check-2; do \
	  mkdir -p build/$(NAME)-$(VERSION)/glycin/$$d; \
	  cp -r glycin/$$d/* build/$(NAME)-$(VERSION)/glycin/$$d/ 2>/dev/null; \
	  rm -rf build/$(NAME)-$(VERSION)/glycin/$$d/target; \
	done
	cp glycin/README.md build/$(NAME)-$(VERSION)/glycin/ 2>/dev/null || true
	rm -f build/$(NAME)-$(VERSION)/po/*~
	tar -C build -czf build/$(NAME)-$(VERSION).tar.gz $(NAME)-$(VERSION)
	@echo "build/$(NAME)-$(VERSION).tar.gz"

# ---------- один пакет для Arch / Manjaro / EndeavourOS (для раздела Releases) ----------
# Результат: build/arch/pdn-codec-$(VERSION)-1-<arch>.pkg.tar.zst
# MAKEPKG_FLAGS=-d - не проверять зависимости сборки через pacman (если cmake стоит не из pacman)
MAKEPKG_FLAGS ?=
arch: dist
	rm -rf build/arch
	mkdir -p build/arch
	cp build/$(NAME)-$(VERSION).tar.gz packaging/arch/pdn-codec.install build/arch/
	cp packaging/arch/PKGBUILD-single build/arch/PKGBUILD
	cd build/arch && makepkg -f $(MAKEPKG_FLAGS)
	@ls build/arch/*.pkg.tar.zst

# ---------- один пакет .deb для Linux Mint / Ubuntu / Debian (для раздела Releases) ----------
# Результат: build/deb/pdn-codec_$(VERSION)_<arch>.deb - всё в одном файле, как `make arch`.
# Рецепт: packaging/deb-single/ (пакеты по частям для самого Debian - в debian/).
# DEB_BUILD_PROFILES=pkg.pdn-codec.noglycin - без загрузчиков glycin, даже если есть Rust.
deb: dist
	rm -rf build/deb
	mkdir -p build/deb
	tar -C build/deb -xzf build/$(NAME)-$(VERSION).tar.gz
	cd build/deb/$(NAME)-$(VERSION)/debian && rm -f control rules *.install *.docs && \
	  cp ../packaging/deb-single/* . && chmod +x rules
	cd build/deb/$(NAME)-$(VERSION) && dpkg-buildpackage -us -uc -b
	@ls build/deb/*.deb

clean:
	rm -rf build

.PHONY: all arch deb mo pot update-po qt glycin install install-qt install-glycin uninstall uninstall-glycin check check-c dist clean
