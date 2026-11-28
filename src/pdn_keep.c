/*
 * pdn_keep.c - сохранение поворота и отражения многослойного .pdn БЕЗ потери слоёв.
 *
 * Просмотрщики (Xviewer, Eye of GNOME, Gwenview ...) открывают файл через кодек, получают одну
 * плоскую картинку, поворачивают её и отдают кодеку на сохранение. Слоёв в ней уже нет.
 *
 * Но открытие и сохранение идут в одном процессе. Поэтому кодек запоминает недавно открытые
 * многослойные файлы (их байты и отпечаток сведённой картинки). Когда приходит картинка на
 * сохранение, кодек проверяет, не является ли она одним из 8 поворотов/отражений запомненного
 * документа. Если да - поворачивает каждый слой и пишет документ со всеми слоями, именами,
 * видимостью, непрозрачностью и режимами наложения. Совпадение проверяется попиксельно, так что
 * любая другая правка (рисование, обрезка, изменение размера) так не сохранится.
 *
 * Если картинка - не чистый поворот, но того же (или повёрнутого) размера, что недавно открытый
 * многослойный файл (в нём что-то нарисовали, подписали, закрасили), слои остаются как были, а
 * изменённые пиксели пишутся отдельным верхним слоем «Правки» (PDN_KEEP_SAVED_EDITS). Сведённая
 * картинка при этом совпадает с тем, что показывала программа. Повторное сохранение обновляет
 * этот же слой, отмена всех правок убирает его. Поворот вместе с правкой тоже узнаётся.
 *
 * Отдельным слоем нельзя записать только правку, делающую картинку прозрачнее (ластик по
 * непрозрачному фону): верхний слой может лишь добавлять. Тогда вызывающий получает
 * PDN_KEEP_LAYERS_LOST, пишет один слой и показывает пользователю предупреждение.
 *
 * Только C99 + pthread, без GLib и Qt: используется и модулем gdk-pixbuf, и плагином Qt.
 *
 * SPDX-License-Identifier: Zlib
 */
#include "pdn_keep.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define KEEP_MAX_ENTRIES  8
#define KEEP_MAX_BYTES    ((size_t)512 * 1024 * 1024)   /* сумма размеров запомненных файлов */
#define KEEP_MAX_WORKSET  ((uint64_t)1536 * 1024 * 1024) /* слои*ширина*высота*4 при повороте */

typedef struct {
    uint8_t *data;       /* байты файла; NULL - файл слишком большой, помним только факт */
    size_t   size;
    uint32_t w, h;
    int      n_layers;
    uint64_t hash;       /* отпечаток сведённой картинки */
    uint64_t stamp;      /* для вытеснения самых старых */
    int      edit_top;   /* верхний слой - слой правок, добавленный этим процессом */
} Entry;

static pthread_mutex_t keep_mu = PTHREAD_MUTEX_INITIALIZER;
static Entry keep[KEEP_MAX_ENTRIES];
static uint64_t keep_clock;

static PdnTransform inverse(PdnTransform t)
{
    if (t == PDN_TRANSFORM_ROT90) return PDN_TRANSFORM_ROT270;
    if (t == PDN_TRANSFORM_ROT270) return PDN_TRANSFORM_ROT90;
    return t;                       /* остальные обратны сами себе */
}

static int swaps(PdnTransform t)
{
    return t == PDN_TRANSFORM_ROT90 || t == PDN_TRANSFORM_ROT270 ||
           t == PDN_TRANSFORM_TRANSPOSE || t == PDN_TRANSFORM_TRANSVERSE;
}

