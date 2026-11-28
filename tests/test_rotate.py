#!/usr/bin/env python3
"""Поворот и отражение многослойного .pdn через gdk-pixbuf - так, как это делает Xviewer:
открыть файл, повернуть картинку (gdk_pixbuf_rotate_simple / flip), сохранить в .pdn.

Слои должны сохраниться (число слоёв в заголовке, сведённая картинка = повёрнутому оригиналу),
после рисования слои остаются, а правки пишутся отдельным верхним слоем «Правки»; если правку так
не записать (ластик до прозрачности), файл пишется одним слоем, и модуль предупреждает об этом.

Запуск:  python3 tests/test_rotate.py [файл.pdn ...]   (сначала `make`; файлы не изменяются,
         работа идёт с копиями во временном каталоге)"""
import glob, os, re, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..")
MODULE = os.path.join(ROOT, "build", "libpixbufloader-pdn.so")

# тот же временный loaders.cache и база MIME, что в test_loader.py (система не трогается)
query = subprocess.run(["pkg-config", "--variable=gdk_pixbuf_query_loaders", "gdk-pixbuf-2.0"],
                       capture_output=True, text=True).stdout.strip()
moddir = subprocess.run(["pkg-config", "--variable=gdk_pixbuf_moduledir", "gdk-pixbuf-2.0"],
                        capture_output=True, text=True).stdout.strip()
mods = [MODULE] + [m for m in sorted(glob.glob(os.path.join(moddir, "*.so"))) if "pdn" not in m]
tmp = tempfile.NamedTemporaryFile("w", suffix=".cache", delete=False)
tmp.write(subprocess.run([query] + mods, capture_output=True, text=True).stdout); tmp.close()
os.environ["GDK_PIXBUF_MODULE_FILE"] = tmp.name
xdg = tempfile.mkdtemp()
os.makedirs(os.path.join(xdg, "mime", "packages"))
shutil.copy(os.path.join(ROOT, "build", "paintnet.xml"), os.path.join(xdg, "mime", "packages"))
subprocess.run(["update-mime-database", os.path.join(xdg, "mime")], check=True, capture_output=True)
os.environ["XDG_DATA_HOME"] = xdg
os.environ["PDN_NO_NOTIFY"] = "1"          # без всплывающих уведомлений во время теста

import gi
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf, GLib

ok = True
def check(name, cond, extra=""):
    global ok
    ok &= bool(cond)
    print(f"{'OK  ' if cond else 'FAIL'} {name} {extra}")

def layers_in(path):
    with open(path, "rb") as f:
        head = f.read(4096)
    m = re.search(rb'layers="(\d+)"', head)
    return int(m.group(1)) if m else 0

def same(a, b):
    """попиксельно, с учётом альфы (у прозрачных пикселей цвет не важен)"""
    if (a.get_width(), a.get_height()) != (b.get_width(), b.get_height()):
        return False
    def rgba(p):
        if not p.get_has_alpha():
            p = p.add_alpha(False, 0, 0, 0)
        return p
    a, b = rgba(a), rgba(b)
    pa, pb = a.get_pixels(), b.get_pixels()
    ra, rb, w = a.get_rowstride(), b.get_rowstride(), a.get_width()
    for y in range(a.get_height()):
        ta, tb = pa[y * ra:y * ra + w * 4], pb[y * rb:y * rb + w * 4]
        if ta != tb:
            for x in range(w):
                ca, cb = ta[x*4:x*4+4], tb[x*4:x*4+4]
                if ca[3] != cb[3] or (ca[3] and ca != cb):
                    return False
    return True

R = GdkPixbuf.PixbufRotation
OPS = [
    ("поворот вправо (90)",  lambda p: p.rotate_simple(R.CLOCKWISE)),
    ("поворот влево (90)",   lambda p: p.rotate_simple(R.COUNTERCLOCKWISE)),
    ("поворот на 180",       lambda p: p.rotate_simple(R.UPSIDEDOWN)),
    ("отражение по горизонтали", lambda p: p.flip(True)),
    ("отражение по вертикали",   lambda p: p.flip(False)),
]

