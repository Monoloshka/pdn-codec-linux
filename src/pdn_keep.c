/*
 * pdn_keep.c - saving a rotated or flipped multi-layer .pdn WITHOUT losing the layers.
 *
 * Viewers (Xviewer, Eye of GNOME, gThumb ...) open the file through the loader, get one flat
 * picture, rotate it and hand it back to the loader for saving. The layers are gone by then.
 *
 * But opening and saving happen in the same process. So the loader remembers recently opened
 * multi-layer files (their bytes and a fingerprint of the flattened picture). When a picture
 * comes in for saving, the loader checks whether it is one of the 8 rotations/flips of a remembered
 * document. If so, it rotates every layer and writes a document with all layers, names,
 * visibility, opacity and blend modes. The match is verified pixel by pixel, so any other edit
 * (drawing, cropping, resizing) is not saved this way.
 *
 * If the picture is not a pure rotation but has the same (or swapped) size as a recently opened
 * multi-layer file (something was drawn, written or painted over), the layers stay as they were
 * and the changed pixels are written as a separate top layer "Edits" (PDN_KEEP_SAVED_EDITS). The
 * flattened picture then matches what the program showed. Saving again updates the same layer,
 * undoing all edits removes it. A rotation combined with an edit is recognised too.
 *
 * The only edit that cannot be stored as a separate layer is one that makes the picture more
 * transparent (erasing an opaque background): a top layer can only add. Then the caller gets
 * PDN_KEEP_LAYERS_LOST, writes one layer and shows the user a warning.
 *
 * Only C99 + pthread, no GLib: kept independent of the gdk-pixbuf module so the C tests can use it.
 *
 * SPDX-License-Identifier: Zlib
 */
#include "pdn_keep.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define KEEP_MAX_ENTRIES  8
#define KEEP_MAX_BYTES    ((size_t)512 * 1024 * 1024)   /* total size of remembered files */
#define KEEP_MAX_WORKSET  ((uint64_t)1536 * 1024 * 1024) /* layers*width*height*4 while rotating */

typedef struct {
    uint8_t *data;       /* file bytes; NULL - the file is too large, only the fact is remembered */
    size_t   size;
    uint32_t w, h;
    int      n_layers;
    uint64_t hash;       /* fingerprint of the flattened picture */
    uint64_t stamp;      /* for evicting the oldest */
    int      edit_top;   /* the top layer is an edits layer added by this process */
} Entry;

static pthread_mutex_t keep_mu = PTHREAD_MUTEX_INITIALIZER;
static Entry keep[KEEP_MAX_ENTRIES];
static uint64_t keep_clock;

static PdnTransform inverse(PdnTransform t)
{
    if (t == PDN_TRANSFORM_ROT90) return PDN_TRANSFORM_ROT270;
    if (t == PDN_TRANSFORM_ROT270) return PDN_TRANSFORM_ROT90;
    return t;                       /* the others are their own inverse */
}

static int swaps(PdnTransform t)
{
    return t == PDN_TRANSFORM_ROT90 || t == PDN_TRANSFORM_ROT270 ||
           t == PDN_TRANSFORM_TRANSPOSE || t == PDN_TRANSFORM_TRANSVERSE;
}

