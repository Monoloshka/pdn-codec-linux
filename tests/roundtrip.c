// SPDX-License-Identifier: Zlib
/* Round trip: pdn_encode -> pdn_decode must return the same pixels and the same resolution. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/pdn.h"

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }

static int run(uint32_t w, uint32_t h, int mode, double dpi, int level)
{
    size_t n = (size_t)w * h * 4;
    uint8_t *px = malloc(n);
    for (size_t i = 0; i < n; i += 4) {
        uint32_t r = rnd();
        px[i] = (uint8_t)r; px[i + 1] = (uint8_t)(r >> 8); px[i + 2] = (uint8_t)(r >> 16);
        if (mode == 0) px[i + 3] = 255;                    /* no transparency */
        else if (mode == 1) px[i + 3] = (uint8_t)rnd();    /* any transparency */
        else px[i + 3] = (i / 4) % 7 == 0 ? 0 : 255;       /* holes */
    }
    PdnEncodeOptions o = PDN_ENCODE_OPTIONS_INIT;
    o.dpi_x = o.dpi_y = dpi;
    o.compression = level;
    uint8_t *file; size_t len; char err[200];
    if (pdn_encode(px, w, h, &o, &file, &len, err, sizeof err) != PDN_OK) { printf("FAIL encode %ux%u: %s\n", w, h, err); return 1; }
    PdnImage img;
    PdnStatus st = pdn_decode(file, len, &img, err, sizeof err);
    int bad = 0;
    double want = dpi > 0 ? dpi : 96;
    if (st != PDN_OK) { printf("FAIL decode %ux%u mode%d: %s\n", w, h, mode, err); bad = 1; }
    else {
        if (img.width != w || img.height != h || img.n_layers != 1) bad = 1;
        else if (fabs(img.dpi_x - want) > 0.01 || fabs(img.dpi_y - want) > 0.01) {
            printf("FAIL dpi %g != %g\n", img.dpi_x, want); bad = 1;
        } else {
            for (size_t i = 0; i < n; i += 4) {
                /* a fully transparent pixel has no visible colour: compare only alpha */
                size_t cmp = px[i + 3] == 0 ? 0 : 3;
                if (img.rgba[i + 3] != px[i + 3] || memcmp(px + i, img.rgba + i, cmp) != 0) { bad = 1; break; }
            }
        }
        if (bad) printf("FAIL mismatch %ux%u mode%d\n", w, h, mode);
        else printf("OK   %5ux%-5u mode%d dpi=%-6g level=%2d %8zu bytes\n", w, h, mode, img.dpi_x, level, len);
        pdn_image_free(&img);
    }
    free(px); free(file);
    return bad;
}

int main(void)
{
    int bad = 0;
    uint32_t sizes[][2] = { {1,1}, {2,3}, {17,5}, {256,256}, {257,255}, {300,300}, {512,129}, {1000,333}, {4,17500} };
    double dpis[] = { 0, 72, 300, 150.5 };
    int levels[] = { -1, 0, 1, 9 };
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++)
        for (int m = 0; m < 3; m++) bad += run(sizes[i][0], sizes[i][1], m, dpis[(i + m) % 4], levels[(i * 3 + m) % 4]);
    printf("\n%s\n", bad ? "THERE ARE ERRORS" : "all good");
    return bad != 0;
}