files = sys.argv[1:] or [os.path.join(ROOT, "tests", "data", f) for f in ("Untitled2.pdn", "FlattenBlendTest.pdn")]
work = tempfile.mkdtemp()
for src in files:
    name = os.path.basename(src)
    n = layers_in(src)
    print(f"--- {name}: {n} слоёв")
    for title, op in OPS:
        f = os.path.join(work, "a.pdn")
        shutil.copy(src, f)
        orig = GdkPixbuf.Pixbuf.new_from_file(f)        # как Xviewer: открыть
        rot = op(orig)                                    # повернуть
        rot.savev(f, "pdn", [], [])                       # Ctrl+S: поверх того же файла
        back = GdkPixbuf.Pixbuf.new_from_file(f)
        check(f"{title}: слоёв {layers_in(f)} из {n}", layers_in(f) == n)
        check(f"{title}: картинка = повёрнутый оригинал", same(back, rot))

    # два поворота подряд с сохранением после каждого (как в Xviewer: повернуть, сохранить, ещё раз)
    f = os.path.join(work, "b.pdn")
    shutil.copy(src, f)
    p = GdkPixbuf.Pixbuf.new_from_file(f).rotate_simple(R.CLOCKWISE)
    p.savev(f, "pdn", [], [])
    p = p.rotate_simple(R.CLOCKWISE)
    p.savev(f, "pdn", [], [])
    full = GdkPixbuf.Pixbuf.new_from_file(src).rotate_simple(R.UPSIDEDOWN)
    check("два поворота с сохранением: слои на месте", layers_in(f) == n)
    check("два поворота с сохранением = поворот на 180", same(GdkPixbuf.Pixbuf.new_from_file(f), full))

    # «Сохранить как» под новым именем: тоже со слоями
    g = os.path.join(work, "копия.pdn")
    GdkPixbuf.Pixbuf.new_from_file(src).flip(True).savev(g, "pdn", [], [])
    check("«Сохранить как» в новый файл: слои на месте", layers_in(g) == n)

    # другая правка (закрасили угол, как кистью в Drawing): слои те же + верхний слой «Правки»
    f = os.path.join(work, "c.pdn")
    shutil.copy(src, f)
    code = f"""
import os, gi
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf
p = GdkPixbuf.Pixbuf.new_from_file({f!r}).rotate_simple(GdkPixbuf.PixbufRotation.CLOCKWISE).copy()
p.new_subpixbuf(0, 0, 8, 8).fill(0x123456ff)
p.savev({f!r}, "pdn", [], [])
p.new_subpixbuf(20, 20, 8, 8).fill(0x654321ff)
p.savev({f!r}, "pdn", [], [])          # второе сохранение: тот же слой правок
p.savev({f + '.png'!r}, "png", [], [])
"""
    r = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True,
                       env=dict(os.environ, LANG="ru_RU.UTF-8", LANGUAGE="ru"))
    check("рисование + поворот: слои на месте и один слой правок", layers_in(f) == n + 1, f"(слоёв {layers_in(f)})")
    check("рисование + поворот: картинка как в программе",
          os.path.exists(f + ".png") and same(GdkPixbuf.Pixbuf.new_from_file(f), GdkPixbuf.Pixbuf.new_from_file(f + ".png")))
    check("рисование: сообщение о новом слое", "слое" in r.stderr.lower() or "new layer" in r.stderr.lower(),
          "(" + r.stderr.strip().splitlines()[-1][:110] + ")" if r.stderr.strip() else "(нет сообщения)")

    # ластик по непрозрачному месту: отдельным слоем не записать -> один слой + предупреждение
    f = os.path.join(work, "e.pdn")
    shutil.copy(src, f)
    r = subprocess.run([sys.executable, "-c", f"""
import gi
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf
p = GdkPixbuf.Pixbuf.new_from_file({f!r})
if not p.get_has_alpha(): p = p.add_alpha(False, 0, 0, 0)
p = p.copy()
px = p.get_pixels(); w = p.get_width(); rs = p.get_rowstride()
for i in range(p.get_height() * w):
    if px[(i // w) * rs + (i % w) * 4 + 3] == 255:
        p.new_subpixbuf(i % w, i // w, 1, 1).fill(0); break
p.savev({f!r}, "pdn", [], [])
"""], capture_output=True, text=True, env=dict(os.environ, LANG="ru_RU.UTF-8", LANGUAGE="ru"))
    check("ластик до прозрачности: сохранено одним слоем", layers_in(f) == 1)
    check("ластик до прозрачности: предупреждение о слоях", "объединены" in r.stderr.lower() or "merged" in r.stderr.lower(),
          "(" + r.stderr.strip().splitlines()[-1][:110] + ")" if r.stderr.strip() else "(нет сообщения)")

    # Drawing: открывает через кодек, а сохраняет PNG мимо него; при выходе кодек чинит файл
    f = os.path.join(work, "d.pdn")
    shutil.copy(src, f)
    drawing = f"""
import gi
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf, GLib
GLib.set_prgname("drawing")
p = GdkPixbuf.Pixbuf.new_from_file({f!r})
if not p.get_has_alpha(): p = p.add_alpha(False, 0, 0, 0)
p = p.copy()
p.new_subpixbuf(10, 10, 30, 5).fill(0xff0000ff)
p.savev({f!r}, "png", [], [])                 # как saving_manager.py в Drawing
assert open({f!r}, "rb").read(4) == b"\\x89PNG"
p.savev({f + '.png'!r}, "png", [], [])
"""
    r = subprocess.run([sys.executable, "-c", drawing], capture_output=True, text=True)
    check("Drawing (PNG мимо кодека): после выхода снова .pdn", open(f, "rb").read(4) == b"PDN3", r.stderr.strip()[-120:])
    check("Drawing: слои на месте + слой правок", layers_in(f) == n + 1, f"(слоёв {layers_in(f)})")
    check("Drawing: картинка как в программе",
          same(GdkPixbuf.Pixbuf.new_from_file(f), GdkPixbuf.Pixbuf.new_from_file(f + ".png")))
    # второй сеанс Drawing с тем же файлом: слой «Правки» обновляется, а не добавляется
    r = subprocess.run([sys.executable, "-c", drawing.replace("10, 10, 30, 5", "50, 50, 20, 20")],
                       capture_output=True, text=True)
    check("Drawing, второй сеанс: слоёв не прибавилось", layers_in(f) == n + 1, f"(слоёв {layers_in(f)})")
    check("Drawing, второй сеанс: картинка как в программе",
          same(GdkPixbuf.Pixbuf.new_from_file(f), GdkPixbuf.Pixbuf.new_from_file(f + ".png")))
    # обычная программа, сохранившая PNG под именем .pdn, не трогается
    g = os.path.join(work, "x.pdn")
    shutil.copy(src, g)
    subprocess.run([sys.executable, "-c", drawing.replace('GLib.set_prgname("drawing")', "").replace(f, g)],
                   capture_output=True, text=True)
    check("другая программа: файл не переписывается", open(g, "rb").read(4) == b"\x89PNG")

    # однослойный и посторонний файл: никаких предупреждений
    h = os.path.join(work, "flat.pdn")
    GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, True, 8, 50, 40).savev(h, "pdn", [], [])
    r = subprocess.run([sys.executable, "-c", f"""
import gi
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf
GdkPixbuf.Pixbuf.new_from_file({h!r}).rotate_simple(GdkPixbuf.PixbufRotation.CLOCKWISE).savev({h!r}, "pdn", [], [])
"""], capture_output=True, text=True)
    check("однослойный файл: поворот без предупреждений", r.returncode == 0 and not r.stderr.strip(), r.stderr.strip()[:100])

shutil.rmtree(work)
print("\nИТОГ:", "всё хорошо" if ok else "ЕСТЬ ОШИБКИ")
sys.exit(0 if ok else 1)