/* Pixel for comparison: a fully transparent pixel has no visible colour, count it as zero. */
static inline uint32_t px(const uint8_t *p)
{
    return p[3] ? ((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24) : 0;
}

/* Fingerprint of picture C (cw x ch) defined as C = T^-1(I), where I is rgba (iw x ih).
 * With t = NONE this is simply the fingerprint of rgba. */
static uint64_t hash_view(const uint8_t *rgba, uint32_t iw, uint32_t ih, PdnTransform t)
{
    PdnTransform inv = inverse(t);
    uint32_t cw = swaps(t) ? ih : iw, ch = swaps(t) ? iw : ih;
    uint64_t h = 0xcbf29ce484222325ull ^ ((uint64_t)cw << 32 | ch);
    for (uint32_t y = 0; y < ch; y++)
        for (uint32_t x = 0; x < cw; x++) {
            uint32_t sx, sy;
            pdn_transform_source(inv, iw, ih, x, y, &sx, &sy);
            h ^= px(rgba + ((size_t)sy * iw + sx) * 4);
            h *= 0x100000001b3ull;
            h ^= h >> 29;
        }
    return h;
}

static size_t total_bytes(void)
{
    size_t n = 0;
    for (int i = 0; i < KEEP_MAX_ENTRIES; i++) n += keep[i].size;
    return n;
}

static void drop(Entry *e)
{
    free(e->data);
    memset(e, 0, sizeof *e);
}

/* Store (or update) a document. Call with the lock held. data is copied. */
static void put_locked(const uint8_t *data, size_t size, uint32_t w, uint32_t h, int n_layers, uint64_t hash,
                       int edit_top)
{
    Entry *slot = NULL;
    for (int i = 0; i < KEEP_MAX_ENTRIES; i++)
        if (keep[i].n_layers && keep[i].hash == hash && keep[i].w == w && keep[i].h == h) { slot = &keep[i]; break; }
    if (slot) drop(slot);
    if (!slot)
        for (int i = 0; i < KEEP_MAX_ENTRIES; i++)
            if (!keep[i].n_layers) { slot = &keep[i]; break; }
    if (!slot) {                                            /* evict the oldest */
        slot = &keep[0];
        for (int i = 1; i < KEEP_MAX_ENTRIES; i++)
            if (keep[i].stamp < slot->stamp) slot = &keep[i];
        drop(slot);
    }
    slot->w = w;
    slot->h = h;
    slot->n_layers = n_layers;
    slot->hash = hash;
    slot->stamp = ++keep_clock;
    slot->edit_top = edit_top;
    if (size <= KEEP_MAX_BYTES) {
        /* free space by dropping the oldest */
        while (total_bytes() + size > KEEP_MAX_BYTES) {
            Entry *old = NULL;
            for (int i = 0; i < KEEP_MAX_ENTRIES; i++)
                if (keep[i].data && &keep[i] != slot && (!old || keep[i].stamp < old->stamp)) old = &keep[i];
            if (!old) break;
            free(old->data);
            old->data = NULL;
            old->size = 0;
        }
        slot->data = malloc(size ? size : 1);
        if (slot->data) {
            memcpy(slot->data, data, size);
            slot->size = size;
        }
    }
}

void pdn_keep_remember(const uint8_t *data, size_t size, const uint8_t *rgba,
                       uint32_t width, uint32_t height, int n_layers)
{
    if (!data || !rgba || n_layers < 2 || !width || !height) return;
    uint64_t h = hash_view(rgba, width, height, PDN_TRANSFORM_NONE);
    pthread_mutex_lock(&keep_mu);
    /* the program re-read the file the loader has just written (Drawing does this after
     * every save): the entry already exists and remembers that the top layer is an edits layer */
    for (int i = 0; i < KEEP_MAX_ENTRIES; i++) {
        Entry *e = &keep[i];
        if (e->n_layers == n_layers && e->hash == h && e->w == width && e->h == height &&
            e->data && e->size == size && !memcmp(e->data, data, size)) {
            e->stamp = ++keep_clock;
            pthread_mutex_unlock(&keep_mu);
            return;
        }
    }
    put_locked(data, size, width, height, n_layers, h, 0);
    pthread_mutex_unlock(&keep_mu);
}

void pdn_keep_forget_all(void)
{
    pthread_mutex_lock(&keep_mu);
    for (int i = 0; i < KEEP_MAX_ENTRIES; i++) drop(&keep[i]);
    pthread_mutex_unlock(&keep_mu);
}

/* Whether the flattened document matches the picture (up to invisible colour). */
static int same_image(const uint8_t *a, const uint8_t *b, size_t npix)
{
    for (size_t i = 0; i < npix; i++, a += 4, b += 4)
        if (px(a) != px(b)) return 0;
    return 1;
}

/* ---------- an edit (not a rotation): changed pixels go to a separate top layer ---------- */

/* RGBA pixels are "equal" up to rounding. Programs that draw with cairo (Drawing etc.)
 * keep colours with premultiplied alpha, and the colour of translucent pixels drifts a little
 * after the round trip: tolerance 255/a. Opaque pixels are compared exactly. */
static int close_px(const uint8_t *e, const uint8_t *b, int alpha_tol)
{
    int ae = e[3], ab = b[3];
    if (ae == 0 && ab == 0) return 1;
    if (ae == 255 && ab == 255) return e[0] == b[0] && e[1] == b[1] && e[2] == b[2];
    if (abs(ae - ab) > alpha_tol) return 0;
    int a = ae < ab ? ae : ab;
    if (a == 0) return 0;
    int tol = 255 / a + 1 + alpha_tol;
    for (int c = 0; c < 3; c++)
        if (abs((int)e[c] - (int)b[c]) > tol) return 0;
    return 1;
}

/* How many pixels of picture E (w x h) differ from T(base) (base is bw x bh); at most limit. */
static size_t count_diffs(const uint8_t *e, uint32_t w, uint32_t h, const uint8_t *base, uint32_t bw, uint32_t bh,
                          PdnTransform t, size_t limit)
{
    size_t n = 0;
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            uint32_t sx, sy;
            pdn_transform_source(t, bw, bh, x, y, &sx, &sy);
            if (!close_px(e + ((size_t)y * w + x) * 4, base + ((size_t)sy * bw + sx) * 4, 0) && ++n >= limit)
                return n;
        }
    return n;
}

