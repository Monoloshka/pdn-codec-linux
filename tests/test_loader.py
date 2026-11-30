#!/usr/bin/env python3
"""gdk-pixbuf module test: opens .pdn the same way Xviewer, Eye of GNOME and others do.
Run:  python3 tests/test_loader.py   (needs python3-gi and gir1.2-gdkpixbuf-2.0; run `make` first)"""
import os, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..")
MODULE = os.path.join(ROOT, "build", "libpixbufloader-pdn.so")

# temporary loaders.cache: our module + the standard ones
import shutil
query = subprocess.run(["pkg-config", "--variable=gdk_pixbuf_query_loaders", "gdk-pixbuf-2.0"],
                       capture_output=True, text=True).stdout.strip()
moddir = subprocess.run(["pkg-config", "--variable=gdk_pixbuf_moduledir", "gdk-pixbuf-2.0"],
                        capture_output=True, text=True).stdout.strip()
import glob
# skip the pdn module installed in the system: the freshly built one is tested
mods = [MODULE] + [m for m in sorted(glob.glob(os.path.join(moddir, "*.so"))) if "pdn" not in os.path.basename(m)]
cache = subprocess.run([query] + mods, capture_output=True, text=True).stdout
tmp = tempfile.NamedTemporaryFile("w", suffix=".cache", delete=False)
tmp.write(cache); tmp.close()
os.environ["GDK_PIXBUF_MODULE_FILE"] = tmp.name

# gdk-pixbuf picks the module by the MIME type from the shared-mime-info database, so image/x-paintnet
# must be in the database. Register it in a temporary XDG_DATA_HOME (the system database is untouched).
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
check("format 'pdn' registered", "pdn" in fmts)
if "pdn" in fmts:
    f = fmts["pdn"]
    check("MIME image/x-paintnet", "image/x-paintnet" in f.get_mime_types(), str(f.get_mime_types()))
    check(".pdn extension", "pdn" in f.get_extensions(), str(f.get_extensions()))

path = os.path.join(HERE, "data", "Untitled2.pdn")
fi, w, h = GdkPixbuf.Pixbuf.get_file_info(path)
check("get_file_info detects the format", fi is not None and fi.get_name() == "pdn", f"{w}x{h}")

pb = GdkPixbuf.Pixbuf.new_from_file(path)
check("new_from_file", pb.get_width() == 800 and pb.get_height() == 600, f"{pb.get_width()}x{pb.get_height()} alpha={pb.get_has_alpha()}")

# must match the CLI converter (same decoder, different way of delivering pixels)
with tempfile.TemporaryDirectory() as d:
    out = os.path.join(d, "o.png")
    subprocess.run([os.path.join(ROOT, "build", "pdn-thumbnailer"), "-s", "0", "--full", path, out], check=True)
    ref = GdkPixbuf.Pixbuf.new_from_file(out)
    check("pixels match pdn-thumbnailer", pb.get_pixels() == ref.get_pixels() and pb.get_n_channels() == ref.get_n_channels())

sc = GdkPixbuf.Pixbuf.new_from_file_at_size(path, 128, 128)
check("new_from_file_at_size (thumbnail)", max(sc.get_width(), sc.get_height()) == 128, f"{sc.get_width()}x{sc.get_height()}")

# incremental loading in small chunks (like viewers that read a stream)
data = open(path, "rb").read()
ld = GdkPixbuf.PixbufLoader()
for i in range(0, len(data), 4096):
    ld.write(data[i:i + 4096])
ld.close()
check("PixbufLoader in 4 KB chunks", ld.get_pixbuf().get_width() == 800)

