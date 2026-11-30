# SPDX-License-Identifier: Zlib
"""Cinnamon wallpaper test: the real cs_backgrounds.py code and the real libcinnamon-desktop (CinnamonDesktop.BG).

Optional test; needs pdn-pixbuf installed (package or make install), a virtual X server and:
    sudo apt install xvfb gir1.2-cinnamondesktop-3.0 python3-gi-cairo python3-numpy python3-pil
    curl -LO https://raw.githubusercontent.com/linuxmint/cinnamon/master/files/usr/share/cinnamon/cinnamon-settings/modules/cs_backgrounds.py
    xvfb-run -a -s "-screen 0 1920x1080x24" python3 tests/test_cinnamon.py cs_backgrounds.py file.pdn same_picture.png
The cs_backgrounds.py code is run verbatim (only the format selection functions), so the test downloads it
instead of keeping a copy.
"""
import sys, re, os, functools
import gi
gi.require_version('GdkPixbuf', '2.0'); gi.require_version('Gtk', '3.0'); gi.require_version('Gdk', '3.0')
gi.require_version('CinnamonDesktop', '3.0'); gi.require_version('CDesktopEnums', '3.0')
from gi.repository import GdkPixbuf, Gio, GLib, Gtk, Gdk, CinnamonDesktop, CDesktopEnums
import cairo
from PIL import Image
import numpy as np

cs_src, pdn, ref_png = sys.argv[1], sys.argv[2], sys.argv[3]
ok_all = True
def check(name, cond, extra=""):
    global ok_all
    ok_all &= bool(cond)
    print(f"{'OK  ' if cond else 'FAIL'} {name} {extra}")

# 1. Verbatim: the format selection functions from cinnamon-settings (the "Backgrounds" module)
src = open(cs_src, encoding='utf8').read()
start = src.index("@cache\ndef _pil_mime_types")
end = src.index("class PixCache")
ns = {"cache": functools.cache, "Image": Image, "GdkPixbuf": GdkPixbuf, "Gio": Gio, "GLib": GLib}
exec(src[start:end], ns)
mime = ns["get_mime_type"](pdn)
check("cs_backgrounds: MIME type of the file", mime == "image/x-paintnet", mime)
check("cs_backgrounds: type in decodable_mime_types() (the file gets into the wallpaper list)", mime in ns["decodable_mime_types"]())
check("cs_backgrounds: decoded through gdk-pixbuf (PIL does not know .pdn)", mime in ns["gdk_pixbuf_only_mime_types"]())
# the PixCache.get_pix branch for gdk-pixbuf-only types, verbatim from their code
tmp_pix = GdkPixbuf.Pixbuf.new_from_file(pdn)
mode = "RGBA" if tmp_pix.props.has_alpha else "RGB"
img = Image.frombytes(mode, (tmp_pix.props.width, tmp_pix.props.height),
                      tmp_pix.read_pixel_bytes().get_data(), "raw", mode, tmp_pix.props.rowstride)
ref = Image.open(ref_png).convert(mode)
diff = int(np.abs(np.asarray(img).astype(int) - np.asarray(ref).astype(int)).max())
check("cs_backgrounds: the thumbnail in the list matches the picture", diff <= 2, f"max deviation {diff}")

# 2. libcinnamon-desktop: what draws the desktop background
Gtk.init([])
screen = Gdk.Screen.get_default()
bg = CinnamonDesktop.BG()
bg.set_placement(CDesktopEnums.BackgroundStyle.ZOOM)      # like picture-options='zoom' in the settings
bg.set_filename(pdn)
factory = CinnamonDesktop.DesktopThumbnailFactory.new(CinnamonDesktop.DesktopThumbnailSize.NORMAL)
dest = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, False, 8, 800, 600)
dest.fill(0x000000ff)
bg.draw(dest, screen, False)
d = np.asarray(Image.frombytes("RGB", (800, 600), dest.read_pixel_bytes().get_data(), "raw", "RGB",
               dest.get_rowstride())).astype(int)
check("BG.draw into an 800x600 picture", d.std() > 20, f"spread {d.std():.1f}")
pbg = CinnamonDesktop.BG(); pbg.set_placement(CDesktopEnums.BackgroundStyle.ZOOM); pbg.set_filename(ref_png)
dp = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, False, 8, 800, 600); dp.fill(0x000000ff); pbg.draw(dp, screen, False)
dpa = np.asarray(Image.frombytes("RGB", (800, 600), dp.read_pixel_bytes().get_data(), "raw", "RGB", dp.get_rowstride())).astype(int)
check("BG.draw: .pdn looks the same as the same picture in .png", int(np.abs(d - dpa).max()) <= 3, f"max deviation {int(np.abs(d - dpa).max())}")
th = bg.create_thumbnail(factory, screen, 200, 200)
check("BG.create_thumbnail (preview in the settings)", th is not None and th.get_width() == 200,
      "" if th is None else f"{th.get_width()}x{th.get_height()}")
if th is not None:
    t = np.asarray(Image.frombytes("RGBA" if th.get_has_alpha() else "RGB", (th.get_width(), th.get_height()),
                   th.read_pixel_bytes().get_data(), "raw", "RGBA" if th.get_has_alpha() else "RGB",
                   th.get_rowstride()).convert("RGB")).astype(int)
    r = np.asarray(ref.convert("RGB").resize((200, 200), Image.BILINEAR)).astype(int)
    check("BG.create_thumbnail: it is the same picture, not an empty background", float(np.abs(t - r).mean()) < 12,
          f"mean deviation {float(np.abs(t - r).mean()):.2f}")
win = Gdk.get_default_root_window()
surf = bg.create_surface(win, 1920, 1080, True)
check("BG.create_surface 1920x1080 (the desktop background itself)", surf is not None)
if surf is not None:
    pb = Gdk.pixbuf_get_from_surface(surf, 0, 0, 1920, 1080)
    a = np.asarray(Image.frombytes("RGB", (1920, 1080), pb.read_pixel_bytes().get_data(), "raw", "RGB",
                   pb.get_rowstride())).astype(int)
    check("background is not a flat colour (the picture is drawn)", a.std() > 20, f"spread {a.std():.1f}")
    Image.fromarray(a.astype(np.uint8)).save(os.path.join(os.path.dirname(__file__), "desktop.png"))

# the downscaled copy cache that gnome-bg.c writes to ~/.cache/wallpaper in the source format
cache = os.path.join(GLib.get_user_cache_dir(), "wallpaper")
files = os.listdir(cache) if os.path.isdir(cache) else []
print("     ~/.cache/wallpaper:", files)
print("\nRESULT:", "all good" if ok_all else "THERE ARE ERRORS")
sys.exit(0 if ok_all else 1)
