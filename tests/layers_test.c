// SPDX-License-Identifier: Zlib
/* Layer test: rotating/flipping a multi-layer document without losing layers (pdn_keep.c).
 *
 *   layers_test file.pdn ...
 *
 * For every multi-layer file and each of the 8 transforms:
 *   - pdn_document_transform + pdn_document_flatten == the same transform of the flattened picture;
 *   - pdn_keep_encode recognises the rotated picture and writes a document with all layers, and reading
 *     that document gives the same layers, names, visibility, opacity and blend modes;
 *   - a picture with a changed pixel -> PDN_KEEP_SAVED_EDITS: the same layers + a top "Edits" layer
 *     with only that pixel; another edit replaces that layer, undoing the edit removes it;
 *   - an opaque pixel erased to transparency -> PDN_KEEP_LAYERS_LOST;
 *   - a picture of another size -> PDN_KEEP_NOT_LAYERED;
 *   - two rotations in a row (like in a viewer: rotate, save, rotate again, save).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/pdn.h"
#include "../src/pdn_keep.h"

static const char *const TNAME[] = { "none", "rot90", "rot180", "rot270", "flip-h", "flip-v", "transpose", "transverse" };

static uint8_t *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long l = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc((size_t)l + 1);
    *n = fread(d, 1, (size_t)l, f);
    fclose(f);
    return d;
}

/* RGBA picture transformed the way a viewer does it */
static uint8_t *transform_rgba(const uint8_t *src, uint32_t w, uint32_t h, PdnTransform t, uint32_t *ow, uint32_t *oh)
{
    int sw = t == PDN_TRANSFORM_ROT90 || t == PDN_TRANSFORM_ROT270 || t == PDN_TRANSFORM_TRANSPOSE || t == PDN_TRANSFORM_TRANSVERSE;
    *ow = sw ? h : w;
    *oh = sw ? w : h;
    uint8_t *d = malloc((size_t)w * h * 4);
    for (uint32_t y = 0; y < *oh; y++)
        for (uint32_t x = 0; x < *ow; x++) {
            uint32_t sx, sy;
            pdn_transform_source(t, w, h, x, y, &sx, &sy);
            memcpy(d + ((size_t)y * *ow + x) * 4, src + ((size_t)sy * w + sx) * 4, 4);
        }
    return d;
}

static int same_vis(const uint8_t *a, const uint8_t *b, size_t npix)
{
    for (size_t i = 0; i < npix; i++, a += 4, b += 4) {
        if (a[3] != b[3]) return 0;
        if (a[3] && memcmp(a, b, 3)) return 0;
    }
    return 1;
}

static int same_docs(const PdnDocument *a, const PdnDocument *b)
{
    if (a->width != b->width || a->height != b->height || a->n_layers != b->n_layers) return 0;
    for (int i = 0; i < a->n_layers; i++) {
        const PdnLayer *x = &a->layers[i], *y = &b->layers[i];
        if (x->visible != y->visible || x->opacity != y->opacity || x->blend_mode != y->blend_mode) return 0;
        if (strcmp(x->name ? x->name : "", y->name ? y->name : "")) return 0;
        if (memcmp(x->bgra, y->bgra, (size_t)a->width * a->height * 4)) return 0;
    }
    return 1;
}