# loader signals: viewers draw on area-prepared/area-updated, thumbnails and file properties
# set the size in size-prepared; each must come once, in order, with the right size
def signals(want):
    ld = GdkPixbuf.PixbufLoader()
    ev = []
    def size_prepared(l, w, h):
        ev.append(("size", w, h))
        if want: l.set_size(*want)
    ld.connect("size-prepared", size_prepared)
    ld.connect("area-prepared", lambda l: ev.append(("prepared",)))
    ld.connect("area-updated", lambda l, x, y, w, h: ev.append(("updated", x, y, w, h)))
    ld.connect("closed", lambda l: ev.append(("closed",)))
    try:
        for i in range(0, len(data), 4096):
            ld.write(data[i:i + 4096])
        ld.close()
    except GLib.Error:
        pass                                   # expected for a size of 0x0 (only the size is wanted)
    return ev
ev = signals(None)
check("signals: size, prepared, one full update, closed",
      ev == [("size", 800, 600), ("prepared",), ("updated", 0, 0, 800, 600), ("closed",)], str(ev))
ev = signals((128, 96))
check("signals: a scaled load updates the scaled area",
      ev == [("size", 800, 600), ("prepared",), ("updated", 0, 0, 128, 96), ("closed",)], str(ev))
ev = signals((0, 0))
check("signals: a size-only query draws nothing",
      ev[:1] == [("size", 800, 600)] and not any(e[0] in ("prepared", "updated") for e in ev), str(ev))

# a .pdn file that contains PNG: programs (Xviewer, Thunar/tumbler) pick the module by the type
# from the extension, and the pdn module hands the data over to the PNG module
png = open(os.path.join(HERE, "data", "flattenNormalTest.png"), "rb").read()
ld = GdkPixbuf.PixbufLoader.new_with_mime_type("image/x-paintnet")
ld.write(png); ld.close()
check("PNG named .pdn opens", ld.get_pixbuf() is not None and ld.get_pixbuf().get_width() == 800)
ld = GdkPixbuf.PixbufLoader.new_with_mime_type("image/x-paintnet")
ld.set_size(80, 60)
ld.write(png); ld.close()
check("PNG named .pdn: thumbnail", ld.get_pixbuf().get_width() == 80)
try:
    ld = GdkPixbuf.PixbufLoader.new_with_mime_type("image/x-paintnet")
    ld.write(b"garbage" * 100); ld.close()
    check("garbage named .pdn is rejected", False)
except GLib.Error:
    check("garbage named .pdn is rejected", True)

# broken file -> clear error, not a crash
try:
    GdkPixbuf.Pixbuf.new_from_file(os.path.join(HERE, "data", "LICENSE-pypdn.txt"))
    check("non-image is rejected", False)
except GLib.Error as e:
    check("non-image is rejected", True)