/* Pixel of the top layer L (BGRA, Normal mode) such that L over B gives E. 0 - impossible
 * (E is more transparent than B: a top layer can only add). */
static int edit_px(const uint8_t *e, const uint8_t *b, uint8_t *l)
{
    int ae = e[3], ab = b[3];
    if (ae == 255 || ab == 0) {               /* opaque edit or an edit on an empty spot */
        l[0] = e[2]; l[1] = e[1]; l[2] = e[0]; l[3] = (uint8_t)ae;
        return 1;
    }
    if (ae <= ab) return 0;
    float fb = ab / 255.f, fe = ae / 255.f;
    float sa = (fe - fb) / (1.f - fb);        /* layer alpha: fe = fb + sa - fb*sa */
    for (int c = 0; c < 3; c++) {
        float v = (e[c] / 255.f * fe - b[c] / 255.f * (fb - fb * sa)) / sa;
        int iv = (int)(v * 255.f + 0.5f);
        l[2 - c] = (uint8_t)(iv < 0 ? 0 : iv > 255 ? 255 : iv);
    }
    int ia = (int)(sa * 255.f + 0.5f);
    l[3] = (uint8_t)(ia < 1 ? 1 : ia > 255 ? 255 : ia);
    return 1;
}

/* Write picture rgba as document orig: rotation/flip and edits (as a separate top layer).
 * edit_top - the document's top layer is already an edits layer (it gets replaced); a top layer
 * named layer_name counts as an edits layer too. *total_layers - layers in the written document. */
