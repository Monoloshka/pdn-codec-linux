# Обновить кэш загрузчиков gdk-pixbuf и базу MIME после установки пакета.
if [ -x usr/bin/update-mime-database ]; then
  chroot . /usr/bin/update-mime-database /usr/share/mime >/dev/null 2>&1
fi
if [ -x usr/bin/update-gdk-pixbuf-loaders ]; then
  chroot . /usr/bin/update-gdk-pixbuf-loaders >/dev/null 2>&1
elif [ -x usr/bin/gdk-pixbuf-query-loaders ]; then
  chroot . /usr/bin/gdk-pixbuf-query-loaders --update-cache >/dev/null 2>&1
fi
