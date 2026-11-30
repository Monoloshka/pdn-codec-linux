// SPDX-License-Identifier: Zlib
/* Regression tests for crafted (malicious) files: each input sits in a buffer of exactly its own size,
 * so with -fsanitize=address any read past the end fails the test. Run: make check / make check-c. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/pdn.h"
#include "../src/pdn_keep.h"

static int fails;

static void check(const char *name, int cond)
{
    printf("%s  %s\n", cond ? "OK  " : "FAIL", name);
    if (!cond) fails++;
}

/* "PDN3" + 3-byte little-endian XML length + XML, in an exact-size heap buffer. */
static uint8_t *make_pdn(const char *xml, const char *tail, size_t *n)
{
    size_t xl = strlen(xml), tl = tail ? strlen(tail) : 0;
    *n = 7 + xl + tl;
    uint8_t *d = malloc(*n);
    memcpy(d, "PDN3", 4);
    d[4] = (uint8_t)xl; d[5] = (uint8_t)(xl >> 8); d[6] = (uint8_t)(xl >> 16);
    memcpy(d + 7, xml, xl);
    if (tl) memcpy(d + 7 + xl, tail, tl);
    return d;
}

/* A real file with the attributes at the start of its XML header replaced: `from` -> `to`.
 * The header length is fixed up; the document data after it stays untouched. */
static uint8_t *rewrite_header(const uint8_t *src, size_t n, const char *from, const char *to, size_t *out_n)
{
    size_t xl = (size_t)src[4] | ((size_t)src[5] << 8) | ((size_t)src[6] << 16);
    size_t fl = strlen(from), tl = strlen(to);
    if (xl < fl || memcmp(src + 7, from, fl) != 0) return NULL;
    size_t nxl = xl - fl + tl;
    *out_n = n - fl + tl;
    uint8_t *d = malloc(*out_n);
    memcpy(d, "PDN3", 4);
    d[4] = (uint8_t)nxl; d[5] = (uint8_t)(nxl >> 8); d[6] = (uint8_t)(nxl >> 16);
    memcpy(d + 7, to, tl);
    memcpy(d + 7 + tl, src + 7 + fl, n - 7 - fl);
    return d;
}

/* Header values are only hints (the real size and layers come from the document data):
 * whatever they say, decoding must give the same picture and nothing may misbehave. */
