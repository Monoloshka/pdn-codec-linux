#!/usr/bin/env python3
"""Проверка модуля gdk-pixbuf: открывает .pdn так же, как это делают Xviewer, Eye of GNOME и др.
Запуск:  python3 tests/test_loader.py   (нужны python3-gi и gir1.2-gdkpixbuf-2.0; сначала `make`)"""
import os, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..")
MODULE = os.path.join(ROOT, "build", "libpixbufloader-pdn.so")

# временный loaders.cache: наш модуль + стандартные
import shutil
query = subprocess.run(["pkg-config", "--variable=gdk_pixbuf_query_loaders", "gdk-pixbuf-2.0"],
                       capture_output=True, text=True).stdout.strip()
moddir = subprocess.run(["pkg-config", "--variable=gdk_pixbuf_moduledir", "gdk-pixbuf-2.0"],
                        capture_output=True, text=True).stdout.strip()
import glob
mods = [MODULE] + sorted(glob.glob(os.path.join(moddir, "*.so")))
cache = subprocess.run([query] + mods, capture_output=True, text=True).stdout
tmp = tempfile.NamedTemporaryFile("w", suffix=".cache", delete=False)
tmp.write(cache); tmp.close()
os.environ["GDK_PIXBUF_MODULE_FILE"] = tmp.name

# gdk-pixbuf выбирает модуль по MIME-типу из базы shared-mime-info, поэтому тип image/x-paintnet
# должен быть в базе. Регистрируем его во временном XDG_DATA_HOME (системную базу не трогаем).
xdg = tempfile.mkdtemp()
os.makedirs(os.path.join(xdg, "mime", "packages"))
shutil.copy(os.path.join(ROOT, "data", "paintnet.xml"), os.path.join(xdg, "mime", "packages"))
subprocess.run(["update-mime-database", os.path.join(xdg, "mime")], check=True, capture_output=True)
os.environ["XDG_DATA_HOME"] = xdg

import gi
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf, GLib

ok = True
def check(name, cond, extra=""):
    global ok
    ok &= bool(cond)
    print(f"{'OK  ' if cond else 'FAIL'} {name} {extra}")

fmts = {f.get_name(): f for f in GdkPixbuf.Pixbuf.get_formats()}
check("формат 'pdn' зарегистрирован", "pdn" in fmts)
if "pdn" in fmts:
    f = fmts["pdn"]
    check("MIME image/x-paintnet", "image/x-paintnet" in f.get_mime_types(), str(f.get_mime_types()))
    check("расширение .pdn", "pdn" in f.get_extensions(), str(f.get_extensions()))

path = os.path.join(HERE, "data", "Untitled2.pdn")
fi, w, h = GdkPixbuf.Pixbuf.get_file_info(path)
check("get_file_info определяет формат", fi is not None and fi.get_name() == "pdn", f"{w}x{h}")

pb = GdkPixbuf.Pixbuf.new_from_file(path)
check("new_from_file", pb.get_width() == 800 and pb.get_height() == 600, f"{pb.get_width()}x{pb.get_height()} alpha={pb.get_has_alpha()}")

# должен совпасть с CLI-конвертером (тот же декодер, но другой путь выдачи пикселей)
with tempfile.TemporaryDirectory() as d:
    out = os.path.join(d, "o.png")
    subprocess.run([os.path.join(ROOT, "build", "pdn-thumbnailer"), "-s", "0", "--full", path, out], check=True)
    ref = GdkPixbuf.Pixbuf.new_from_file(out)
    check("пиксели совпадают с pdn-thumbnailer", pb.get_pixels() == ref.get_pixels() and pb.get_n_channels() == ref.get_n_channels())

sc = GdkPixbuf.Pixbuf.new_from_file_at_size(path, 128, 128)
check("new_from_file_at_size (миниатюра)", max(sc.get_width(), sc.get_height()) == 128, f"{sc.get_width()}x{sc.get_height()}")

# инкрементальная загрузка маленькими порциями (как в просмотрщиках, читающих поток)
data = open(path, "rb").read()
ld = GdkPixbuf.PixbufLoader()
for i in range(0, len(data), 4096):
    ld.write(data[i:i + 4096])
ld.close()
check("PixbufLoader по кускам по 4 КБ", ld.get_pixbuf().get_width() == 800)

# битый файл -> понятная ошибка, а не падение
try:
    GdkPixbuf.Pixbuf.new_from_file(os.path.join(HERE, "data", "LICENSE-pypdn.txt"))
    check("не-изображение отклоняется", False)
except GLib.Error as e:
    check("не-изображение отклоняется", True)
bad = os.path.join(tempfile.gettempdir(), "trunc.pdn")
open(bad, "wb").write(data[: len(data) // 2])
try:
    GdkPixbuf.Pixbuf.new_from_file(bad)
    check("обрезанный .pdn даёт ошибку", False)
except GLib.Error as e:
    check("обрезанный .pdn даёт ошибку", True, f"({e.message})")

os.unlink(tmp.name)
shutil.rmtree(xdg, ignore_errors=True)
print("\nИТОГ:", "всё хорошо" if ok else "ЕСТЬ ОШИБКИ")
sys.exit(0 if ok else 1)