static PdnKeepResult edit_core(const uint8_t *orig, size_t orig_len, int edit_top,
                               const uint8_t *rgba, uint32_t width, uint32_t height,
                               const PdnEncodeOptions *opts, const char *layer_name,
                               uint8_t **out_data, size_t *out_len, int *n_layers_out,
                               int *new_edit_out, int *total_layers)
{
    PdnKeepResult res = PDN_KEEP_LAYERS_LOST;
    PdnDocument doc;
    uint8_t *base = NULL, *layer = NULL, *flat = NULL;
    int new_edit = 0;
    const char *nm = layer_name && *layer_name ? layer_name : "Edits";
    uint32_t hw = 0, hh = 0;
    int hl = 0;
    /* quick estimate from the header before decoding (64-bit: layers="2147483647" must not overflow) */
    if (pdn_header_info(orig, orig_len, &hw, &hh, &hl) != PDN_OK || hl < 0 ||
        ((uint64_t)hl + 3) * width * height * 4 > KEEP_MAX_WORKSET ||
        pdn_decode_document(orig, orig_len, &doc, NULL, 0) != PDN_OK)
        return res;
    /* the header may lie about the layer count: check the real one before allocating more */
    if (doc.n_layers < 1 || ((uint64_t)doc.n_layers + 3) * width * height * 4 > KEEP_MAX_WORKSET) {
        pdn_document_free(&doc);
        return res;
    }
    if (doc.n_layers >= 2 && doc.layers[doc.n_layers - 1].name && !strcmp(doc.layers[doc.n_layers - 1].name, nm))
        edit_top = 1;
    if (doc.n_layers < 2) edit_top = 0;
    if (n_layers_out) *n_layers_out = doc.n_layers - edit_top;

    /* flattened picture without the previous edits layer */
    int all = doc.n_layers;
    doc.n_layers = all - edit_top;
    PdnStatus st = pdn_document_flatten(&doc, &base, NULL);
    doc.n_layers = all;
    uint32_t bw = doc.width, bh = doc.height;
    if (st != PDN_OK) goto done;

    /* which rotation (or none) is closest to the picture */
    PdnTransform t_best = PDN_TRANSFORM_COUNT;
    size_t d_best = (size_t)-1;
    for (int t = 0; t < PDN_TRANSFORM_COUNT && d_best; t++) {
        if (swaps((PdnTransform)t) ? !(bw == height && bh == width) : !(bw == width && bh == height)) continue;
        size_t d = count_diffs(rgba, width, height, base, bw, bh, (PdnTransform)t, d_best);
        if (d < d_best) { d_best = d; t_best = (PdnTransform)t; }
    }
    if (t_best == PDN_TRANSFORM_COUNT) goto done;

    /* edits layer */
    if (d_best) {
        layer = calloc((size_t)width * height, 4);
        if (!layer) goto done;
        for (uint32_t y = 0; y < height; y++)
            for (uint32_t x = 0; x < width; x++) {
                uint32_t sx, sy;
                pdn_transform_source(t_best, bw, bh, x, y, &sx, &sy);
                const uint8_t *e = rgba + ((size_t)y * width + x) * 4, *b = base + ((size_t)sy * bw + sx) * 4;
                if (!close_px(e, b, 0) && !edit_px(e, b, layer + ((size_t)y * width + x) * 4)) goto done;
            }
    }

    if (pdn_document_transform(&doc, t_best) != PDN_OK || doc.width != width || doc.height != height) goto done;
    if (edit_top) {                                 /* the previous edits layer is replaced by the new one */
        PdnLayer *L = &doc.layers[doc.n_layers - 1];
        free(L->name);
        free(L->bgra);
        doc.n_layers--;
    }
    if (layer) {
        PdnLayer *nl = realloc(doc.layers, sizeof(PdnLayer) * (size_t)(doc.n_layers + 1));
        if (!nl) goto done;
        doc.layers = nl;
        PdnLayer *L = &doc.layers[doc.n_layers];
        memset(L, 0, sizeof *L);
        L->name = malloc(strlen(nm) + 1);
        if (L->name) strcpy(L->name, nm);
        L->visible = 1;
        L->opacity = 255;
        L->blend_mode = 0;
        L->bgra = layer;
        layer = NULL;
        doc.n_layers++;
        new_edit = 1;
    }

    /* check: the flattened result = what the program showed */
    if (pdn_document_flatten(&doc, &flat, NULL) != PDN_OK) goto done;
    for (size_t i = 0, n = (size_t)width * height; i < n; i++)
        if (!close_px(rgba + i * 4, flat + i * 4, 1)) goto done;

    if (pdn_encode_document(&doc, opts, out_data, out_len, NULL, 0) != PDN_OK) goto done;
    res = new_edit ? PDN_KEEP_SAVED_EDITS : PDN_KEEP_SAVED;
    if (n_layers_out) *n_layers_out = doc.n_layers - new_edit;
    if (new_edit_out) *new_edit_out = new_edit;
    if (total_layers) *total_layers = doc.n_layers;

done:
    free(base);
    free(layer);
    free(flat);
    pdn_document_free(&doc);
    return res;
}

