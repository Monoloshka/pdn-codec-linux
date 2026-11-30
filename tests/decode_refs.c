// SPDX-License-Identifier: Zlib
/*
 * decode_refs - regression test without Python: flattens the layers of the reference .pdn files and
 * checks the CRC32 of the result against tests/data/expected-crc.txt.
 *
 * The CRC values come from this decoder after checking against the reference PNGs exported
 * by Paint.NET itself (tests/run_tests.py). If the decoder changed and run_tests.py still
 * passes, the file can be regenerated:  build/decode-refs tests/data --generate
 *
 * Usage: decode-refs DIRECTORY [--generate]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "../src/pdn.h"

/* which layers to show: the same combinations as in run_tests.py */
static const struct { const char *file; const char *layers; } CASES[] = {
    { "Untitled2.pdn", "file" }, { "Untitled2.pdn", "0" }, { "Untitled2.pdn", "0,1" },
    { "Untitled3.pdn", "0,1" }, { "oldPDN3510.pdn", "0,1" }, { "FlattenBlendTest.pdn", "file" },
    { "FlattenBlendTest.pdn", "0,1" },  { "FlattenBlendTest.pdn", "0,2" },  { "FlattenBlendTest.pdn", "0,3" },
    { "FlattenBlendTest.pdn", "0,4" },  { "FlattenBlendTest.pdn", "0,5" },  { "FlattenBlendTest.pdn", "0,6" },
    { "FlattenBlendTest.pdn", "0,7" },  { "FlattenBlendTest.pdn", "0,8" },  { "FlattenBlendTest.pdn", "0,9" },
    { "FlattenBlendTest.pdn", "0,10" }, { "FlattenBlendTest.pdn", "0,11" }, { "FlattenBlendTest.pdn", "0,12" },
    { "FlattenBlendTest.pdn", "0,13" },
};

static unsigned char *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    rewind(f);
    unsigned char *d = malloc((size_t)len);
    if (d && fread(d, 1, (size_t)len, f) != (size_t)len) { free(d); d = NULL; }
    fclose(f);
    *n = (size_t)len;
    return d;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s DIR [--generate]\n", argv[0]); return 2; }
    const char *dir = argv[1];
    int gen = argc > 2 && !strcmp(argv[2], "--generate");
    char path[4096], expect_path[4096];
    snprintf(expect_path, sizeof expect_path, "%s/expected-crc.txt", dir);

    FILE *exp = NULL;
    if (gen) exp = fopen(expect_path, "w");
    else exp = fopen(expect_path, "r");
    if (!exp) { perror(expect_path); return 2; }
    if (gen) fprintf(exp, "# file layers width height crc32 (see tests/decode_refs.c)\n");

    int bad = 0;
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        snprintf(path, sizeof path, "%s/%s", dir, CASES[i].file);
        size_t n;
        unsigned char *d = slurp(path, &n);
        if (!d) { perror(path); return 2; }
        uint8_t mask[64] = {0};
        int nmask = 0;
        const uint8_t *m = NULL;
        if (strcmp(CASES[i].layers, "file")) {
            char buf[64];
            snprintf(buf, sizeof buf, "%s", CASES[i].layers);
            for (char *t = strtok(buf, ","); t; t = strtok(NULL, ",")) {
                int k = atoi(t);
                mask[k] = 1;
                if (k + 1 > nmask) nmask = k + 1;
            }
            m = mask;
        }
        PdnImage img;
        char err[256];
        if (pdn_decode_ex(d, n, &img, err, sizeof err, m, nmask) != PDN_OK) {
            printf("FAIL %s [%s]: %s\n", CASES[i].file, CASES[i].layers, err);
            bad++;
            free(d);
            continue;
        }
        unsigned long crc = crc32(0L, img.rgba, (uInt)((size_t)img.width * img.height * 4));
        if (gen) {
            fprintf(exp, "%s %s %u %u %08lx\n", CASES[i].file, CASES[i].layers, img.width, img.height, crc);
        } else {
            char line[512], f[256], l[64];
            unsigned w, h;
            unsigned long c;
            int found = 0;
            rewind(exp);
            while (fgets(line, sizeof line, exp)) {
                if (line[0] == '#') continue;
                if (sscanf(line, "%255s %63s %u %u %lx", f, l, &w, &h, &c) == 5 &&
                    !strcmp(f, CASES[i].file) && !strcmp(l, CASES[i].layers)) {
                    found = 1;
                    int ok = w == img.width && h == img.height && c == crc;
                    printf("%s %-22s [%-4s] %ux%u crc=%08lx\n", ok ? "OK  " : "FAIL", CASES[i].file,
                           CASES[i].layers, img.width, img.height, crc);
                    if (!ok) bad++;
                    break;
                }
            }
            if (!found) { printf("FAIL %s [%s]: not in expected-crc.txt\n", CASES[i].file, CASES[i].layers); bad++; }
        }
        pdn_image_free(&img);
        free(d);
    }
    fclose(exp);
    if (!gen) printf("\n%s\n", bad ? "THERE ARE ERRORS" : "all good");
    return bad != 0;
}
