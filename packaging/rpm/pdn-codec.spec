# RPM для Fedora, openSUSE, RHEL/Alma/Rocky (с EPEL) и производных.
# Сборка:  rpmbuild -ta pdn-codec-1.1.0.tar.gz        (архив из `make dist`)
#     или: rpmbuild -ba --define "_sourcedir $PWD" packaging/rpm/pdn-codec.spec
#
# Кэш загрузчиков gdk-pixbuf и база MIME в Fedora/RHEL обновляются файловыми триггерами
# пакетов gdk-pixbuf2 и shared-mime-info. Для openSUSE ниже явные сценарии post/postun.

%bcond_without qt6
%bcond_without qt5
# Загрузчики glycin (GNOME Loupe): нужен Rust >= 1.93 и сеть для crates.io (Cargo.lock).
# Без них: rpmbuild --without glycin
%bcond_without glycin

Name:           pdn-codec
Version:        1.1.0
Release:        1%{?dist}
Summary:        Paint.NET image (.pdn) support for GTK, thumbnails and the desktop
License:        Zlib
URL:            https://github.com/Monoloshka/pdn-codec-linux
Source0:        %{name}-%{version}.tar.gz
%if 0%{?suse_version}
Group:          Productivity/Graphics/Other
%endif

BuildRequires:  gcc
BuildRequires:  gcc-c++
BuildRequires:  make
BuildRequires:  cmake
BuildRequires:  gettext
BuildRequires:  pkgconfig(gdk-pixbuf-2.0)
BuildRequires:  pkgconfig(gio-2.0)
BuildRequires:  pkgconfig(zlib)
%if %{with qt6}
BuildRequires:  cmake(Qt6Gui)
%endif
%if %{with qt5}
BuildRequires:  cmake(Qt5Gui)
%endif
%if %{with glycin}
BuildRequires:  cargo >= 1.93
BuildRequires:  rust >= 1.93
BuildRequires:  pkgconfig(libseccomp)
%endif
Requires:       shared-mime-info

%description
Lets every program that uses gdk-pixbuf open and save Paint.NET images (.pdn)
like PNG or JPEG: image viewers, file managers and desktop wallpaper settings.
Contains a gdk-pixbuf loader (all layers, opacity and the 14 Paint.NET blend
modes; saving writes one layer), a thumbnailer, the image/x-paintnet MIME type
and the pdn2png / png2pdn converters.

%if %{with qt6}
%package -n qt6-image-formats-pdn
Summary:        Paint.NET image (.pdn) plugin for Qt 6
Recommends:     %{name}

%description -n qt6-image-formats-pdn
Lets every Qt 6 program read and write Paint.NET images (.pdn) through QImage:
KDE Plasma 6 (Gwenview, Dolphin thumbnails, wallpaper) and others.
%endif

%if %{with qt5}
%package -n qt5-image-formats-pdn
Summary:        Paint.NET image (.pdn) plugin for Qt 5
Recommends:     %{name}

%description -n qt5-image-formats-pdn
Lets every Qt 5 program read and write Paint.NET images (.pdn) through QImage.
%endif

%if %{with glycin}
%package -n glycin-loaders-pdn
Summary:        Paint.NET image (.pdn) loaders for glycin (GNOME Image Viewer)
Requires:       %{name}%{?_isa} = %{version}-%{release}

%description -n glycin-loaders-pdn
Lets programs that load images through glycin open Paint.NET images (.pdn):
the GNOME Image Viewer (Loupe) and other GNOME applications. Contains loaders
for the glycin protocols "1+" (glycin 1.x-2.x) and "2+" (glycin 3.x and later).
%endif

%global loaderdir %{_libdir}/gdk-pixbuf-2.0/2.10.0/loaders

%prep
%autosetup

%build
%{?set_build_flags}
%make_build PREFIX=%{_prefix} MODDIR=%{loaderdir} LOCALEDIR=%{_datadir}/locale
%if %{with qt6}
cmake -S qt -B build/qt6 -DQT_MAJOR=6 -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DPDN_QT_PLUGIN_DIR=%{_libdir}/qt6/plugins -DPDN_LOCALEDIR=%{_datadir}/locale
cmake --build build/qt6 %{?_smp_mflags}
%endif
%if %{with qt5}
cmake -S qt -B build/qt5 -DQT_MAJOR=5 -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DPDN_QT_PLUGIN_DIR=%{_libdir}/qt5/plugins -DPDN_LOCALEDIR=%{_datadir}/locale
cmake --build build/qt5 %{?_smp_mflags}
%endif
%if %{with glycin}
make glycin PREFIX=%{_prefix} LIBEXECDIR=%{_libexecdir}
%endif

%check
make PREFIX=%{_prefix} MODDIR=%{loaderdir} check-c

%install
%make_install PREFIX=%{_prefix} MODDIR=%{loaderdir} LOCALEDIR=%{_datadir}/locale
%if %{with qt6}
DESTDIR=%{buildroot} cmake --install build/qt6
%endif
%if %{with qt5}
DESTDIR=%{buildroot} cmake --install build/qt5
%endif
%if %{with glycin}
make install-glycin DESTDIR=%{buildroot} PREFIX=%{_prefix} LIBEXECDIR=%{_libexecdir}
%endif
%find_lang %{name}

%if 0%{?suse_version}
%post
%{_bindir}/update-mime-database %{_datadir}/mime &>/dev/null || :
gdk-pixbuf-query-loaders-%{__isa_bits} --update-cache &>/dev/null || :

%postun
%{_bindir}/update-mime-database %{_datadir}/mime &>/dev/null || :
gdk-pixbuf-query-loaders-%{__isa_bits} --update-cache &>/dev/null || :
%endif

%files -f %{name}.lang
%license LICENSE
%doc README.md README-ru.md
%{_bindir}/pdn-thumbnailer
%{_bindir}/pdn2png
%{_bindir}/png2pdn
%{loaderdir}/libpixbufloader-pdn.so
%{_datadir}/mime/packages/paintnet.xml
%{_datadir}/mime/packages/paintnet-assoc.xml
%{_datadir}/thumbnailers/pdn.thumbnailer
%{_mandir}/man1/pdn-thumbnailer.1*
%{_mandir}/man1/pdn2png.1*
%{_mandir}/man1/png2pdn.1*

%if %{with qt6}
%files -n qt6-image-formats-pdn
%license LICENSE
%{_libdir}/qt6/plugins/imageformats/qpdn.so
%endif

%if %{with qt5}
%files -n qt5-image-formats-pdn
%license LICENSE
%{_libdir}/qt5/plugins/imageformats/qpdn.so
%endif

%if %{with glycin}
%files -n glycin-loaders-pdn
%license LICENSE
%{_libexecdir}/glycin-loaders/1+/glycin-pdn
%{_libexecdir}/glycin-loaders/2+/glycin-pdn
%{_datadir}/glycin-loaders/1+/conf.d/glycin-pdn.conf
%{_datadir}/glycin-loaders/2+/conf.d/glycin-pdn.conf
%endif

%changelog
* Fri Nov 27 2026 pdn-codec contributors <pdn-codec@users.noreply.github.com> - 1.1.0-1
- Запись .pdn, разрешение (DPI), переводы через gettext, пакеты для дистрибутивов