bad = os.path.join(tempfile.gettempdir(), "trunc.pdn")
open(bad, "wb").write(data[: len(data) // 2])
try:
    GdkPixbuf.Pixbuf.new_from_file(bad)
    check("truncated .pdn gives an error", False)
except GLib.Error as e:
    check("truncated .pdn gives an error", True, f"({e.message})")

# ---------- resolution, like PNG/JPEG ----------
check("x-dpi / y-dpi after loading", pb.get_option("x-dpi") == "96" and pb.get_option("y-dpi") == "96",
      f"{pb.get_option('x-dpi')} x {pb.get_option('y-dpi')}")

# ---------- saving (Xviewer Ctrl+S, Cinnamon/GNOME wallpaper cache) ----------
from gi.repository import Gio
check("format is marked as writable", fmts["pdn"].is_writable())
check("is_save_option_supported(x-dpi, compression)",
      fmts["pdn"].is_save_option_supported("x-dpi") and fmts["pdn"].is_save_option_supported("compression"))

def same(a, b):
    return (a.get_width(), a.get_height(), a.get_n_channels()) == (b.get_width(), b.get_height(), b.get_n_channels()) \
        and a.get_pixels() == b.get_pixels()

src = GdkPixbuf.Pixbuf.new_from_file(path)
flipped = src.flip(True)                      # "Flip Horizontal" in Xviewer
with tempfile.TemporaryDirectory() as d:
    p1 = os.path.join(d, "out.pdn")
    flipped.savev(p1, "pdn", [], [])
    back = GdkPixbuf.Pixbuf.new_from_file(p1)
    check("savev to a file (Ctrl+S)", os.path.getsize(p1) > 1000 and same(back, flipped))

    ok_, buf = flipped.save_to_bufferv("pdn", [], [])
    check("save_to_bufferv (through a callback)", ok_ and buf[:4] == b"PDN3")
    ld2 = GdkPixbuf.PixbufLoader(); ld2.write(buf); ld2.close()
    check("written data reads back as is", same(ld2.get_pixbuf(), flipped))

    ms = Gio.MemoryOutputStream.new_resizable()
    flipped.save_to_streamv(ms, "pdn", [], [], None)
    ms.close(None)
    streamed = ms.steal_as_bytes().get_data()
    ld3 = GdkPixbuf.PixbufLoader(); ld3.write(streamed); ld3.close()
    check("save_to_streamv to a GIO stream (like Xviewer)", streamed[:4] == b"PDN3" and same(ld3.get_pixbuf(), flipped))

    rgba = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, True, 8, 37, 19)
    rgba.fill(0x336699cc)
    p2 = os.path.join(d, "alpha.pdn"); rgba.savev(p2, "pdn", [], [])
    back2 = GdkPixbuf.Pixbuf.new_from_file(p2)
    check("RGBA with transparency is saved", back2.get_has_alpha() and same(back2, rgba))

    p3 = os.path.join(d, "dpi.pdn")
    rgba.savev(p3, "pdn", ["x-dpi", "y-dpi", "compression"], ["300", "150", "9"])
    b3 = GdkPixbuf.Pixbuf.new_from_file(p3)
    check("saving with x-dpi=300, y-dpi=150", (b3.get_option("x-dpi"), b3.get_option("y-dpi")) == ("300", "150"))
    p4 = os.path.join(d, "keep.pdn")
    b3.savev(p4, "pdn", [], [])
    check("resolution is kept when re-saving without options",
          GdkPixbuf.Pixbuf.new_from_file(p4).get_option("x-dpi") == "300")
    try:
        rgba.savev(os.path.join(d, "bad.pdn"), "pdn", ["compression"], ["12"])
        check("invalid compression is rejected", False)
    except GLib.Error as e:
        check("invalid compression is rejected", e.matches(GdkPixbuf.PixbufError.quark(), GdkPixbuf.PixbufError.BAD_OPTION), f"({e.message})")

    # gnome-bg.c (Cinnamon/GNOME/MATE wallpapers): downscaled copy cache in the same format, file WITHOUT an extension
    fmt = GdkPixbuf.Pixbuf.get_file_info(path)[0].get_name()
    cache = os.path.join(d, "0_1_1920_1080_" + "0123456789abcdef0123456789abcdef")
    src.savev(cache, fmt, [], [])
    check("wallpaper cache (file without extension): save and read", same(GdkPixbuf.Pixbuf.new_from_file(cache), src), f"format={fmt}")

# ---------- a .pdn holding another format: only common formats are handed over ----------
def load_as_pdn(data):
    ld = GdkPixbuf.PixbufLoader.new_with_mime_type("image/x-paintnet")
    try:
        ld.write(data)
        ld.close()
        return ld.get_pixbuf()
    except GLib.Error:
        return None

XPM = b'/* XPM */\nstatic char *x[] = {"2 2 1 1", "a c #ff0000", "aa", "aa"};\n'
small = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, False, 8, 4, 3)
small.fill(0x3366ccff)
with tempfile.TemporaryDirectory() as d:
    for fmt in ("png", "jpeg"):
        p = os.path.join(d, "x." + fmt)
        small.savev(p, fmt, [], [])
        pb = load_as_pdn(open(p, "rb").read())
        check(f".pdn with {fmt.upper()} inside opens", pb is not None and pb.get_width() == 4)
    check(".pdn with another format inside (XPM) is not handed to other loaders", load_as_pdn(XPM) is None)

    thumb = os.path.join(ROOT, "build", "pdn-thumbnailer")
    for name, data, want in (("png.pdn", open(os.path.join(d, "x.png"), "rb").read(), 0), ("xpm.pdn", XPM, 1)):
        p = os.path.join(d, name)
        open(p, "wb").write(data)
        r = subprocess.run([thumb, "-s", "128", p, os.path.join(d, name + ".png")], capture_output=True)
        check(f"thumbnailer: {name} " + ("gives a thumbnail" if want == 0 else "is rejected"), r.returncode == want)