/* Пиксель для сравнения: у полностью прозрачного цвет не виден, считаем его нулём. */
static inline uint32_t px(const uint8_t *p)
{
    return p[3] ? ((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24) : 0;
}

/* Отпечаток картинки C (cw x ch), заданной как C = T^-1(I), где I - rgba (iw x ih).
 * При t = NONE это просто отпечаток rgba. */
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

/* Записать (или обновить) документ. Вызывать под замком. data копируется. */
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
    if (!slot) {                                            /* вытесняем самый старый */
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
        /* освобождаем место от самых старых */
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
    /* программа перечитала файл, который только что записал кодек (Drawing делает так после
     * каждого сохранения): запись уже есть, и в ней помнится, что верхний слой - слой правок */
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

/* Совпадает ли сведённый документ с картинкой (с точностью до невидимого цвета). */
static int same_image(const uint8_t *a, const uint8_t *b, size_t npix)
{
    for (size_t i = 0; i < npix; i++, a += 4, b += 4)
        if (px(a) != px(b)) return 0;
    return 1;
}

/* ---------- правка (не поворот): изменённые пиксели - отдельным верхним слоем ---------- */

/* Пиксели RGBA «одинаковы» с точностью до округления. Программы, рисующие через cairo
 * (Drawing и др.), хранят цвет с premultiplied-альфой, и у полупрозрачных пикселей цвет после
 * перевода туда и обратно немного гуляет: допуск 255/a. Непрозрачные сравниваются точно. */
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

/* Сколько пикселей картинки E (w x h) отличается от T(base) (base - bw x bh); не больше limit. */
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

/* Пиксель верхнего слоя L (BGRA, режим Normal), такой что L поверх B даёт E. 0 - невозможно
 * (E прозрачнее, чем B: верхний слой может только добавлять). */
static int edit_px(const uint8_t *e, const uint8_t *b, uint8_t *l)
{
    int ae = e[3], ab = b[3];
    if (ae == 255 || ab == 0) {               /* непрозрачная правка или правка по пустому месту */
        l[0] = e[2]; l[1] = e[1]; l[2] = e[0]; l[3] = (uint8_t)ae;
        return 1;
    }
    if (ae <= ab) return 0;
    float fb = ab / 255.f, fe = ae / 255.f;
    float sa = (fe - fb) / (1.f - fb);        /* альфа слоя: fe = fb + sa - fb*sa */
    for (int c = 0; c < 3; c++) {
        float v = (e[c] / 255.f * fe - b[c] / 255.f * (fb - fb * sa)) / sa;
        int iv = (int)(v * 255.f + 0.5f);
        l[2 - c] = (uint8_t)(iv < 0 ? 0 : iv > 255 ? 255 : iv);
    }
    int ia = (int)(sa * 255.f + 0.5f);
    l[3] = (uint8_t)(ia < 1 ? 1 : ia > 255 ? 255 : ia);
    return 1;
}

/* Записать картинку rgba как документ orig: поворот/отражение и правки (отдельным верхним слоем).
 * edit_top - верхний слой документа уже слой правок (его заменяем); слой с именем layer_name
 * наверху тоже считается слоем правок. *total_layers - слоёв в записанном документе. */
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
    if (pdn_header_info(orig, orig_len, &hw, &hh, &hl) != PDN_OK ||
        (uint64_t)(hl + 3) * width * height * 4 > KEEP_MAX_WORKSET ||
        pdn_decode_document(orig, orig_len, &doc, NULL, 0) != PDN_OK)
        return res;
    if (doc.n_layers >= 2 && doc.layers[doc.n_layers - 1].name && !strcmp(doc.layers[doc.n_layers - 1].name, nm))
        edit_top = 1;
    if (doc.n_layers < 2) edit_top = 0;
    if (n_layers_out) *n_layers_out = doc.n_layers - edit_top;

    /* сведённая картинка без прежнего слоя правок */
    int all = doc.n_layers;
    doc.n_layers = all - edit_top;
    PdnStatus st = pdn_document_flatten(&doc, &base, NULL);
    doc.n_layers = all;
    uint32_t bw = doc.width, bh = doc.height;
    if (st != PDN_OK) goto done;

    /* какой поворот (или никакой) ближе всего к картинке */
    PdnTransform t_best = PDN_TRANSFORM_COUNT;
    size_t d_best = (size_t)-1;
    for (int t = 0; t < PDN_TRANSFORM_COUNT && d_best; t++) {
        if (swaps((PdnTransform)t) ? !(bw == height && bh == width) : !(bw == width && bh == height)) continue;
        size_t d = count_diffs(rgba, width, height, base, bw, bh, (PdnTransform)t, d_best);
        if (d < d_best) { d_best = d; t_best = (PdnTransform)t; }
    }
    if (t_best == PDN_TRANSFORM_COUNT) goto done;

    /* слой правок */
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
    if (edit_top) {                                 /* прежний слой правок заменяется новым */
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

    /* проверка: сведённый результат = то, что показывала программа */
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

    /* самый свежий многослойный документ подходящего размера */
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

    /* отпечатки картинки во всех 8 ориентациях считаем лениво */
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
        /* самый свежий подходящий документ */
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
            /* одна попытка на документ: если проверка ниже не пройдёт, больше его не берём */
            best->hash ^= 0x8000000000000000ull;
        }
        pthread_mutex_unlock(&keep_mu);

        if (!best) break;

        /* документ найден по отпечатку: поворачиваем слои и сверяем попиксельно */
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
        /* вернуть отпечаток на место (запись могла смениться - ищем по нему) */
        for (int i = 0; i < KEEP_MAX_ENTRIES; i++)
            if (keep[i].n_layers && keep[i].hash == (found_hash ^ 0x8000000000000000ull)) {
                keep[i].hash = found_hash;
                break;
            }
        if (res == PDN_KEEP_SAVED) {
            /* теперь «открыт» уже повёрнутый документ: следующий поворот тоже сохранит слои */
            put_locked(*out_data, *out_len, width, height, found_layers,
                       hash_view(rgba, width, height, PDN_TRANSFORM_NONE), found_edit);
        }
        pthread_mutex_unlock(&keep_mu);

        if (res == PDN_KEEP_SAVED) {
            if (n_layers_out) *n_layers_out = found_layers - found_edit;
            return found_edit ? PDN_KEEP_SAVED_EDITS : PDN_KEEP_SAVED;
        }
        /* отпечаток совпал случайно или не хватило памяти: пробуем другие документы */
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