static void crafted_headers(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); fails++; return; }
    fseek(f, 0, SEEK_END); long fn = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *src = malloc((size_t)fn);
    if (fread(src, 1, (size_t)fn, f) != (size_t)fn) { fclose(f); fails++; return; }
    fclose(f);

    char err[256];
    PdnImage ref;
    if (pdn_decode(src, (size_t)fn, &ref, err, sizeof err) != PDN_OK) { check("reference file decodes", 0); return; }
    /* "an edit" of the picture, for saving with an "Edits" layer */
    uint8_t *edit = malloc((size_t)ref.width * ref.height * 4);
    memcpy(edit, ref.rgba, (size_t)ref.width * ref.height * 4);
    for (uint32_t y = 100; y < 120; y++)          /* an opaque green square in the middle */
        for (uint32_t x = 100; x < 120; x++) {
            uint8_t *px = edit + ((size_t)y * ref.width + x) * 4;
            px[0] = 0; px[1] = 200; px[2] = 0; px[3] = 255;
        }

    enum { NA = 12345 };   /* attribute missing or not recognised: the output is left untouched */
    static const char from[] = "<pdnImage width=\"800\" height=\"600\" layers=\"2\"";
    static const struct { const char *to; uint32_t w, h; int layers; } v[] = {
        { from,                                                          800,  600,  2 },
        { "<pdnImage width=\"0\" height=\"1080\" layers=\"2\"",           0,    1080, 2 },
        { "<pdnImage width=\"-0\" height=\"1080\" layers=\"2\"",          0,    1080, 2 },
        { "<pdnImage width=\"-1\" height=\"1080\" layers=\"2\"",          0,    1080, 2 },
        { "<pdnImage width=\"\" height=\"1080\" layers=\"2\"",            0,    1080, 2 },
        { "<pdnImage width=\"\" height=\"\" layers=\"\"",                 0,    0,    0 },
        { "<pdnImage layers=\"2\"",                                       NA,   NA,   2 },
        { "<pdnImage",                                                    NA,   NA,   NA },
        { "<pdnImage width=\"abc\" height=\"6x0\" layers=\"two\"",        0,    6,    0 },
        { "<pdnImage width=\"+800\" height=\"0x258\" layers=\"2\"",       0,    0,    2 },
        { "<pdnImage width=\" 800\" height=\"600px\" layers=\"2\"",       800,  600,  2 },
        { "<pdnImage width=\"1e3\" height=\"600.9\" layers=\"2.5\"",      1,    600,  2 },
        { "<pdnImage width=\"4294967296\" height=\"4294967297\" layers=\"2\"", UINT32_MAX, UINT32_MAX, 2 },
        { "<pdnImage width=\"1\" height=\"1\" layers=\"2147483647\"",     1,    1,    INT32_MAX },
        { "<pdnImage width=\"65536\" height=\"600\" layers=\"0\"",        65536, 600, 0 },
        { "<pdnImage width=\"800\" height=\"600\" layers=\"-1\"",         800,  600,  0 },
        { "<pdnImage width='800' height='600' layers='2'",                NA,   NA,   NA },
        { "<pdnImage width = \"800\" height = \"600\" layers = \"2\"",    NA,   NA,   NA },
        { "<pdnImage xwidth=\"9\" width=\"800\" height=\"600\" layers=\"2\"", 800, 600, 2 },
        { "<pdnImage width=\"7\" width=\"800\" height=\"600\" layers=\"2\"", 7,  600,  2 },
        /* attribute order does not matter */
        { "<pdnImage height=\"600\" width=\"800\" layers=\"2\"",          800,  600,  2 },
        { "<pdnImage layers=\"2\" height=\"1080\" width=\"0\"",           0,    1080, 2 },
        { "<pdnImage height=\"\" width=\"\"",                             0,    0,    NA },
        /* a name inside another attribute's value, or in an inner tag, is not the image's attribute */
        { "<pdnImage note='width=\"5\"' height=\"600\" width=\"800\" layers=\"2\"", 800, 600, 2 },
        { "<pdnImage note='a width=\"5\" height=\"6\"' layers=\"2\"",     NA,   NA,   2 },
        { "<pdnImage layers=\"2\"><x width=\"5\" height=\"6\"/",          NA,   NA,   2 },
    };
    int all_same = 1, all_hdr = 1, all_keep = 1;
    for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) {
        size_t n;
        uint8_t *d = rewrite_header(src, (size_t)fn, from, v[i].to, &n);
        if (!d) { printf("FAIL  cannot build variant %zu\n", i); fails++; continue; }
        uint32_t w = 12345, h = 12345;
        int layers = 12345;
        if (pdn_header_info(d, n, &w, &h, &layers) != PDN_OK) w = h = 99999;
        /* attributes that are missing leave the output untouched */
        uint32_t ew = v[i].w, eh = v[i].h;
        int el = v[i].layers;
        if (w != ew || h != eh || layers != el) {
            printf("      header %-60s -> %u x %u, %d layers (expected %u x %u, %d)\n", v[i].to, w, h, layers, ew, eh, el);
            all_hdr = 0;
        }
        PdnImage img;
        if (pdn_decode(d, n, &img, err, sizeof err) != PDN_OK || img.width != ref.width || img.height != ref.height ||
            memcmp(img.rgba, ref.rgba, (size_t)ref.width * ref.height * 4) != 0) {
            printf("      decode %-60s differs (%s)\n", v[i].to, err);
            all_same = 0;
        } else {
            pdn_image_free(&img);
        }
        uint8_t *png = NULL;
        size_t pl;
        if (pdn_embedded_thumbnail(d, n, &png, &pl) == PDN_OK) free(png);
        PdnEncodeOptions opts = PDN_ENCODE_OPTIONS_INIT;
        uint8_t *out = NULL;
        size_t out_len = 0;
        int nl = 0;
        PdnKeepResult kr = pdn_keep_encode_against(d, n, edit, ref.width, ref.height, &opts, "Edits", &out, &out_len, &nl);
        /* the edit must be kept as a layer whenever the header admits 2..huge layers;
           a header claiming fewer than 2 layers is treated as a single-layer file */
        if (el >= 2 && el != 12345 && el < INT32_MAX && kr != PDN_KEEP_SAVED_EDITS) {
            printf("      keep   %-60s -> result %d\n", v[i].to, kr);
            all_keep = 0;
        }
        free(out);
        free(d);
    }
    check("crafted header values (0, -0, -1, empty, missing, junk, huge) are read safely", all_hdr);
    check("crafted header values do not change the decoded picture", all_same);
    check("crafted header values: edits are still saved as a layer", all_keep);
    free(edit);
    pdn_image_free(&ref);
    free(src);
}

