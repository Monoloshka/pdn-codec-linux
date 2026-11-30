// SPDX-License-Identifier: Zlib
/* Fuzz harness: truncated and randomly corrupted files through every function that reads file data.
 * Build with -fsanitize=address,undefined (make fuzz). Every input lives in a buffer of exactly its
 * own size, so any read past the end is caught.
 *
 *   FUZZ_ITERS=N   corrupted variants per file (default 3000)
 *   FUZZ_SEED=N    random seed (default fixed, so runs are reproducible) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/pdn.h"
#include "../src/pdn_keep.h"

static uint64_t rng = 88172645463325252ull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 11); }

static int total, ok;

/* Everything that parses untrusted bytes. data has exactly n bytes. ref/rw/rh: a valid picture of
 * the original document, used as "the edited picture" for the layer-keeping code. */
static void run_all(const uint8_t *data, size_t n, int i, const uint8_t *ref, uint32_t rw, uint32_t rh)
{
    char err[256];
    PdnImage img;
    total++;
    if (pdn_decode(data, n, &img, err, sizeof err) == PDN_OK) { ok++; pdn_image_free(&img); }

    uint32_t w = 0, h = 0;
    int layers = 0;
    pdn_header_info(data, n, &w, &h, &layers);
    uint8_t *png = NULL;
    size_t png_len = 0;
    if (pdn_embedded_thumbnail(data, n, &png, &png_len) == PDN_OK) free(png);

    if (i % 4 == 0) {
        PdnDocument doc;
        if (pdn_decode_document(data, n, &doc, err, sizeof err) == PDN_OK) {
            pdn_document_transform(&doc, (PdnTransform)(1 + i % 7));
            pdn_document_free(&doc);
        }
    }
    /* damaged original + the edited picture (Drawing repair, saving with an "Edits" layer) */
    if (i % 16 == 0 && ref) {
        PdnEncodeOptions opts = PDN_ENCODE_OPTIONS_INIT;
        uint8_t *out = NULL;
        size_t out_len = 0;
        int nl = 0;
        int rot = i % 32 == 0;                    /* also the swapped size, as after a rotation */
        pdn_keep_encode_against(data, n, ref, rot ? rh : rw, rot ? rw : rh, &opts, "Edits",
                                &out, &out_len, &nl);
        free(out);
    }
}

int main(int argc, char **argv)
{
    int iters = getenv("FUZZ_ITERS") ? atoi(getenv("FUZZ_ITERS")) : 3000;
    if (getenv("FUZZ_SEED")) rng ^= strtoull(getenv("FUZZ_SEED"), NULL, 10) * 0x9e3779b97f4a7c15ull;
    for (int a = 1; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        if (!f) { perror(argv[a]); return 1; }
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *orig = malloc((size_t)n);
        if (!orig || fread(orig, 1, (size_t)n, f) != (size_t)n) return 1;
        fclose(f);

        /* the original picture with a few changed pixels: "an edit" for pdn_keep */
        char err[256];
        PdnImage ref;
        uint8_t *edit = NULL;
        uint32_t rw = 0, rh = 0;
        if (pdn_decode(orig, (size_t)n, &ref, err, sizeof err) == PDN_OK) {
            rw = ref.width; rh = ref.height;
            edit = ref.rgba;
            for (int k = 0; k < 64; k++) {
                size_t p = (size_t)(rnd() % (rw * rh)) * 4;
                edit[p] = (uint8_t)rnd(); edit[p + 3] = 255;
            }
        }

        /* truncations */
        for (int i = 0; i < 400; i++) {
            size_t len = (size_t)((uint64_t)n * (uint64_t)i / 400);
            uint8_t *buf = malloc(len ? len : 1);
            memcpy(buf, orig, len);
            run_all(buf, len, i, edit, rw, rh);
            free(buf);
        }
        /* corrupt random bytes (more often near the start, where the structure is) */
        uint8_t *buf = malloc((size_t)n);
        for (int i = 0; i < iters; i++) {
            memcpy(buf, orig, (size_t)n);
            int k = 1 + (int)(rnd() % 6);
            while (k--) {
                size_t pos = (rnd() % 3 == 0) ? rnd() % (size_t)n : rnd() % (size_t)(n < 4000 ? n : 4000);
                switch (rnd() % 4) {
                case 0:  buf[pos] = (uint8_t)rnd(); break;                       /* random byte */
                case 1:  buf[pos] ^= (uint8_t)(1u << (rnd() % 8)); break;        /* one bit */
                case 2:  buf[pos] = (uint8_t)(rnd() % 2 ? 0xff : 0x00); break;   /* extremes */
                default: buf[pos] = (uint8_t)('0' + rnd() % 10); break;          /* digits in the XML */
                }
            }
            run_all(buf, (size_t)n, i, edit, rw, rh);
        }
        free(buf);
        free(edit);
        free(orig);
        printf("%-40s processed\n", argv[a]);
    }
    printf("total runs: %d, decoded successfully: %d, the rest rejected correctly\n", total, ok);
    return 0;
}
