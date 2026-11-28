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
# установленный в систему модуль pdn не берём: проверяется именно собранный
mods = [MODULE] + [m for m in sorted(glob.glob(os.path.join(moddir, "*.so"))) if "pdn" not in os.path.basename(m)]
cache = subprocess.run([query] + mods, capture_output=True, text=True).stdout
tmp = tempfile.NamedTemporaryFile("w", suffix=".cache", delete=False)
tmp.write(cache); tmp.close()
os.environ["GDK_PIXBUF_MODULE_FILE"] = tmp.name

# gdk-pixbuf выбирает модуль по MIME-типу из базы shared-mime-info, поэтому тип image/x-paintnet
# должен быть в базе. Регистрируем его во временном XDG_DATA_HOME (системную базу не трогаем).
xdg = tempfile.mkdtemp()
os.makedirs(os.path.join(xdg, "mime", "packages"))
shutil.copy(os.path.join(ROOT, "build", "paintnet.xml"), os.path.join(xdg, "mime", "packages"))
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

# файл .pdn, внутри которого PNG: программы (Xviewer, Thunar/tumbler) выбирают модуль по типу
# из расширения, а модуль pdn передаёт данные модулю PNG
png = open(os.path.join(HERE, "data", "flattenNormalTest.png"), "rb").read()
ld = GdkPixbuf.PixbufLoader.new_with_mime_type("image/x-paintnet")
ld.write(png); ld.close()
check("PNG под именем .pdn открывается", ld.get_pixbuf() is not None and ld.get_pixbuf().get_width() == 800)
ld = GdkPixbuf.PixbufLoader.new_with_mime_type("image/x-paintnet")
ld.set_size(80, 60)
ld.write(png); ld.close()
check("PNG под именем .pdn: миниатюра", ld.get_pixbuf().get_width() == 80)
try:
    ld = GdkPixbuf.PixbufLoader.new_with_mime_type("image/x-paintnet")
    ld.write(b"garbage" * 100); ld.close()
    check("мусор под именем .pdn отклоняется", False)
except GLib.Error:
    check("мусор под именем .pdn отклоняется", True)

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

# ---------- разрешение, как у PNG/JPEG ----------
check("x-dpi / y-dpi после загрузки", pb.get_option("x-dpi") == "96" and pb.get_option("y-dpi") == "96",
      f"{pb.get_option('x-dpi')} x {pb.get_option('y-dpi')}")

# ---------- сохранение (Xviewer по Ctrl+S, кэш обоев Cinnamon/GNOME) ----------
from gi.repository import Gio
check("формат помечен как доступный для записи", fmts["pdn"].is_writable())
check("is_save_option_supported(x-dpi, compression)",
      fmts["pdn"].is_save_option_supported("x-dpi") and fmts["pdn"].is_save_option_supported("compression"))

def same(a, b):
    return (a.get_width(), a.get_height(), a.get_n_channels()) == (b.get_width(), b.get_height(), b.get_n_channels()) \
        and a.get_pixels() == b.get_pixels()

src = GdkPixbuf.Pixbuf.new_from_file(path)
flipped = src.flip(True)                      # «Отразить по горизонтали» в Xviewer
with tempfile.TemporaryDirectory() as d:
    p1 = os.path.join(d, "out.pdn")
    flipped.savev(p1, "pdn", [], [])
    back = GdkPixbuf.Pixbuf.new_from_file(p1)
    check("savev в файл (Ctrl+S)", os.path.getsize(p1) > 1000 and same(back, flipped))

    ok_, buf = flipped.save_to_bufferv("pdn", [], [])
    check("save_to_bufferv (через callback)", ok_ and buf[:4] == b"PDN3")
    ld2 = GdkPixbuf.PixbufLoader(); ld2.write(buf); ld2.close()
    check("записанное читается назад как есть", same(ld2.get_pixbuf(), flipped))

    ms = Gio.MemoryOutputStream.new_resizable()
    flipped.save_to_streamv(ms, "pdn", [], [], None)
    ms.close(None)
    streamed = ms.steal_as_bytes().get_data()
    ld3 = GdkPixbuf.PixbufLoader(); ld3.write(streamed); ld3.close()
    check("save_to_streamv в GIO-поток (как Xviewer)", streamed[:4] == b"PDN3" and same(ld3.get_pixbuf(), flipped))

    rgba = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, True, 8, 37, 19)
    rgba.fill(0x336699cc)
    p2 = os.path.join(d, "alpha.pdn"); rgba.savev(p2, "pdn", [], [])
    back2 = GdkPixbuf.Pixbuf.new_from_file(p2)
    check("RGBA с прозрачностью сохраняется", back2.get_has_alpha() and same(back2, rgba))

    p3 = os.path.join(d, "dpi.pdn")
    rgba.savev(p3, "pdn", ["x-dpi", "y-dpi", "compression"], ["300", "150", "9"])
    b3 = GdkPixbuf.Pixbuf.new_from_file(p3)
    check("сохранение с x-dpi=300, y-dpi=150", (b3.get_option("x-dpi"), b3.get_option("y-dpi")) == ("300", "150"))
    p4 = os.path.join(d, "keep.pdn")
    b3.savev(p4, "pdn", [], [])
    check("разрешение сохраняется при пересохранении без параметров",
          GdkPixbuf.Pixbuf.new_from_file(p4).get_option("x-dpi") == "300")
    try:
        rgba.savev(os.path.join(d, "bad.pdn"), "pdn", ["compression"], ["12"])
        check("неверный compression отклоняется", False)
    except GLib.Error as e:
        check("неверный compression отклоняется", e.matches(GdkPixbuf.PixbufError.quark(), GdkPixbuf.PixbufError.BAD_OPTION), f"({e.message})")

    # gnome-bg.c (обои Cinnamon/GNOME/MATE): кэш уменьшенной копии в том же формате, файл БЕЗ расширения
    fmt = GdkPixbuf.Pixbuf.get_file_info(path)[0].get_name()
    cache = os.path.join(d, "0_1_1920_1080_" + "0123456789abcdef0123456789abcdef")
    src.savev(cache, fmt, [], [])
    check("кэш обоев (файл без расширения): сохранить и прочитать", same(GdkPixbuf.Pixbuf.new_from_file(cache), src), f"формат={fmt}")

os.unlink(tmp.name)
shutil.rmtree(xdg, ignore_errors=True)
print("\nИТОГ:", "всё хорошо" if ok else "ЕСТЬ ОШИБКИ")
sys.exit(0 if ok else 1)
