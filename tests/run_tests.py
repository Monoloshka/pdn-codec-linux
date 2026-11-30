#!/usr/bin/env python3
"""
Checks the .pdn decoder on real Paint.NET files.

The reference PNGs and .pdn files come from the pypdn test suite (MIT, see data/LICENSE-pypdn.txt):
the PNGs were exported by Paint.NET itself, so the comparison is against the "real" result.

Run:  python3 tests/run_tests.py   (needs python3, numpy, Pillow and a built build/pdn-thumbnailer)
"""
import os, subprocess, sys, tempfile
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "data")
TOOL = os.path.join(HERE, "..", "build", "pdn-thumbnailer")

def render(pdn, layers=None):
    with tempfile.TemporaryDirectory() as d:
        out = os.path.join(d, "o.png")
        cmd = [TOOL, "-s", "0", "--full"]
        if layers is not None:
            cmd += ["--layers", ",".join(map(str, layers))]
        r = subprocess.run(cmd + [os.path.join(DATA, pdn), out], capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError(r.stderr.strip())
        return np.array(Image.open(out).convert("RGBA")).astype(int)

def ref(png):
    return np.array(Image.open(os.path.join(DATA, png)).convert("RGBA")).astype(int)

results = []
def check(name, pdn, layers, png, atol, rgb_only=False):
    try:
        got, exp = render(pdn, layers), ref(png)
        if got.shape != exp.shape:
            raise AssertionError(f"sizes {got.shape} != {exp.shape}")
        sl = slice(0, 3) if rgb_only else slice(0, 4)
        diff = np.abs(got[:, :, sl] - exp[:, :, sl])
        mx, mean = int(diff.max()), float(diff.mean())
        ok = mx <= atol
        results.append(ok)
        print(f"{'OK  ' if ok else 'FAIL'} {name:<28} max_deviation={mx} (tolerance {atol}), mean={mean:.4f}")
    except Exception as e:
        results.append(False)
        print(f"FAIL {name:<28} {e}")

check("normal: bottom layer",     "Untitled2.pdn", [0],    "flattenNormalTest2.png", 0)
check("normal: two layers",       "Untitled2.pdn", [0, 1], "flattenNormalTest.png",  2)
check("opacity + Additive",       "Untitled3.pdn", [0, 1], "flattenOpacityTest.png", 2)
check("old PDN 3.5 format",      "oldPDN3510.pdn", [0, 1], "oldPDN3510.png",        2, rgb_only=True)

blend = [(1, "Multiply", "flattenMultiplyTest.png"), (2, "Additive", "FlattenAdditiveTest.png"),
         (3, "ColorBurn", "FlattenColorBurnTest.png"), (4, "ColorDodge", "FlattenColorDodgeTest.png"),
         (5, "Reflect", "FlattenReflectTest.png"), (6, "Glow", "FlattenGlowTest.png"),
         (7, "Overlay", "FlattenOverlayTest.png"), (8, "Difference", "FlattenDifferenceTest.png"),
         (9, "Negation", "FlattenNegationTest.png"), (10, "Lighten", "FlattenLightenTest.png"),
         (11, "Darken", "FlattenDarkenTest.png"), (12, "Screen", "FlattenScreenTest.png"),
         (13, "XOR", "FlattenXORTest.png")]
for idx, nm, png in blend:
    check(f"mode {nm}", "FlattenBlendTest.pdn", [0, idx], png, 2)

print()
print(f"Passed {sum(results)} of {len(results)}")
sys.exit(0 if all(results) else 1)
