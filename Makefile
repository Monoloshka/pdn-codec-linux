# pdn-pixbuf: Paint.NET (.pdn) support for gdk-pixbuf (Ubuntu, Debian, Linux Mint and other .deb systems).
#
#   make                 build the gdk-pixbuf module, the tool, the MIME description and translations
#   make check           tests
#   make fuzz            long fuzzing run of all parsers under AddressSanitizer
#   make deb             the .deb package (Linux Mint, Ubuntu, Debian)
#   sudo make install    install into the system (PREFIX=/usr by default)
#   make install DESTDIR=/path   install into a staging root (for building packages)
#   sudo make uninstall  remove
#
# Translations (see po/README.md):
#   make pot             update the po/pdn-pixbuf.pot template from the sources
#   make update-po       merge new strings into all po/*.po
#
# Options:
#   NO_ASSOC=1           do not install data/paintnet-assoc.xml (inheritance from image/png)
#   NO_NLS=1             build without translations (if the system has no libintl, e.g. musl without gettext)
#   NO_POSTINSTALL=1     do not update the loader cache and the MIME database after installing
#
# Requires: a C compiler, make, pkg-config, gdk-pixbuf-2.0 (+ gio-2.0), zlib, gettext (msgfmt).

NAME    := pdn-pixbuf
VERSION := 1.2.0

CC      ?= cc
PYTHON  ?= python3
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu99 -Wall -Wextra -Wformat=2 -Wno-format-nonliteral -fPIC -pthread

# Hardening for manual builds (install.sh, make install). Debian/Ubuntu package builds get the same
# from dpkg-buildflags; plain Debian gcc does not enable all of it by default. HARDEN=0 turns it off.
# Each flag is probed first, so unsupported ones (e.g. -fcf-protection off x86) are skipped.
HARDEN ?= 1
cc-option = $(shell $(CC) -Werror $(1) -c -x c /dev/null -o /dev/null >/dev/null 2>&1 && echo "$(1)")
ifeq ($(HARDEN),1)
CFLAGS   += $(call cc-option,-fstack-protector-strong) $(call cc-option,-fstack-clash-protection) \
            $(call cc-option,-fcf-protection)
CPPFLAGS += $(if $(shell echo | $(CC) -O2 -dM -E - 2>/dev/null | grep -w _FORTIFY_SOURCE),,-D_FORTIFY_SOURCE=2)
LDFLAGS  += -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack
endif
PKG_CONFIG ?= pkg-config
PKG      = gdk-pixbuf-2.0 gio-2.0
PKG_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(PKG))
PKG_LIBS   := $(shell $(PKG_CONFIG) --libs $(PKG))

PREFIX    ?= /usr
DESTDIR   ?=
BINDIR    ?= $(PREFIX)/bin
DATADIR   ?= $(PREFIX)/share
LOCALEDIR ?= $(DATADIR)/locale
MANDIR    ?= $(DATADIR)/man
# Thumbnailers are only looked up in .../share/thumbnailers of the XDG_DATA_DIRS directories
THUMBNAILERDIR ?= $(DATADIR)/thumbnailers

# The gdk-pixbuf module directory is taken from the system itself (multiarch aware: /usr/lib/x86_64-linux-gnu/...)
MODDIR  ?= $(shell $(PKG_CONFIG) --variable=gdk_pixbuf_moduledir gdk-pixbuf-2.0)
QUERY   := $(shell $(PKG_CONFIG) --variable=gdk_pixbuf_query_loaders gdk-pixbuf-2.0)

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

# ---------- translations ----------
mo: $(MOFILES)

build/locale/%/LC_MESSAGES/$(NAME).mo: po/%.po
	@mkdir -p $(dir $@)
	msgfmt --check -o $@ $<