static PdnKeepResult save_with_edit_layer(const uint8_t *rgba, uint32_t width, uint32_t height,
                                          const PdnEncodeOptions *opts, const char *layer_name,
                                          uint8_t **out_data, size_t *out_len, int *n_layers_out)
{
    uint8_t *copy = NULL;
    size_t copy_len = 0;
    int edit_top = 0, entry_layers = 0;

    /* the most recent multi-layer document of a matching size */
    pthread_mutex_lock(&keep_mu);
    Entry *best = NULL;
    for (int i = 0; i < KEEP_MAX_ENTRIES; i++) {
        Entry *e = &keep[i];
        if (!e->n_layers || !e->data) continue;
        if (!((e->w == width && e->h == height) || (e->w == height && e->h == width))) continue;
        if (!best || e->stamp > best->stamp) best = e;
    }
    if (best) {
        copy = malloc(best->size);
        if (copy) { memcpy(copy, best->data, best->size); copy_len = best->size; }
        edit_top = best->edit_top;
        entry_layers = best->n_layers;
    }
    pthread_mutex_unlock(&keep_mu);
    if (n_layers_out) *n_layers_out = entry_layers - edit_top;
    if (!copy) return PDN_KEEP_LAYERS_LOST;

    int new_edit = 0, total = 0;
    PdnKeepResult res = edit_core(copy, copy_len, edit_top, rgba, width, height, opts, layer_name,
                                  out_data, out_len, n_layers_out, &new_edit, &total);
    free(copy);
    if (res != PDN_KEEP_LAYERS_LOST) {
        pthread_mutex_lock(&keep_mu);
        put_locked(*out_data, *out_len, width, height, total,
                   hash_view(rgba, width, height, PDN_TRANSFORM_NONE), new_edit);
        pthread_mutex_unlock(&keep_mu);
    }
    return res;
}

PdnKeepResult pdn_keep_encode_against(const uint8_t *orig, size_t orig_len,
                                      const uint8_t *rgba, uint32_t width, uint32_t height,
                                      const PdnEncodeOptions *opts, const char *edit_layer_name,
                                      uint8_t **out_data, size_t *out_len, int *n_layers)
{
    *out_data = NULL;
    *out_len = 0;
    if (n_layers) *n_layers = 0;
    if (!orig || !rgba || !width || !height) return PDN_KEEP_NOT_LAYERED;
    uint32_t hw, hh;
    int hl = 0;
    if (pdn_header_info(orig, orig_len, &hw, &hh, &hl) != PDN_OK || hl < 2) return PDN_KEEP_NOT_LAYERED;
    if (n_layers) *n_layers = hl;
    return edit_core(orig, orig_len, 0, rgba, width, height, opts, edit_layer_name,
                     out_data, out_len, n_layers, NULL, NULL);
}

