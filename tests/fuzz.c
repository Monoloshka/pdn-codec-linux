/* Простой фаззер-харнесс: обрезки и случайные порчи файлов. Собирать с -fsanitize=address,undefined. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/pdn.h"

static uint64_t rng = 88172645463325252ull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 11); }

int main(int argc, char **argv)
{
    int iters = getenv("FUZZ_ITERS") ? atoi(getenv("FUZZ_ITERS")) : 3000, total = 0, ok = 0;
    for (int a = 1; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        if (!f) { perror(argv[a]); return 1; }
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *orig = malloc((size_t)n), *buf = malloc((size_t)n);
        if (fread(orig, 1, (size_t)n, f) != (size_t)n) return 1;
        fclose(f);
        char err[256];
        PdnImage img;
        /* обрезки */
        for (int i = 0; i < 400; i++) {
            size_t len = (size_t)((uint64_t)n * (uint64_t)i / 400);
            PdnStatus st = pdn_decode(orig, len, &img, err, sizeof err);
            total++; if (st == PDN_OK) { ok++; pdn_image_free(&img); }
            PdnDocument doc;
            if (i % 8 == 0 && pdn_decode_document(orig, len, &doc, err, sizeof err) == PDN_OK) pdn_document_free(&doc);
        }
        /* порча случайных байтов (чаще в начале - там структура) */
        for (int i = 0; i < iters; i++) {
            memcpy(buf, orig, (size_t)n);
            int k = 1 + (int)(rnd() % 6);
            while (k--) {
                size_t pos = (rnd() % 3 == 0) ? rnd() % (size_t)n : rnd() % (size_t)(n < 4000 ? n : 4000);
                buf[pos] = (uint8_t)rnd();
            }
            PdnStatus st = pdn_decode(buf, (size_t)n, &img, err, sizeof err);
            total++; if (st == PDN_OK) { ok++; pdn_image_free(&img); }
            /* то же для чтения всех слоёв (поворот без потери слоёв) */
            if (i % 4 == 0) {
                PdnDocument doc;
                if (pdn_decode_document(buf, (size_t)n, &doc, err, sizeof err) == PDN_OK) {
                    pdn_document_transform(&doc, (PdnTransform)(1 + i % 7));
                    pdn_document_free(&doc);
                }
            }
        }
        free(orig); free(buf);
        printf("%-40s обработан\n", argv[a]);
    }
    printf("всего запусков: %d, из них успешно декодировано: %d, остальные корректно отклонены\n", total, ok);
    return 0;
}