static int test_file(const char *path)
{
    size_t n;
    uint8_t *data = slurp(path, &n);
    if (!data) { printf("FAIL %s: cannot open\n", path); return 1; }
    PdnImage img;
    char err[256];
    if (pdn_decode(data, n, &img, err, sizeof err) != PDN_OK) { printf("FAIL %s: %s\n", path, err); free(data); return 1; }
    PdnDocument orig;
    if (pdn_decode_document(data, n, &orig, err, sizeof err) != PDN_OK) { printf("FAIL %s: document: %s\n", path, err); return 1; }
    int bad = 0;
    const char *base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;

    /* flattening the document == pdn_decode */
    uint8_t *flat = NULL;
    pdn_document_flatten(&orig, &flat, NULL);
    if (!same_vis(flat, img.rgba, (size_t)img.width * img.height)) { printf("FAIL %s: flattened document differs\n", base); bad++; }
    free(flat);

    if (img.n_layers < 2) {
        printf("--   %-28s %ux%u, 1 layer (pdn_keep not needed)\n", base, img.width, img.height);
        pdn_keep_forget_all();
        pdn_keep_remember(data, n, img.rgba, img.width, img.height, img.n_layers);
        uint8_t *o; size_t ol; int nl;
        if (pdn_keep_encode(img.rgba, img.width, img.height, NULL, "Edits", &o, &ol, &nl) != PDN_KEEP_NOT_LAYERED) {
            printf("FAIL %s: a single-layer file must not be remembered\n", base); bad++;
        }
        goto out;
    }

    for (int t = 0; t < PDN_TRANSFORM_COUNT; t++) {
        pdn_keep_forget_all();
        pdn_keep_remember(data, n, img.rgba, img.width, img.height, img.n_layers);

        uint32_t tw, th;
        uint8_t *rot = transform_rgba(img.rgba, img.width, img.height, (PdnTransform)t, &tw, &th);

        /* expected document */
        PdnDocument want;
        pdn_decode_document(data, n, &want, NULL, 0);
        pdn_document_transform(&want, (PdnTransform)t);
        uint8_t *wf = NULL;
        pdn_document_flatten(&want, &wf, NULL);
        if (!same_vis(wf, rot, (size_t)tw * th)) { printf("FAIL %s %s: flattening of the rotated document\n", base, TNAME[t]); bad++; }
        free(wf);

        uint8_t *o = NULL; size_t ol = 0; int nl = 0;
        PdnKeepResult r = pdn_keep_encode(rot, tw, th, NULL, "Edits", &o, &ol, &nl);
        if (r != PDN_KEEP_SAVED) {
            printf("FAIL %s %s: layers not kept (result %d)\n", base, TNAME[t], (int)r); bad++;
        } else {
            PdnDocument got;
            if (pdn_decode_document(o, ol, &got, err, sizeof err) != PDN_OK) { printf("FAIL %s %s: %s\n", base, TNAME[t], err); bad++; }
            else {
                /* names: pdn_encode_document gives unnamed layers its own name */
                for (int i = 0; i < want.n_layers; i++)
                    if (!want.layers[i].name) { free(got.layers[i].name); got.layers[i].name = NULL; }
                if (!same_docs(&want, &got)) { printf("FAIL %s %s: layers differ after writing\n", base, TNAME[t]); bad++; }
                else if (t == 0 || t == 1)
                    printf("OK   %-28s %-10s %d layers %ux%u -> %ux%u, %zu bytes\n", base, TNAME[t], got.n_layers,
                           img.width, img.height, got.width, got.height, ol);
                pdn_document_free(&got);
            }
            /* second rotation of the same (already saved) document */
            if (t == PDN_TRANSFORM_ROT90) {
                uint32_t t2w, t2h;
                uint8_t *rot2 = transform_rgba(rot, tw, th, PDN_TRANSFORM_ROT90, &t2w, &t2h);
                uint8_t *o2; size_t ol2; int nl2;
                if (pdn_keep_encode(rot2, t2w, t2h, NULL, "Edits", &o2, &ol2, &nl2) != PDN_KEEP_SAVED) {
                    printf("FAIL %s: the second rotation in a row lost the layers\n", base); bad++;
                } else {
                    PdnDocument w2, g2;
                    pdn_decode_document(data, n, &w2, NULL, 0);
                    pdn_document_transform(&w2, PDN_TRANSFORM_ROT180);
                    pdn_decode_document(o2, ol2, &g2, NULL, 0);
                    for (int i = 0; i < w2.n_layers; i++)
                        if (!w2.layers[i].name) { free(g2.layers[i].name); g2.layers[i].name = NULL; }
                    if (!same_docs(&w2, &g2)) { printf("FAIL %s: two 90-degree rotations != 180-degree rotation\n", base); bad++; }
                    else printf("OK   %-28s two rotations in a row = rot180, layers intact\n", base);
                    pdn_document_free(&w2); pdn_document_free(&g2);
                    free(o2);
                }
                free(rot2);
            }
            free(o);
        }
        pdn_document_free(&want);

        /* another edit: one changed pixel -> the same layers + a top edits layer */
        pdn_keep_forget_all();
        pdn_keep_remember(data, n, img.rgba, img.width, img.height, img.n_layers);
        size_t mid = ((size_t)(th / 2) * tw + tw / 2) * 4;
        uint8_t saved_px[4];
        memcpy(saved_px, rot + mid, 4);
        rot[mid] ^= 0x55; rot[mid + 3] = 255;
        r = pdn_keep_encode(rot, tw, th, NULL, "Edits", &o, &ol, &nl);
        if (r != PDN_KEEP_SAVED_EDITS || nl != img.n_layers) {
            printf("FAIL %s %s: edit not stored as a layer (result %d, layers %d)\n", base, TNAME[t], (int)r, nl); bad++;
        } else {
            PdnDocument got;
            uint8_t *gf = NULL;
            if (pdn_decode_document(o, ol, &got, NULL, 0) != PDN_OK || got.n_layers != img.n_layers + 1 ||
                strcmp(got.layers[got.n_layers - 1].name ? got.layers[got.n_layers - 1].name : "", "Edits") ||
                pdn_document_flatten(&got, &gf, NULL) != PDN_OK || !same_vis(gf, rot, (size_t)tw * th)) {
                printf("FAIL %s %s: document with the edit is wrong\n", base, TNAME[t]); bad++;
            } else {
                /* exactly one pixel in the edits layer */
                const uint8_t *L = got.layers[got.n_layers - 1].bgra;
                size_t cnt = 0;
                for (size_t i = 0; i < (size_t)tw * th; i++) cnt += L[i * 4 + 3] != 0;
                if (cnt != 1) { printf("FAIL %s %s: %zu pixels in the edits layer instead of 1\n", base, TNAME[t], cnt); bad++; }
            }
            free(gf);
            pdn_document_free(&got);

            /* the program re-reads the file it just wrote (like Drawing after saving) */
            {
                PdnImage re;
                if (pdn_decode(o, ol, &re, NULL, 0) == PDN_OK) {
                    pdn_keep_remember(o, ol, re.rgba, re.width, re.height, re.n_layers);
                    pdn_image_free(&re);
                }
            }
            free(o);

            /* another edit and another save: same edits layer, no extra layers */
            rot[mid + 4 < (size_t)tw * th * 4 ? mid + 4 : mid] ^= 0x33;
            rot[(mid + 4 < (size_t)tw * th * 4 ? mid + 4 : mid) + 3] = 255;
            r = pdn_keep_encode(rot, tw, th, NULL, "Edits", &o, &ol, &nl);
            PdnDocument g2;
            if (r != PDN_KEEP_SAVED_EDITS || pdn_decode_document(o, ol, &g2, NULL, 0) != PDN_OK) {
                printf("FAIL %s %s: second edit (result %d)\n", base, TNAME[t], (int)r); bad++;
            } else {
                uint8_t *gf2 = NULL;
                pdn_document_flatten(&g2, &gf2, NULL);
                if (g2.n_layers != img.n_layers + 1 || !same_vis(gf2, rot, (size_t)tw * th)) {
                    printf("FAIL %s %s: second edit: %d layers\n", base, TNAME[t], g2.n_layers); bad++;
                }
                free(gf2);
                pdn_document_free(&g2);
            }
            free(o);

            /* undoing all edits: the edits layer disappears */
            uint8_t *clean = transform_rgba(img.rgba, img.width, img.height, (PdnTransform)t, &tw, &th);
            r = pdn_keep_encode(clean, tw, th, NULL, "Edits", &o, &ol, &nl);
            int lay = -1;
            if (r == PDN_KEEP_SAVED) { lay = 0; uint32_t hw, hh; pdn_header_info(o, ol, &hw, &hh, &lay); }
            if (r != PDN_KEEP_SAVED || lay != img.n_layers) {
                printf("FAIL %s %s: undoing edits (result %d, layers %d)\n", base, TNAME[t], (int)r, lay); bad++;
            }
            free(o);
            free(clean);
        }
        (void)saved_px;

        /* eraser on an opaque pixel: cannot be stored as a top layer -> LAYERS_LOST */
        if (t == 0) {
            pdn_keep_forget_all();
            pdn_keep_remember(data, n, img.rgba, img.width, img.height, img.n_layers);
            uint8_t *er = transform_rgba(img.rgba, img.width, img.height, PDN_TRANSFORM_NONE, &tw, &th);
            size_t k = (size_t)-1;
            for (size_t i = 0; i < (size_t)tw * th; i++) if (er[i * 4 + 3] == 255) { k = i; break; }
            if (k != (size_t)-1) {
                er[k * 4 + 3] = 0;
                r = pdn_keep_encode(er, tw, th, NULL, "Edits", &o, &ol, &nl);
                if (r != PDN_KEEP_LAYERS_LOST || nl != img.n_layers) {
                    printf("FAIL %s: eraser not recognised (result %d, layers %d)\n", base, (int)r, nl); bad++;
                }
            }
            free(er);
        }
        free(rot);
    }

    /* a picture of another size has nothing to do with the open document */
    {
        uint8_t *other = calloc((size_t)(img.width + 1) * img.height * 4, 1);
        uint8_t *o; size_t ol; int nl;
        if (pdn_keep_encode(other, img.width + 1, img.height, NULL, "Edits", &o, &ol, &nl) != PDN_KEEP_NOT_LAYERED) {
            printf("FAIL %s: a foreign picture was taken for the document\n", base); bad++;
        }
        free(other);
    }
    if (!bad) printf("OK   %-28s all 8 transforms; edits as a separate layer, eraser gives a warning\n", base);

out:
    pdn_document_free(&orig);
    pdn_image_free(&img);
    free(data);
    return bad;
}

int main(int argc, char **argv)
{
    int bad = 0;
    for (int i = 1; i < argc; i++) bad += test_file(argv[i]);
    printf("\n%s\n", bad ? "THERE ARE ERRORS" : "all good");
    return bad != 0;
}