/* Each layer has its own width/height in the file, and Paint.NET has no layer position: a layer
 * starts at the top-left corner. Paint.NET always writes layers of the document size, but a crafted
 * file may not. A larger layer is cropped, a smaller one leaves the rest transparent.
 * Such a file is made by writing a w x h document and then changing only the document size. */
static uint8_t *pdn_with_doc_size(uint32_t lw, uint32_t lh, uint32_t dw, uint32_t dh, size_t *n)
{
    PdnLayer L[2] = { { NULL, 1, 255, 0, malloc((size_t)lw * lh * 4) },
                      { NULL, 1, 160, 0, malloc((size_t)lw * lh * 4) } };
    for (uint32_t y = 0; y < lh; y++)
        for (uint32_t x = 0; x < lw; x++) {
            uint8_t *a = L[0].bgra + ((size_t)y * lw + x) * 4, *b = L[1].bgra + ((size_t)y * lw + x) * 4;
            a[0] = (uint8_t)(x * 40); a[1] = (uint8_t)(y * 50); a[2] = 100; a[3] = 255;
            b[0] = 200; b[1] = 10; b[2] = (uint8_t)(x * y * 9); b[3] = (uint8_t)((x + y) % 2 ? 255 : 0);
        }
    PdnDocument doc = { lw, lh, 96, 96, 2, L };
    uint8_t *d = NULL;
    char err[256];
    PdnStatus st = pdn_encode_document(&doc, NULL, &d, n, err, sizeof err);
    free(L[0].bgra);
    free(L[1].bgra);
    if (st != PDN_OK) return NULL;
    /* the Document record (width, height as int32) comes before the layers' Surface records */
    uint8_t from[8], to[8];
    for (int i = 0; i < 4; i++) {
        from[i] = (uint8_t)(lw >> (8 * i)); from[4 + i] = (uint8_t)(lh >> (8 * i));
        to[i]   = (uint8_t)(dw >> (8 * i)); to[4 + i]   = (uint8_t)(dh >> (8 * i));
    }
    size_t xl = (size_t)d[4] | ((size_t)d[5] << 8) | ((size_t)d[6] << 16);
    for (size_t i = 7 + xl; i + 8 <= *n; i++)
        if (memcmp(d + i, from, 8) == 0) { memcpy(d + i, to, 8); return d; }
    free(d);
    return NULL;
}

static void layer_sizes(void)
{
    char err[256];
    size_t n;
    /* the same layers at the document size, as the reference */
    uint8_t *r = pdn_with_doc_size(6, 5, 6, 5, &n);
    PdnImage ref;
    if (!r || pdn_decode(r, n, &ref, err, sizeof err) != PDN_OK) { check("layer size reference decodes", 0); free(r); return; }
    free(r);

    /* layers 6x5 in a 4x3 document: cropped to the top-left 4x3 */
    PdnImage img = { 0 };
    uint8_t *d = pdn_with_doc_size(6, 5, 4, 3, &n);
    int ok = d && pdn_decode(d, n, &img, err, sizeof err) == PDN_OK && img.width == 4 && img.height == 3;
    for (uint32_t y = 0; ok && y < 3; y++)
        ok = memcmp(img.rgba + (size_t)y * 4 * 4, ref.rgba + (size_t)y * 6 * 4, 4 * 4) == 0;
    if (img.rgba) pdn_image_free(&img);
    check("layers larger than the document are cropped", ok);

    PdnDocument doc;
    ok = d && pdn_decode_document(d, n, &doc, err, sizeof err) == PDN_OK;
    if (ok) {
        uint8_t *out = NULL;
        size_t on;
        PdnImage back = { 0 };
        /* rotating with layers kept writes the layers at the document size */
        ok = doc.width == 4 && doc.height == 3 && pdn_document_transform(&doc, PDN_TRANSFORM_ROT90) == PDN_OK &&
             pdn_encode_document(&doc, NULL, &out, &on, err, sizeof err) == PDN_OK &&
             pdn_decode(out, on, &back, err, sizeof err) == PDN_OK && back.width == 3 && back.height == 4;
        for (uint32_t y = 0; ok && y < 4; y++)
            for (uint32_t x = 0; ok && x < 3; x++) {
                uint32_t sx, sy;
                pdn_transform_source(PDN_TRANSFORM_ROT90, 4, 3, x, y, &sx, &sy);
                ok = memcmp(back.rgba + ((size_t)y * 3 + x) * 4, ref.rgba + ((size_t)sy * 6 + sx) * 4, 4) == 0;
            }
        if (back.rgba) pdn_image_free(&back);
        free(out);
        pdn_document_free(&doc);
    }
    check("layers larger than the document: rotation with layers kept gives document-size layers", ok);
    free(d);

    /* layers 6x5 in an 8x7 document: the rest is transparent */
    d = pdn_with_doc_size(6, 5, 8, 7, &n);
    img = (PdnImage){ 0 };
    ok = d && pdn_decode(d, n, &img, err, sizeof err) == PDN_OK && img.width == 8 && img.height == 7;
    for (uint32_t y = 0; ok && y < 7; y++)
        for (uint32_t x = 0; ok && x < 8; x++) {
            const uint8_t *p = img.rgba + ((size_t)y * 8 + x) * 4;
            ok = x < 6 && y < 5 ? memcmp(p, ref.rgba + ((size_t)y * 6 + x) * 4, 4) == 0 : p[3] == 0;
        }
    if (img.rgba) pdn_image_free(&img);
    check("layers smaller than the document leave the rest transparent", ok);
    free(d);
    pdn_image_free(&ref);
}

