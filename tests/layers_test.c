/* Тест слоёв: поворот/отражение многослойного документа без потери слоёв (pdn_keep.c).
 *
 *   layers_test файл.pdn ...
 *
 * Для каждого многослойного файла и каждого из 8 преобразований:
 *   - pdn_document_transform + pdn_document_flatten == то же преобразование сведённой картинки;
 *   - pdn_keep_encode узнаёт повёрнутую картинку и пишет документ со всеми слоями, а чтение
 *     этого документа даёт те же слои, имена, видимость, непрозрачность и режимы;
 *   - картинка с изменённым пикселем -> PDN_KEEP_SAVED_EDITS: слои те же + верхний слой «Edits»
 *     только с этим пикселем; повторная правка заменяет этот слой, отмена правки убирает его;
 *   - стёртый до прозрачности непрозрачный пиксель -> PDN_KEEP_LAYERS_LOST;
 *   - картинка другого размера -> PDN_KEEP_NOT_LAYERED;
 *   - два поворота подряд (как в просмотрщике: повернуть, сохранить, ещё повернуть, сохранить).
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

/* RGBA-картинка, преобразованная как в просмотрщике */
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
    if (!data) { printf("FAIL %s: не открыть\n", path); return 1; }
    PdnImage img;
    char err[256];
    if (pdn_decode(data, n, &img, err, sizeof err) != PDN_OK) { printf("FAIL %s: %s\n", path, err); free(data); return 1; }
    PdnDocument orig;
    if (pdn_decode_document(data, n, &orig, err, sizeof err) != PDN_OK) { printf("FAIL %s: документ: %s\n", path, err); return 1; }
    int bad = 0;
    const char *base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;

    /* сведение документа == pdn_decode */
    uint8_t *flat = NULL;
    pdn_document_flatten(&orig, &flat, NULL);
    if (!same_vis(flat, img.rgba, (size_t)img.width * img.height)) { printf("FAIL %s: сведение документа отличается\n", base); bad++; }
    free(flat);

    if (img.n_layers < 2) {
        printf("--   %-28s %ux%u, 1 слой (pdn_keep не нужен)\n", base, img.width, img.height);
        pdn_keep_forget_all();
        pdn_keep_remember(data, n, img.rgba, img.width, img.height, img.n_layers);
        uint8_t *o; size_t ol; int nl;
        if (pdn_keep_encode(img.rgba, img.width, img.height, NULL, "Edits", &o, &ol, &nl) != PDN_KEEP_NOT_LAYERED) {
            printf("FAIL %s: однослойный файл не должен запоминаться\n", base); bad++;
        }
        goto out;
    }

    for (int t = 0; t < PDN_TRANSFORM_COUNT; t++) {
        pdn_keep_forget_all();
        pdn_keep_remember(data, n, img.rgba, img.width, img.height, img.n_layers);

        uint32_t tw, th;
        uint8_t *rot = transform_rgba(img.rgba, img.width, img.height, (PdnTransform)t, &tw, &th);

        /* ожидаемый документ */
        PdnDocument want;
        pdn_decode_document(data, n, &want, NULL, 0);
        pdn_document_transform(&want, (PdnTransform)t);
        uint8_t *wf = NULL;
        pdn_document_flatten(&want, &wf, NULL);
        if (!same_vis(wf, rot, (size_t)tw * th)) { printf("FAIL %s %s: сведение повёрнутого документа\n", base, TNAME[t]); bad++; }
        free(wf);

        uint8_t *o = NULL; size_t ol = 0; int nl = 0;
        PdnKeepResult r = pdn_keep_encode(rot, tw, th, NULL, "Edits", &o, &ol, &nl);
        if (r != PDN_KEEP_SAVED) {
            printf("FAIL %s %s: слои не сохранены (результат %d)\n", base, TNAME[t], (int)r); bad++;
        } else {
            PdnDocument got;
            if (pdn_decode_document(o, ol, &got, err, sizeof err) != PDN_OK) { printf("FAIL %s %s: %s\n", base, TNAME[t], err); bad++; }
            else {
                /* имена: у безымянных слоёв pdn_encode_document ставит своё */
                for (int i = 0; i < want.n_layers; i++)
                    if (!want.layers[i].name) { free(got.layers[i].name); got.layers[i].name = NULL; }
                if (!same_docs(&want, &got)) { printf("FAIL %s %s: слои после записи отличаются\n", base, TNAME[t]); bad++; }
                else if (t == 0 || t == 1)
                    printf("OK   %-28s %-10s %d слоёв %ux%u -> %ux%u, %zu байт\n", base, TNAME[t], got.n_layers,
                           img.width, img.height, got.width, got.height, ol);
                pdn_document_free(&got);
            }
            /* второй поворот того же (уже сохранённого) документа */
            if (t == PDN_TRANSFORM_ROT90) {
                uint32_t t2w, t2h;
                uint8_t *rot2 = transform_rgba(rot, tw, th, PDN_TRANSFORM_ROT90, &t2w, &t2h);
                uint8_t *o2; size_t ol2; int nl2;
                if (pdn_keep_encode(rot2, t2w, t2h, NULL, "Edits", &o2, &ol2, &nl2) != PDN_KEEP_SAVED) {
                    printf("FAIL %s: второй поворот подряд потерял слои\n", base); bad++;
                } else {
                    PdnDocument w2, g2;
                    pdn_decode_document(data, n, &w2, NULL, 0);
                    pdn_document_transform(&w2, PDN_TRANSFORM_ROT180);
                    pdn_decode_document(o2, ol2, &g2, NULL, 0);
                    for (int i = 0; i < w2.n_layers; i++)
                        if (!w2.layers[i].name) { free(g2.layers[i].name); g2.layers[i].name = NULL; }
                    if (!same_docs(&w2, &g2)) { printf("FAIL %s: два поворота по 90 != поворот на 180\n", base); bad++; }
                    else printf("OK   %-28s два поворота подряд = rot180, слои на месте\n", base);
                    pdn_document_free(&w2); pdn_document_free(&g2);
                    free(o2);
                }
                free(rot2);
            }
            free(o);
        }
        pdn_document_free(&want);

        /* другая правка: один изменённый пиксель -> слои те же + верхний слой правок */
        pdn_keep_forget_all();
        pdn_keep_remember(data, n, img.rgba, img.width, img.height, img.n_layers);
        size_t mid = ((size_t)(th / 2) * tw + tw / 2) * 4;
        uint8_t saved_px[4];
        memcpy(saved_px, rot + mid, 4);
        rot[mid] ^= 0x55; rot[mid + 3] = 255;
        r = pdn_keep_encode(rot, tw, th, NULL, "Edits", &o, &ol, &nl);
        if (r != PDN_KEEP_SAVED_EDITS || nl != img.n_layers) {
            printf("FAIL %s %s: правка не записана слоем (результат %d, слоёв %d)\n", base, TNAME[t], (int)r, nl); bad++;
        } else {
            PdnDocument got;
            uint8_t *gf = NULL;
            if (pdn_decode_document(o, ol, &got, NULL, 0) != PDN_OK || got.n_layers != img.n_layers + 1 ||
                strcmp(got.layers[got.n_layers - 1].name ? got.layers[got.n_layers - 1].name : "", "Edits") ||
                pdn_document_flatten(&got, &gf, NULL) != PDN_OK || !same_vis(gf, rot, (size_t)tw * th)) {
                printf("FAIL %s %s: документ с правкой неверен\n", base, TNAME[t]); bad++;
            } else {
                /* в слое правок ровно один пиксель */
                const uint8_t *L = got.layers[got.n_layers - 1].bgra;
                size_t cnt = 0;
                for (size_t i = 0; i < (size_t)tw * th; i++) cnt += L[i * 4 + 3] != 0;
                if (cnt != 1) { printf("FAIL %s %s: в слое правок %zu пикселей вместо 1\n", base, TNAME[t], cnt); bad++; }
            }
            free(gf);
            pdn_document_free(&got);

            /* программа перечитывает только что записанный файл (как Drawing после сохранения) */
            {
                PdnImage re;
                if (pdn_decode(o, ol, &re, NULL, 0) == PDN_OK) {
                    pdn_keep_remember(o, ol, re.rgba, re.width, re.height, re.n_layers);
                    pdn_image_free(&re);
                }
            }
            free(o);

            /* ещё правка и повторное сохранение: слой правок тот же, слоёв не прибавилось */
            rot[mid + 4 < (size_t)tw * th * 4 ? mid + 4 : mid] ^= 0x33;
            rot[(mid + 4 < (size_t)tw * th * 4 ? mid + 4 : mid) + 3] = 255;
            r = pdn_keep_encode(rot, tw, th, NULL, "Edits", &o, &ol, &nl);
            PdnDocument g2;
            if (r != PDN_KEEP_SAVED_EDITS || pdn_decode_document(o, ol, &g2, NULL, 0) != PDN_OK) {
                printf("FAIL %s %s: повторная правка (результат %d)\n", base, TNAME[t], (int)r); bad++;
            } else {
                uint8_t *gf2 = NULL;
                pdn_document_flatten(&g2, &gf2, NULL);
                if (g2.n_layers != img.n_layers + 1 || !same_vis(gf2, rot, (size_t)tw * th)) {
                    printf("FAIL %s %s: повторная правка: слоёв %d\n", base, TNAME[t], g2.n_layers); bad++;
                }
                free(gf2);
                pdn_document_free(&g2);
            }
            free(o);

            /* отмена всех правок: слой правок исчезает */
            uint8_t *clean = transform_rgba(img.rgba, img.width, img.height, (PdnTransform)t, &tw, &th);
            r = pdn_keep_encode(clean, tw, th, NULL, "Edits", &o, &ol, &nl);
            int lay = -1;
            if (r == PDN_KEEP_SAVED) { lay = 0; uint32_t hw, hh; pdn_header_info(o, ol, &hw, &hh, &lay); }
            if (r != PDN_KEEP_SAVED || lay != img.n_layers) {
                printf("FAIL %s %s: отмена правок (результат %d, слоёв %d)\n", base, TNAME[t], (int)r, lay); bad++;
            }
            free(o);
            free(clean);
        }
        (void)saved_px;

        /* ластик по непрозрачному пикселю: верхним слоем не записать -> LAYERS_LOST */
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
                    printf("FAIL %s: ластик не распознан (результат %d, слоёв %d)\n", base, (int)r, nl); bad++;
                }
            }
            free(er);
        }
        free(rot);
    }

    /* картинка другого размера к открытому документу отношения не имеет */
    {
        uint8_t *other = calloc((size_t)(img.width + 1) * img.height * 4, 1);
        uint8_t *o; size_t ol; int nl;
        if (pdn_keep_encode(other, img.width + 1, img.height, NULL, "Edits", &o, &ol, &nl) != PDN_KEEP_NOT_LAYERED) {
            printf("FAIL %s: чужая картинка принята за документ\n", base); bad++;
        }
        free(other);
    }
    if (!bad) printf("OK   %-28s все 8 преобразований; правки - отдельным слоем, ластик - предупреждение\n", base);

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
    printf("\n%s\n", bad ? "ЕСТЬ ОШИБКИ" : "всё хорошо");
    return bad != 0;
}
