# Gentoo, Funtoo, Calculate Linux.
# Положите каталог media-libs/pdn-codec в своё локальное хранилище (overlay),
# архив из `make dist` - в DISTDIR, затем `ebuild ... manifest` и `emerge media-libs/pdn-codec`.
# Кэш загрузчиков обновляет gnome2_gdk_pixbuf_update, базу MIME - xdg_pkg_postinst.
# НЕ ПРОВЕРЕНО на настоящем Gentoo: собрано по документации, см. packaging/README.md.

EAPI=8

inherit gnome2-utils toolchain-funcs xdg

DESCRIPTION="Paint.NET image (.pdn) support for GTK, Qt, thumbnails and the desktop"
HOMEPAGE="https://github.com/Monoloshka/pdn-codec-linux"
SRC_URI="https://github.com/Monoloshka/pdn-codec-linux/releases/download/v${PV}/${P}.tar.gz"

LICENSE="ZLIB"
SLOT="0"
KEYWORDS="~amd64 ~arm64 ~x86"
IUSE="nls qt5 qt6"

RDEPEND="
	dev-libs/glib:2
	sys-libs/zlib
	x11-libs/gdk-pixbuf:2
	x11-misc/shared-mime-info
	qt5? ( dev-qt/qtgui:5 )
	qt6? ( dev-qt/qtbase:6[gui] )
"
DEPEND="${RDEPEND}"
BDEPEND="
	sys-devel/gettext
	virtual/pkgconfig
	qt5? ( dev-build/cmake )
	qt6? ( dev-build/cmake )
"

src_compile() {
	emake CC="$(tc-getCC)" PREFIX="${EPREFIX}/usr" $(usev !nls NO_NLS=1)
	local v
	for v in 6 5; do
		use qt${v} || continue
		cmake -S qt -B build/qt${v} -DQT_MAJOR=${v} -DCMAKE_BUILD_TYPE=Gentoo \
			-DPDN_QT_PLUGIN_DIR="${EPREFIX}/usr/$(get_libdir)/qt${v}/plugins" \
			$(usev !nls -DPDN_DISABLE_NLS=ON) || die
		cmake --build build/qt${v} || die
	done
}

src_test() {
	emake CC="$(tc-getCC)" PREFIX="${EPREFIX}/usr" check-c
}

src_install() {
	emake DESTDIR="${D}" PREFIX="${EPREFIX}/usr" $(usev !nls NO_NLS=1) install
	local v
	for v in 6 5; do
		use qt${v} && { DESTDIR="${D}" cmake --install build/qt${v} || die; }
	done
	einstalldocs
}

pkg_postinst() {
	xdg_pkg_postinst
	gnome2_gdk_pixbuf_update
}

pkg_postrm() {
	xdg_pkg_postrm
	gnome2_gdk_pixbuf_update
}
