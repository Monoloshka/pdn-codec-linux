#!/usr/bin/env python3
# SPDX-License-Identifier: Zlib
"""Rotating and flipping a multi-layer .pdn through gdk-pixbuf, the way Xviewer does it:
open the file, rotate the picture (gdk_pixbuf_rotate_simple / flip), save to .pdn.

The layers must be kept (layer count in the header, flattened picture = rotated original);
after drawing the layers stay and the edits go to a separate top layer "Edits"; if an edit cannot be
stored that way (erasing to transparency), the file is written as one layer and the module warns about it.

Run:  python3 tests/test_rotate.py [file.pdn ...]   (run `make` first; the files are not modified,
       the test works on copies in a temporary directory)"""
import glob, os, re, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..")
MODULE = os.path.join(ROOT, "build", "libpixbufloader-pdn.so")

# the same temporary loaders.cache and MIME database as in test_loader.py (the system is untouched)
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
os.environ["PDN_NO_NOTIFY"] = "1"          # no pop-up notifications during the test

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
    """pixel by pixel, taking alpha into account (colour of transparent pixels does not matter)"""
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
    ("rotate right (90)",    lambda p: p.rotate_simple(R.CLOCKWISE)),
    ("rotate left (90)",     lambda p: p.rotate_simple(R.COUNTERCLOCKWISE)),
    ("rotate 180",           lambda p: p.rotate_simple(R.UPSIDEDOWN)),
    ("flip horizontally",    lambda p: p.flip(True)),
    ("flip vertically",      lambda p: p.flip(False)),
]

files = sys.argv[1:] or [os.path.join(ROOT, "tests", "data", f) for f in ("Untitled2.pdn", "FlattenBlendTest.pdn")]
work = tempfile.mkdtemp()
for src in files:
    name = os.path.basename(src)
    n = layers_in(src)
    print(f"--- {name}: {n} layers")
    for title, op in OPS:
        f = os.path.join(work, "a.pdn")
        shutil.copy(src, f)
        orig = GdkPixbuf.Pixbuf.new_from_file(f)        # like Xviewer: open
        rot = op(orig)                                    # rotate
        rot.savev(f, "pdn", [], [])                       # Ctrl+S: over the same file
        back = GdkPixbuf.Pixbuf.new_from_file(f)
        check(f"{title}: {layers_in(f)} of {n} layers", layers_in(f) == n)
        check(f"{title}: picture = rotated original", same(back, rot))

    # two rotations in a row, saving after each (like in Xviewer: rotate, save, again)
    f = os.path.join(work, "b.pdn")
    shutil.copy(src, f)
    p = GdkPixbuf.Pixbuf.new_from_file(f).rotate_simple(R.CLOCKWISE)
    p.savev(f, "pdn", [], [])
    p = p.rotate_simple(R.CLOCKWISE)
    p.savev(f, "pdn", [], [])
    full = GdkPixbuf.Pixbuf.new_from_file(src).rotate_simple(R.UPSIDEDOWN)
    check("two rotations with saving: layers intact", layers_in(f) == n)
    check("two rotations with saving = 180-degree rotation", same(GdkPixbuf.Pixbuf.new_from_file(f), full))

    # "Save As" under a new name: also with layers
    g = os.path.join(work, "copy.pdn")
    GdkPixbuf.Pixbuf.new_from_file(src).flip(True).savev(g, "pdn", [], [])
    check("\"Save As\" to a new file: layers intact", layers_in(g) == n)

    # another edit (painted a corner, like a brush in Drawing): same layers + a top "Edits" layer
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
p.savev({f!r}, "pdn", [], [])          # second save: same edits layer
p.savev({f + '.png'!r}, "png", [], [])
"""
    r = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True,
                       env=dict(os.environ, LANGUAGE="en"))
    check("drawing + rotation: layers intact and one edits layer", layers_in(f) == n + 1, f"({layers_in(f)} layers)")
    check("drawing + rotation: picture as in the program",
          os.path.exists(f + ".png") and same(GdkPixbuf.Pixbuf.new_from_file(f), GdkPixbuf.Pixbuf.new_from_file(f + ".png")))
    check("drawing: message about the new layer", "new layer" in r.stderr.lower(),
          "(" + r.stderr.strip().splitlines()[-1][:110] + ")" if r.stderr.strip() else "(no message)")

    # eraser on an opaque area: cannot be stored as a separate layer -> one layer + warning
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
"""], capture_output=True, text=True, env=dict(os.environ, LANGUAGE="en"))
    check("erasing to transparency: saved as one layer", layers_in(f) == 1)
    check("erasing to transparency: warning about layers", "merged" in r.stderr.lower(),
          "(" + r.stderr.strip().splitlines()[-1][:110] + ")" if r.stderr.strip() else "(no message)")

    # Drawing: opens through the loader but saves PNG bypassing it; on exit the loader repairs the file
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
p.savev({f!r}, "png", [], [])                 # like saving_manager.py in Drawing
assert open({f!r}, "rb").read(4) == b"\\x89PNG"
p.savev({f + '.png'!r}, "png", [], [])
"""
    r = subprocess.run([sys.executable, "-c", drawing], capture_output=True, text=True)
    check("Drawing (PNG bypassing the loader): .pdn again after exit", open(f, "rb").read(4) == b"PDN3", r.stderr.strip()[-120:])
    check("Drawing: layers intact + edits layer", layers_in(f) == n + 1, f"({layers_in(f)} layers)")
    check("Drawing: picture as in the program",
          same(GdkPixbuf.Pixbuf.new_from_file(f), GdkPixbuf.Pixbuf.new_from_file(f + ".png")))
    # second Drawing session with the same file: the "Edits" layer is updated, not added
    r = subprocess.run([sys.executable, "-c", drawing.replace("10, 10, 30, 5", "50, 50, 20, 20")],
                       capture_output=True, text=True)
    check("Drawing, second session: no extra layers", layers_in(f) == n + 1, f"({layers_in(f)} layers)")
    check("Drawing, second session: picture as in the program",
          same(GdkPixbuf.Pixbuf.new_from_file(f), GdkPixbuf.Pixbuf.new_from_file(f + ".png")))
    # a regular program that saved PNG under a .pdn name is left alone
    g = os.path.join(work, "x.pdn")
    shutil.copy(src, g)
    subprocess.run([sys.executable, "-c", drawing.replace('GLib.set_prgname("drawing")', "").replace(f, g)],
                   capture_output=True, text=True)
    check("another program: the file is not rewritten", open(g, "rb").read(4) == b"\x89PNG")

    # single-layer and unrelated files: no warnings
    h = os.path.join(work, "flat.pdn")
    GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, True, 8, 50, 40).savev(h, "pdn", [], [])
    r = subprocess.run([sys.executable, "-c", f"""
import gi
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf
GdkPixbuf.Pixbuf.new_from_file({h!r}).rotate_simple(GdkPixbuf.PixbufRotation.CLOCKWISE).savev({h!r}, "pdn", [], [])
"""], capture_output=True, text=True)
    check("single-layer file: rotation without warnings", r.returncode == 0 and not r.stderr.strip(), r.stderr.strip()[:100])

shutil.rmtree(work)
print("\nRESULT:", "all good" if ok else "THERE ARE ERRORS")
sys.exit(0 if ok else 1)