int main(int argc, char **argv)
{
    size_t n;
    uint8_t *d;
    uint32_t w, h;
    int layers;

    /* the header ends inside a number: reading it must stop at the end of the header */
    d = make_pdn("<pdnImage width=\"123", NULL, &n);
    w = 0;
    check("header ending inside a number is read within bounds",
          pdn_header_info(d, n, &w, NULL, NULL) == PDN_OK && w == 123);
    free(d);

    /* digits right after the header must not be glued onto the number */
    d = make_pdn("<pdnImage width=\"12", "34567", &n);
    w = 0;
    check("bytes after the header are not part of the number",
          pdn_header_info(d, n, &w, NULL, NULL) == PDN_OK && w == 12);
    free(d);

    /* numbers that do not fit are clamped, not wrapped (4294967297 used to become 1) */
    d = make_pdn("<pdnImage width=\"4294967297\" height=\"99999999999999999999\" layers=\"9999999999\">", NULL, &n);
    w = h = 0; layers = 0;
    check("oversized numbers are clamped, not wrapped around",
          pdn_header_info(d, n, &w, &h, &layers) == PDN_OK &&
          w == UINT32_MAX && h == UINT32_MAX && layers == INT32_MAX);
    free(d);

    /* negative layer count */
    d = make_pdn("<pdnImage layers=\"-5\">", NULL, &n);
    layers = 7;
    check("negative layer count reads as 0",
          pdn_header_info(d, n, NULL, NULL, &layers) == PDN_OK && layers == 0);
    free(d);

    /* the XML length points past the end of the file */
    d = make_pdn("<pdnImage width=\"10\">", NULL, &n);
    d[4] = 0xff; d[5] = 0xff;
    check("header longer than the file is rejected",
          pdn_header_info(d, n, &w, NULL, NULL) == PDN_ERR_TRUNCATED);
    free(d);

    /* the embedded thumbnail attribute runs to the end of the header */
    d = make_pdn("<thumb png=\"iVBORw0KGgoAAAANSUhEUgAAAAEAAAAB", NULL, &n);
    uint8_t *png = NULL;
    size_t pl = 0;
    PdnStatus st = pdn_embedded_thumbnail(d, n, &png, &pl);
    check("unterminated thumbnail attribute is read within bounds", st == PDN_OK || st == PDN_ERR_CORRUPT);
    free(png);
    free(d);

    /* a full decode of a header-only file must fail cleanly */
    d = make_pdn("<pdnImage width=\"100\" height=\"100\" layers=\"1\" version=\"4.0\">", NULL, &n);
    PdnImage img;
    char err[256];
    check("header without a body is rejected", pdn_decode(d, n, &img, err, sizeof err) != PDN_OK);
    free(d);

    crafted_headers(argc > 1 ? argv[1] : "tests/data/Untitled2.pdn");
    layer_sizes();

    printf("\n%s\n", fails ? "THERE ARE ERRORS" : "all good");
    return fails != 0;
}