# MIME description with the type description translations from po/*.po
build/paintnet.xml: data/paintnet.xml.in po/LINGUAS $(wildcard po/*.po) | build
	GETTEXTDATADIRS="$(CURDIR)/po" msgfmt --xml --template $< -d po -o $@

XGETTEXT_C = --keyword=_ --keyword=N_ --keyword=fail:3 --keyword=set_err:3 --keyword=BAD:2 \
             --flag=fail:3:c-format --flag=set_err:3:c-format --flag=BAD:2:c-format

POT_C     = $(shell grep -E '\.c$$' po/POTFILES)
POT_SH    = $(shell grep -E '\.sh$$' po/POTFILES)
POT_XML   = $(shell grep -E '\.xml\.in$$' po/POTFILES)
POT_FLAGS = --from-code=UTF-8 --add-comments=TRANSLATORS: --package-name=$(NAME) \
            --package-version=$(VERSION) --msgid-bugs-address=pdn-pixbuf@users.noreply.github.com -o po/$(NAME).pot

# three passes: C, shell, XML (--its cannot be mixed with other languages)
pot:
	xgettext $(POT_FLAGS) -L C $(XGETTEXT_C) $(POT_C)
	xgettext $(POT_FLAGS) -j -L Shell $(POT_SH)
	xgettext $(POT_FLAGS) -j --its=po/its/pdn-mime.its $(POT_XML)

update-po: pot
	for l in $(LINGUAS); do msgmerge --quiet --update --backup=none po/$$l.po po/$(NAME).pot; done

# ---------- installation ----------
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

# ---------- checks ----------
SAN = -std=gnu99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined
# strict_string_checks: also catch strtol & co. reading past the end of a non-terminated buffer
export ASAN_OPTIONS ?= strict_string_checks=1:detect_stack_use_after_return=1

check: all
	$(PYTHON) tests/run_tests.py
	$(PYTHON) tests/test_loader.py
	$(PYTHON) tests/test_rotate.py
	$(CC) $(CPPFLAGS) -std=gnu99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	    tests/roundtrip.c src/pdn.c src/pdn_write.c -o build/roundtrip -pthread -lz -lm && build/roundtrip
	$(CC) $(CPPFLAGS) -std=gnu99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	    tests/layers_test.c src/pdn.c src/pdn_write.c src/pdn_keep.c -o build/layers-asan -pthread -lz -lm && \
	    build/layers-asan tests/data/*.pdn
	$(CC) $(CPPFLAGS) $(SAN) tests/security_test.c src/pdn.c src/pdn_write.c src/pdn_keep.c -o build/security-asan -pthread -lz -lm && \
	    build/security-asan tests/data/Untitled2.pdn
	$(CC) $(CPPFLAGS) $(SAN) tests/fuzz.c src/pdn.c src/pdn_write.c src/pdn_keep.c -o build/fuzz -pthread -lz -lm && \
	    FUZZ_ITERS=300 build/fuzz tests/data/*.pdn

# Long fuzzing run of every parser under ASan/UBSan: make fuzz FUZZ_ITERS=200000 FUZZ_SEED=1
FUZZ_ITERS ?= 20000
FUZZ_SEED  ?= 0
fuzz: | build
	$(CC) $(CPPFLAGS) $(SAN) tests/fuzz.c src/pdn.c src/pdn_write.c src/pdn_keep.c -o build/fuzz -pthread -lz -lm
	FUZZ_ITERS=$(FUZZ_ITERS) FUZZ_SEED=$(FUZZ_SEED) build/fuzz tests/data/*.pdn

# Check without Python and sanitizers: run while building packages (dh_auto_test, %check)
check-c: | build
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/roundtrip.c src/pdn.c src/pdn_write.c -o build/roundtrip-c $(LDFLAGS) -lz -lm
	build/roundtrip-c
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/decode_refs.c src/pdn.c -o build/decode-refs $(LDFLAGS) -lz -lm
	build/decode-refs tests/data
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/layers_test.c src/pdn.c src/pdn_write.c src/pdn_keep.c -o build/layers-test $(LDFLAGS) -pthread -lz -lm
	build/layers-test tests/data/*.pdn
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/security_test.c src/pdn.c src/pdn_write.c src/pdn_keep.c -o build/security-test $(LDFLAGS) -pthread -lz -lm
	build/security-test tests/data/Untitled2.pdn

# ---------- source archive (the package is built from it) ----------
dist:
	rm -rf build/$(NAME)-$(VERSION)
	mkdir -p build/$(NAME)-$(VERSION)
	cp -r LICENSE README.md README-ru.md CHANGELOG.md Makefile install.sh uninstall.sh src data po tests docs build/$(NAME)-$(VERSION)/
	rm -f build/$(NAME)-$(VERSION)/po/*~
	find build/$(NAME)-$(VERSION) -name __pycache__ -prune -exec rm -rf {} +
	tar -C build -czf build/$(NAME)-$(VERSION).tar.gz $(NAME)-$(VERSION)
	@echo "build/$(NAME)-$(VERSION).tar.gz"

# ---------- .deb package for Linux Mint / Ubuntu / Debian (for Releases) ----------
# Builds the Debian source package (3.0 quilt: the dist tarball as .orig + debian/) and the .deb.
# Output in build/deb/: pdn-pixbuf_$(VERSION)-<rev>_<arch>.deb, .dsc, .orig.tar.gz, .debian.tar.xz
deb: dist
	rm -rf build/deb
	mkdir -p build/deb
	cp build/$(NAME)-$(VERSION).tar.gz build/deb/$(NAME)_$(VERSION).orig.tar.gz
	tar -C build/deb -xzf build/deb/$(NAME)_$(VERSION).orig.tar.gz
	cp -r debian build/deb/$(NAME)-$(VERSION)/
	cd build/deb/$(NAME)-$(VERSION) && dpkg-buildpackage -us -uc
	@ls build/deb/*.deb build/deb/*.dsc

clean:
	rm -rf build

.PHONY: all deb mo pot update-po install uninstall check check-c fuzz dist clean