# ---------- crafted header values: only hints, the real size comes from the document ----------
def with_header(src, frm, to):
    n = src[4] | src[5] << 8 | src[6] << 16
    xml = src[7:7 + n]
    assert xml.startswith(frm)
    nxml = to + xml[len(frm):]
    return b"PDN3" + len(nxml).to_bytes(3, "little") + nxml + src[7 + n:]

orig = open(os.path.join(ROOT, "tests", "data", "Untitled2.pdn"), "rb").read()
FROM = b'<pdnImage width="800" height="600" layers="2"'
headers = [b'<pdnImage width="0" height="1080" layers="2"', b'<pdnImage width="-0" height="1080" layers="2"',
           b'<pdnImage width="-1" height="1080" layers="2"', b'<pdnImage width="" height="1080" layers="2"',
           b'<pdnImage width="" height="" layers=""', b'<pdnImage layers="2"', b'<pdnImage',
           b'<pdnImage width="abc" height="1e9" layers="-5"', b'<pdnImage width="4294967296" height="600" layers="2"',
           b'<pdnImage width="1" height="1" layers="2"',              # lies, but valid numbers
           b'<pdnImage width="65535" height="65535" layers="2"',      # lies: huge
           b'<pdnImage width="65536" height="600" layers="2147483647"',
           b'<pdnImage height="600" width="800" layers="2"', b'<pdnImage layers="2" height="1080" width="0"',
           b'<pdnImage height="" width=""', b'<pdnImage note=\'width="5"\' layers="2"',
           b'<pdnImage layers="2"><x width="5" height="6"/']
bad_full = []; bad_scaled = []; bad_thumb = []; bad_info = []
with tempfile.TemporaryDirectory() as d:
    for i, hdr in enumerate(headers):
        p = os.path.join(d, f"h{i}.pdn")
        open(p, "wb").write(with_header(orig, FROM, hdr))
        try:
            pb = GdkPixbuf.Pixbuf.new_from_file(p)
            if (pb.get_width(), pb.get_height()) != (800, 600): bad_full.append(hdr)
        except GLib.Error as e:
            bad_full.append(hdr + b" " + e.message.encode())
        try:   # "Properties" and wallpaper lists: size only; must not crash, any answer is fine
            GdkPixbuf.Pixbuf.get_file_info(p)
        except Exception as e:
            bad_info.append(hdr)
        try:   # thumbnail-like load at a requested size
            pb = GdkPixbuf.Pixbuf.new_from_file_at_size(p, 128, 128)
            if max(pb.get_width(), pb.get_height()) != 128: bad_scaled.append(hdr)
        except GLib.Error as e:
            bad_scaled.append(hdr + b" " + e.message.encode())
        r = subprocess.run([os.path.join(ROOT, "build", "pdn-thumbnailer"), "-s", "128", p, p + ".png"], capture_output=True)
        if r.returncode != 0: bad_thumb.append(hdr)
check("crafted header values: full load gives the real 800x600 picture", not bad_full, b"; ".join(bad_full).decode())
check("crafted header values: size query does not crash", not bad_info, b"; ".join(bad_info).decode())
check("crafted header values: load at 128 px works", not bad_scaled, b"; ".join(bad_scaled).decode())
check("crafted header values: thumbnailer works", not bad_thumb, b"; ".join(bad_thumb).decode())

os.unlink(tmp.name)
shutil.rmtree(xdg, ignore_errors=True)
print("\nRESULT:", "all good" if ok else "THERE ARE ERRORS")
sys.exit(0 if ok else 1)
