# Сборка кодека .pdn для Linux (gdk-pixbuf + миниатюры).
#   make            - собрать
#   sudo make install   - установить (модуль gdk-pixbuf, MIME-тип, thumbnailer);
#                         добавьте KDE=1 для миниатюр в Dolphin
#   (плагины Qt5/Qt6 ставит install.sh, они собираются через CMake)
#   sudo make uninstall - удалить
#
# Нужны: gcc, make, pkg-config, libgdk-pixbuf-2.0-dev (или gdk-pixbuf2-devel), zlib1g-dev.

CC      ?= cc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu99 -Wall -Wextra -fPIC
PKG      = gdk-pixbuf-2.0 gio-2.0
PKG_CFLAGS := $(shell pkg-config --cflags $(PKG))
PKG_LIBS   := $(shell pkg-config --libs $(PKG))

PREFIX  ?= /usr
DESTDIR ?=
BINDIR  ?= $(PREFIX)/bin

# Каталог модулей gdk-pixbuf берём у самой системы
MODDIR  := $(shell pkg-config --variable=gdk_pixbuf_moduledir gdk-pixbuf-2.0)
BINARYDIR := $(shell pkg-config --variable=gdk_pixbuf_binarydir gdk-pixbuf-2.0)
QUERY   := $(shell pkg-config --variable=gdk_pixbuf_query_loaders gdk-pixbuf-2.0)

all: build/libpixbufloader-pdn.so build/pdn-thumbnailer

build:
	mkdir -p build

build/pdn.o: src/pdn.c src/pdn.h | build
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -c $< -o $@

build/libpixbufloader-pdn.so: src/io-pdn.c src/pdn-pixbuf.h build/pdn.o | build
	$(CC) $(CFLAGS) $(PKG_CFLAGS) -shared -o $@ src/io-pdn.c build/pdn.o $(PKG_LIBS) -lz -lm

build/pdn-thumbnailer: src/pdn-thumbnailer.c src/pdn-pixbuf.h build/pdn.o | build
	$(CC) $(CFLAGS) $(PKG_CFLAGS) -o $@ src/pdn-thumbnailer.c build/pdn.o $(PKG_LIBS) -lz -lm

install: all
	install -d $(DESTDIR)$(MODDIR) $(DESTDIR)$(BINDIR) $(DESTDIR)$(PREFIX)/share/mime/packages $(DESTDIR)/usr/share/thumbnailers
	install -m 755 build/libpixbufloader-pdn.so $(DESTDIR)$(MODDIR)/
	install -m 755 build/pdn-thumbnailer $(DESTDIR)$(BINDIR)/
	ln -sf pdn-thumbnailer $(DESTDIR)$(BINDIR)/pdn2png
	install -m 644 data/paintnet.xml $(DESTDIR)$(PREFIX)/share/mime/packages/paintnet.xml
ifdef KDE
	install -m 644 data/paintnet-kde.xml $(DESTDIR)$(PREFIX)/share/mime/packages/paintnet-kde.xml
endif
	sed 's|@BINDIR@|$(BINDIR)|g' data/pdn.thumbnailer.in > $(DESTDIR)/usr/share/thumbnailers/pdn.thumbnailer
	chmod 644 $(DESTDIR)/usr/share/thumbnailers/pdn.thumbnailer
ifeq ($(DESTDIR),)
	-update-mime-database $(PREFIX)/share/mime
	-$(QUERY) --update-cache
	@echo "Готово. Перезапустите файловый менеджер:  nemo -q   (или nautilus -q / thunar -q)"
endif

uninstall:
	rm -f $(DESTDIR)$(MODDIR)/libpixbufloader-pdn.so
	rm -f $(DESTDIR)$(BINDIR)/pdn-thumbnailer $(DESTDIR)$(BINDIR)/pdn2png
	rm -f $(DESTDIR)$(PREFIX)/share/mime/packages/paintnet.xml $(DESTDIR)$(PREFIX)/share/mime/packages/paintnet-kde.xml
	rm -f $(DESTDIR)/usr/share/thumbnailers/pdn.thumbnailer
ifeq ($(DESTDIR),)
	-update-mime-database $(PREFIX)/share/mime
	-$(QUERY) --update-cache
endif

test: all
	python3 tests/run_tests.py
	python3 tests/test_loader.py

clean:
	rm -rf build

.PHONY: all install uninstall clean test