PdnKeepResult pdn_keep_encode(const uint8_t *rgba, uint32_t width, uint32_t height,
                              const PdnEncodeOptions *opts, const char *edit_layer_name,
                              uint8_t **out_data, size_t *out_len, int *n_layers_out)
{
    *out_data = NULL;
    *out_len = 0;
    if (n_layers_out) *n_layers_out = 0;
    if (!rgba || !width || !height) return PDN_KEEP_NOT_LAYERED;

    /* fingerprints of the picture in all 8 orientations are computed lazily */
    uint64_t hv[PDN_TRANSFORM_COUNT];
    int have[PDN_TRANSFORM_COUNT] = {0};
    int lost_layers = 0;

    for (int attempt = 0; attempt < KEEP_MAX_ENTRIES; attempt++) {
        uint8_t *copy = NULL;
        size_t copy_len = 0;
        PdnTransform found = PDN_TRANSFORM_COUNT;
        uint64_t found_hash = 0;
        int found_layers = 0, found_edit = 0;

        pthread_mutex_lock(&keep_mu);
        /* the most recent matching document */
        Entry *best = NULL;
        for (int i = 0; i < KEEP_MAX_ENTRIES; i++) {
            Entry *e = &keep[i];
            if (!e->n_layers) continue;
            int straight = e->w == width && e->h == height, turned = e->w == height && e->h == width;
            if (!straight && !turned) continue;
            if (e->n_layers > lost_layers) lost_layers = e->n_layers;
            for (int t = 0; t < PDN_TRANSFORM_COUNT; t++) {
                if (swaps((PdnTransform)t) ? !turned : !straight) continue;
                if (!have[t]) { hv[t] = hash_view(rgba, width, height, (PdnTransform)t); have[t] = 1; }
                if (hv[t] == e->hash && e->data && (!best || e->stamp > best->stamp)) {
                    best = e;
                    found = (PdnTransform)t;
                }
            }
        }
        if (best) {
            copy = malloc(best->size);
            if (copy) { memcpy(copy, best->data, best->size); copy_len = best->size; }
            found_hash = best->hash;
            found_layers = best->n_layers;
            found_edit = best->edit_top;
            /* one attempt per document: if the check below fails, it is not tried again */
            best->hash ^= 0x8000000000000000ull;
        }
        pthread_mutex_unlock(&keep_mu);

        if (!best) break;

        /* document found by fingerprint: rotate the layers and compare pixel by pixel */
        PdnKeepResult res = PDN_KEEP_LAYERS_LOST;
        PdnDocument doc;
        uint8_t *flat = NULL;
        uint64_t work = (uint64_t)found_layers * width * height * 4;
        if (copy && work <= KEEP_MAX_WORKSET &&
            pdn_decode_document(copy, copy_len, &doc, NULL, 0) == PDN_OK) {
            if (pdn_document_transform(&doc, found) == PDN_OK &&
                doc.width == width && doc.height == height &&
                pdn_document_flatten(&doc, &flat, NULL) == PDN_OK &&
                same_image(flat, rgba, (size_t)width * height) &&
                pdn_encode_document(&doc, opts, out_data, out_len, NULL, 0) == PDN_OK)
                res = PDN_KEEP_SAVED;
            pdn_document_free(&doc);
        }
        free(flat);
        free(copy);

        pthread_mutex_lock(&keep_mu);
        /* restore the fingerprint (the entry may have changed - look it up by the fingerprint) */
        for (int i = 0; i < KEEP_MAX_ENTRIES; i++)
            if (keep[i].n_layers && keep[i].hash == (found_hash ^ 0x8000000000000000ull)) {
                keep[i].hash = found_hash;
                break;
            }
        if (res == PDN_KEEP_SAVED) {
            /* now the rotated document counts as "open": the next rotation keeps the layers too */
            put_locked(*out_data, *out_len, width, height, found_layers,
                       hash_view(rgba, width, height, PDN_TRANSFORM_NONE), found_edit);
        }
        pthread_mutex_unlock(&keep_mu);

        if (res == PDN_KEEP_SAVED) {
            if (n_layers_out) *n_layers_out = found_layers - found_edit;
            return found_edit ? PDN_KEEP_SAVED_EDITS : PDN_KEEP_SAVED;
        }
        /* the fingerprint matched by chance or memory ran out: try other documents */
    }

    if (lost_layers) {
        PdnKeepResult r = save_with_edit_layer(rgba, width, height, opts, edit_layer_name,
                                               out_data, out_len, n_layers_out);
        if (r != PDN_KEEP_LAYERS_LOST) return r;
        if (n_layers_out && !*n_layers_out) *n_layers_out = lost_layers;
        return PDN_KEEP_LAYERS_LOST;
    }
    return PDN_KEEP_NOT_LAYERED;
}
