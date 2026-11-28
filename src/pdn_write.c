/*
 * pdn_write.c - запись одного слоя в файл Paint.NET (.pdn). Только C99 + zlib.
 *
 * Порядок записей и состав классов повторяют то, что пишет Paint.NET 5.1 и что
 * воспроизводит редактор Kaint (Kaint/Pdn.cpp, функция encode): те же классы
 * (Document, LayerList, BitmapLayer, Surface, MemoryBlock ...), те же идентификаторы
 * объектов, пиксели BGRA после MessageEnd кусками по 256 КБ в gzip.
 *
 * pdn_encode() пишет один слой (gdk-pixbuf и Qt отдают на сохранение плоскую картинку),
 * pdn_encode_document() - документ со всеми слоями (так сохраняется повёрнутый многослойный файл,
 * см. pdn_keep.c).
 *
 * SPDX-License-Identifier: Zlib
 */
#include "pdn.h"
#include "pdn-i18n.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define PDN_WRITE_VERSION      "5.112.9563.32325"
#define PDN_WRITE_VERSION_PARTS 5, 112, 9563, 32325
#define CHUNK_SIZE             (256u * 1024u)
#define THUMB_MAX              256
#define MAX_SIDE               65535u
#define MAX_PIXELS             ((uint64_t)1 << 28)

static const char KEYVALUE[] =
    "System.Collections.Generic.KeyValuePair`2[[System.String, mscorlib, Version=4.0.0.0, "
    "Culture=neutral, PublicKeyToken=b77a5c561934e089],[System.String, mscorlib, "
    "Version=4.0.0.0, Culture=neutral, PublicKeyToken=b77a5c561934e089]]";

/* ---------- растущий буфер ---------- */
typedef struct {
    uint8_t *p;
    size_t   n, cap;
    int      oom;
} Buf;

static void b_put(Buf *b, const void *d, size_t n)
{
    if (b->oom) return;
    if (b->n + n > b->cap) {
        size_t nc = b->cap ? b->cap : 4096;
        while (nc < b->n + n) nc *= 2;
        uint8_t *np = realloc(b->p, nc);
        if (!np) { b->oom = 1; return; }
        b->p = np;
        b->cap = nc;
    }
    if (n) memcpy(b->p + b->n, d, n);
    b->n += n;
}

static void b_u8(Buf *b, unsigned v) { uint8_t c = (uint8_t)v; b_put(b, &c, 1); }

static void b_i32(Buf *b, int32_t v)
{
    uint8_t c[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    b_put(b, c, 4);
}

static void b_i64(Buf *b, int64_t v)
{
    b_i32(b, (int32_t)(v & 0xffffffff));
    b_i32(b, (int32_t)((uint64_t)v >> 32));
}

static void b_be32(Buf *b, uint32_t v)
{
    uint8_t c[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
    b_put(b, c, 4);
}

/* LengthPrefixedString: длина в 7-битном формате + UTF-8 */
static void b_str(Buf *b, const char *s)
{
    size_t n = strlen(s);
    uint32_t v = (uint32_t)n;
    do {
        uint8_t c = v & 0x7f;
        v >>= 7;
        if (v) c |= 0x80;
        b_u8(b, c);
    } while (v);
    b_put(b, s, n);
}

/* ---------- base64 ---------- */
static char *base64(const uint8_t *d, size_t n)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *out = malloc((n + 2) / 3 * 4 + 1);
    if (!out) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16;
        if (i + 1 < n) v |= (uint32_t)d[i + 1] << 8;
        if (i + 2 < n) v |= d[i + 2];
        out[o++] = T[(v >> 18) & 63];
        out[o++] = T[(v >> 12) & 63];
        out[o++] = i + 1 < n ? T[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[o] = 0;
    return out;
}

/* ---------- PNG для миниатюры в заголовке ---------- */
static void png_chunk(Buf *b, const char type[4], const uint8_t *d, size_t n)
{
    b_be32(b, (uint32_t)n);
    b_put(b, type, 4);
    b_put(b, d, n);
    uLong c = crc32(0L, (const Bytef *)type, 4);
    if (n) c = crc32(c, d, (uInt)n);
    b_be32(b, (uint32_t)c);
}

static int png_encode(const uint8_t *rgba, uint32_t w, uint32_t h, Buf *out)
{
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    size_t rowb = (size_t)w * 4;
    size_t rawn = (rowb + 1) * h;
    uint8_t *raw = malloc(rawn);
    if (!raw) return 0;
    for (uint32_t y = 0; y < h; y++) {
        raw[y * (rowb + 1)] = 0;                       /* фильтр "None" */
        memcpy(raw + y * (rowb + 1) + 1, rgba + (size_t)y * rowb, rowb);
    }
    uLongf zn = compressBound((uLong)rawn);
    uint8_t *z = malloc(zn);
    if (!z || compress2(z, &zn, raw, (uLong)rawn, 6) != Z_OK) { free(raw); free(z); return 0; }
    free(raw);

    uint8_t ihdr[13] = { (uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                         (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h,
                         8, 6, 0, 0, 0 };
    b_put(out, sig, 8);
    png_chunk(out, "IHDR", ihdr, 13);
    png_chunk(out, "IDAT", z, zn);
    png_chunk(out, "IEND", NULL, 0);
    free(z);
    return !out->oom;
}

/* Уменьшение до THUMB_MAX по большей стороне усреднением по площади (с учётом альфы). */
static uint8_t *make_thumb(const uint8_t *rgba, uint32_t w, uint32_t h, uint32_t *tw, uint32_t *th)
{
    uint32_t m = w > h ? w : h;
    uint32_t dw = w, dh = h;
    if (m > THUMB_MAX) {
        dw = (uint32_t)((uint64_t)w * THUMB_MAX / m);
        dh = (uint32_t)((uint64_t)h * THUMB_MAX / m);
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
    }
    uint8_t *out = malloc((size_t)dw * dh * 4);
    if (!out) return NULL;
    for (uint32_t y = 0; y < dh; y++) {
        uint32_t y0 = (uint32_t)((uint64_t)y * h / dh), y1 = (uint32_t)((uint64_t)(y + 1) * h / dh);
        if (y1 <= y0) y1 = y0 + 1;
        for (uint32_t x = 0; x < dw; x++) {
            uint32_t x0 = (uint32_t)((uint64_t)x * w / dw), x1 = (uint32_t)((uint64_t)(x + 1) * w / dw);
            if (x1 <= x0) x1 = x0 + 1;
            uint64_t sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
            for (uint32_t yy = y0; yy < y1; yy++) {
                const uint8_t *s = rgba + ((size_t)yy * w + x0) * 4;
                for (uint32_t xx = x0; xx < x1; xx++, s += 4) {
                    uint32_t a = s[3];
                    sr += (uint64_t)s[0] * a; sg += (uint64_t)s[1] * a; sb += (uint64_t)s[2] * a;
                    sa += a; cnt++;
                }
            }
            uint8_t *d = out + ((size_t)y * dw + x) * 4;
            if (sa) {
                d[0] = (uint8_t)((sr + sa / 2) / sa);
                d[1] = (uint8_t)((sg + sa / 2) / sa);
                d[2] = (uint8_t)((sb + sa / 2) / sa);
            } else {
                d[0] = d[1] = d[2] = 0;
            }
            d[3] = (uint8_t)((sa + cnt / 2) / cnt);
        }
    }
    *tw = dw;
    *th = dh;
    return out;
}

/* ---------- записи NRBF ---------- */
enum { B_PRIM = 0, B_STRING = 1, B_SYSCLASS = 3, B_CLASS = 4, B_OBJARRAY = 5 };
enum { P_BOOL = 1, P_BYTE = 2, P_INT32 = 8, P_INT64 = 9 };

typedef struct {
    const char *name;
    uint8_t     binary;
    uint8_t     prim;
    const char *class_name;
    int         library;
} Member;

static void rec_header(Buf *b, int root)
{
    b_u8(b, 0); b_i32(b, root); b_i32(b, -1); b_i32(b, 1); b_i32(b, 0);
}

static void rec_library(Buf *b, int id, const char *name)
{
    b_u8(b, 12); b_i32(b, id); b_str(b, name);
}

static void rec_class(Buf *b, int id, const char *name, const Member *m, int n, int library)
{
    b_u8(b, library ? 5 : 4);
    b_i32(b, id);
    b_str(b, name);
    b_i32(b, n);
    for (int i = 0; i < n; i++) b_str(b, m[i].name);
    for (int i = 0; i < n; i++) b_u8(b, m[i].binary);
    for (int i = 0; i < n; i++) {
        if (m[i].binary == B_PRIM) b_u8(b, m[i].prim);
        else if (m[i].binary == B_SYSCLASS) b_str(b, m[i].class_name);
        else if (m[i].binary == B_CLASS) { b_str(b, m[i].class_name); b_i32(b, m[i].library); }
    }
    if (library) b_i32(b, library);
}

static void rec_class_id(Buf *b, int id, int meta) { b_u8(b, 1); b_i32(b, id); b_i32(b, meta); }
static void rec_string(Buf *b, int id, const char *s) { b_u8(b, 6); b_i32(b, id); b_str(b, s); }
static void rec_ref(Buf *b, int id) { b_u8(b, 9); b_i32(b, id); }

/* Массив KeyValuePair из n элементов (элементы пишет вызывающий). */
static void rec_kv_array_head(Buf *b, int id, int n)
{
    b_u8(b, 7); b_i32(b, id); b_u8(b, 0); b_i32(b, 1); b_i32(b, n);
    b_u8(b, B_SYSCLASS); b_str(b, KEYVALUE);
}

/* EXIF-дробь (два uint32 LE) в base64, как её пишет Paint.NET. */
static char *rational_b64(double v)
{
    uint32_t num, den = 1;
    if (fabs(v - floor(v + 0.5)) > 1e-6) { num = (uint32_t)floor(v * 100 + 0.5); den = 100; }
    else num = (uint32_t)floor(v + 0.5);
    uint8_t b[8] = { (uint8_t)num, (uint8_t)(num >> 8), (uint8_t)(num >> 16), (uint8_t)(num >> 24),
                     (uint8_t)den, (uint8_t)(den >> 8), (uint8_t)(den >> 16), (uint8_t)(den >> 24) };
    return base64(b, 8);
}

#if defined(__GNUC__)
__attribute__((format(printf, 3, 4)))
#endif
static void set_err(char *err, size_t errlen, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, errlen, _(fmt), ap);
    va_end(ap);
}

static const char *const BLEND_NAMES[14] = {
    "Normal", "Multiply", "Additive", "ColorBurn", "ColorDodge", "Reflect", "Glow",
    "Overlay", "Difference", "Negation", "Lighten", "Darken", "Screen", "Xor"
};

/* Общая запись. layers[i].bgra - пиксели слоя: BGRA, а если src_rgba - RGBA (так приходит
 * плоская картинка от gdk-pixbuf и Qt). rgba - сведённое изображение для миниатюры. */
static PdnStatus encode_impl(uint32_t width, uint32_t height, int count, const PdnLayer *layers,
                             int src_rgba, const uint8_t *rgba, const PdnEncodeOptions *opts,
                             uint8_t **out_data, size_t *out_len, char *err, size_t errlen)
{
    char dummy[4];
    if (!err || !errlen) { err = dummy; errlen = sizeof dummy; }
    err[0] = 0;
    *out_data = NULL;
    *out_len = 0;

    if (count < 1 || count > 4096) {
        set_err(err, errlen, "could not write the file");
        return PDN_ERR_UNSUPPORTED;
    }
    if (!rgba || width == 0 || height == 0 || width > MAX_SIDE || height > MAX_SIDE ||
        (uint64_t)width * height > MAX_PIXELS) {
        set_err(err, errlen, "image is too large to save as Paint.NET (at most 65535 px per side)");
        return PDN_ERR_TOO_BIG;
    }

    double dpi_x = opts && opts->dpi_x > 0 ? opts->dpi_x : 96;
    double dpi_y = opts && opts->dpi_y > 0 ? opts->dpi_y : dpi_x;
    if (dpi_x > 1e6) dpi_x = 96;
    if (dpi_y > 1e6) dpi_y = 96;
    int level = opts && opts->compression >= 0 && opts->compression <= 9 ? opts->compression : 6;

    PdnStatus st = PDN_ERR_MEMORY;
    typedef struct { int layer, bitmapProps, surface, props, blendOp, block; } Ids;
    Ids *ids = NULL;
    Buf nrbf = {0}, png = {0}, pix = {0}, file = {0};
    uint8_t *thumb = NULL, *scratch = NULL;
    char *thumb_b64 = NULL, *xml_text = NULL;
    char *kv_values[3] = {0};
    static const char *const kv_keys[3] = { "$exif.tag0[0]", "$exif.tag1[0]", "$exif.tag2[0]" };

    /* --- метаданные разрешения --- */
    {
        static const uint8_t unit[2] = { 2, 0 };          /* 2 = дюймы */
        char *bu = base64(unit, 2), *bx = rational_b64(dpi_x), *by = rational_b64(dpi_y);
        if (!bu || !bx || !by) { free(bu); free(bx); free(by); goto done; }
        const char *fmt[3] = {
            "<exif id=\"296\" len=\"2\" type=\"3\" value=\"%s\" />",
            "<exif id=\"282\" len=\"8\" type=\"5\" value=\"%s\" />",
            "<exif id=\"283\" len=\"8\" type=\"5\" value=\"%s\" />" };
        const char *vals[3] = { bu, bx, by };
        int ok = 1;
        for (int i = 0; i < 3; i++) {
            size_t n = strlen(fmt[i]) + strlen(vals[i]) + 1;
            kv_values[i] = malloc(n);
            if (!kv_values[i]) { ok = 0; break; }
            snprintf(kv_values[i], n, fmt[i], vals[i]);
        }
        free(bu); free(bx); free(by);
        if (!ok) goto done;
    }

    /* --- идентификаторы объектов (как у Paint.NET и Kaint) --- */
    int next = 1;
    const int docId = next++, dataId = next++, listId = next++, versionId = next++, metaId = next++,
              itemsId = next++, coreId = next++;
    ids = calloc((size_t)count, sizeof *ids);
    if (!ids) goto done;
    for (int i = 0; i < count; i++) {
        ids[i].layer = next++; ids[i].bitmapProps = next++; ids[i].surface = next++;
        ids[i].props = next++; ids[i].blendOp = next++; ids[i].block = next++;
    }
    const int emptyMetaId = next++;
    int structId = -1;

    char dataLib[128], coreLib[128], kvArray[sizeof KEYVALUE + 4];
    snprintf(dataLib, sizeof dataLib, "PaintDotNet.Data, Version=%s, Culture=neutral, PublicKeyToken=null", PDN_WRITE_VERSION);
    snprintf(coreLib, sizeof coreLib, "PaintDotNet.Core, Version=%s, Culture=neutral, PublicKeyToken=null", PDN_WRITE_VERSION);
    snprintf(kvArray, sizeof kvArray, "%s[]", KEYVALUE);

    Buf *w = &nrbf;
    rec_header(w, docId);
    rec_library(w, dataId, dataLib);

    /* Document */
    {
        Member m[] = {
            { "isDisposed", B_PRIM, P_BOOL, NULL, 0 },
            { "layers", B_CLASS, 0, "PaintDotNet.LayerList", dataId },
            { "width", B_PRIM, P_INT32, NULL, 0 },
            { "height", B_PRIM, P_INT32, NULL, 0 },
            { "savedWith", B_SYSCLASS, 0, "System.Version", 0 },
            { "userMetadataItems", B_SYSCLASS, 0, kvArray, 0 } };
        rec_class(w, docId, "PaintDotNet.Document", m, 6, dataId);
        b_u8(w, 0);
        rec_ref(w, listId);
        b_i32(w, (int32_t)width);
        b_i32(w, (int32_t)height);
        rec_ref(w, versionId);
        rec_ref(w, metaId);
    }
    /* LayerList (ArrayList) */
    {
        Member m[] = {
            { "parent", B_CLASS, 0, "PaintDotNet.Document", dataId },
            { "ArrayList+_items", B_OBJARRAY, 0, NULL, 0 },
            { "ArrayList+_size", B_PRIM, P_INT32, NULL, 0 },
            { "ArrayList+_version", B_PRIM, P_INT32, NULL, 0 } };
        rec_class(w, listId, "PaintDotNet.LayerList", m, 4, dataId);
        rec_ref(w, docId);
        rec_ref(w, itemsId);
        b_i32(w, count);
        b_i32(w, count);
    }
    /* System.Version */
    {
        Member m[] = {
            { "_Major", B_PRIM, P_INT32, NULL, 0 }, { "_Minor", B_PRIM, P_INT32, NULL, 0 },
            { "_Build", B_PRIM, P_INT32, NULL, 0 }, { "_Revision", B_PRIM, P_INT32, NULL, 0 } };
        rec_class(w, versionId, "System.Version", m, 4, 0);
        const int v[4] = { PDN_WRITE_VERSION_PARTS };
        for (int i = 0; i < 4; i++) b_i32(w, v[i]);
    }
    /* метаданные документа: единицы и разрешение по X и Y */
    {
        rec_kv_array_head(w, metaId, 3);
        int first = 0;
        for (int i = 0; i < 3; i++) {
            int sid = structId--;
            if (!first) {
                Member m[] = { { "key", B_STRING, 0, NULL, 0 }, { "value", B_STRING, 0, NULL, 0 } };
                rec_class(w, sid, KEYVALUE, m, 2, 0);
                first = sid;
            } else {
                rec_class_id(w, sid, first);
            }
            rec_string(w, next++, kv_keys[i]);
            rec_string(w, next++, kv_values[i]);
        }
    }
    /* массив слоёв (снизу вверх) */
    b_u8(w, 16); b_i32(w, itemsId); b_i32(w, count);
    for (int i = 0; i < count; i++) rec_ref(w, ids[i].layer);
    rec_library(w, coreId, coreLib);

    /* BitmapLayer */
    for (int i = 0; i < count; i++) {
        if (i == 0) {
            Member m[] = {
                { "properties", B_CLASS, 0, "PaintDotNet.BitmapLayer+BitmapLayerProperties", dataId },
                { "surface", B_CLASS, 0, "PaintDotNet.Surface", coreId },
                { "Layer+isDisposed", B_PRIM, P_BOOL, NULL, 0 },
                { "Layer+width", B_PRIM, P_INT32, NULL, 0 },
                { "Layer+height", B_PRIM, P_INT32, NULL, 0 },
                { "Layer+properties", B_CLASS, 0, "PaintDotNet.Layer+LayerProperties", dataId } };
            rec_class(w, ids[0].layer, "PaintDotNet.BitmapLayer", m, 6, dataId);
        } else {
            rec_class_id(w, ids[i].layer, ids[0].layer);
        }
        rec_ref(w, ids[i].bitmapProps);
        rec_ref(w, ids[i].surface);
        b_u8(w, 0);
        b_i32(w, (int32_t)width);
        b_i32(w, (int32_t)height);
        rec_ref(w, ids[i].props);
    }
    /* свойства слоёв: старая операция наложения, поверхность, LayerProperties */
    int bpMeta[14] = {0}, boMeta[14] = {0}, blendMeta = 0, memMeta = 0;
    for (int i = 0; i < count; i++) {
        const PdnLayer *L = &layers[i];
        int mode = L->blend_mode >= 0 && L->blend_mode < 14 ? L->blend_mode : 0;
        char blendClass[64];
        snprintf(blendClass, sizeof blendClass, "PaintDotNet.UserBlendOps+%sBlendOp", BLEND_NAMES[mode]);
        /* тип члена blendOp записан в определении класса, поэтому по определению на каждый режим */
        if (bpMeta[mode]) {
            rec_class_id(w, ids[i].bitmapProps, bpMeta[mode]);
        } else {
            Member m[] = { { "blendOp", B_CLASS, 0, blendClass, dataId } };
            rec_class(w, ids[i].bitmapProps, "PaintDotNet.BitmapLayer+BitmapLayerProperties", m, 1, dataId);
            bpMeta[mode] = ids[i].bitmapProps;
        }
        rec_ref(w, ids[i].blendOp);
        if (i == 0) {
            Member m[] = {
                { "width", B_PRIM, P_INT32, NULL, 0 }, { "height", B_PRIM, P_INT32, NULL, 0 },
                { "stride", B_PRIM, P_INT32, NULL, 0 },
                { "scan0", B_CLASS, 0, "PaintDotNet.MemoryBlock", coreId } };
            rec_class(w, ids[0].surface, "PaintDotNet.Surface", m, 4, coreId);
        } else {
            rec_class_id(w, ids[i].surface, ids[0].surface);
        }
        b_i32(w, (int32_t)width);
        b_i32(w, (int32_t)height);
        b_i32(w, (int32_t)(width * 4));
        rec_ref(w, ids[i].block);
        if (i == 0) {
            Member m[] = {
                { "name", B_STRING, 0, NULL, 0 },
                { "userMetadataItems", B_SYSCLASS, 0, kvArray, 0 },
                { "visible", B_PRIM, P_BOOL, NULL, 0 },
                { "isBackground", B_PRIM, P_BOOL, NULL, 0 },
                { "opacity", B_PRIM, P_BYTE, NULL, 0 },
                { "blendMode", B_CLASS, 0, "PaintDotNet.LayerBlendMode", dataId } };
            rec_class(w, ids[0].props, "PaintDotNet.Layer+LayerProperties", m, 6, dataId);
        } else {
            rec_class_id(w, ids[i].props, ids[0].props);
        }
        rec_string(w, next++, L->name ? L->name : (i == 0 ? "Background" : "Layer"));
        rec_ref(w, emptyMetaId);
        b_u8(w, L->visible ? 1 : 0);
        b_u8(w, i == 0 ? 1 : 0);
        b_u8(w, (unsigned)(L->opacity < 0 ? 0 : L->opacity > 255 ? 255 : L->opacity));
        int bid = structId--;
        if (!blendMeta) {
            Member bm[] = { { "value__", B_PRIM, P_INT32, NULL, 0 } };
            rec_class(w, bid, "PaintDotNet.LayerBlendMode", bm, 1, dataId);
            blendMeta = bid;
        } else {
            rec_class_id(w, bid, blendMeta);
        }
        b_i32(w, mode);
    }
    /* объекты операций наложения (пустые классы), блоки памяти с отложенными пикселями
     * и пустой список метаданных слоёв */
    for (int i = 0; i < count; i++) {
        int mode = layers[i].blend_mode >= 0 && layers[i].blend_mode < 14 ? layers[i].blend_mode : 0;
        char blendClass[64];
        snprintf(blendClass, sizeof blendClass, "PaintDotNet.UserBlendOps+%sBlendOp", BLEND_NAMES[mode]);
        if (boMeta[mode]) {
            rec_class_id(w, ids[i].blendOp, boMeta[mode]);
        } else {
            rec_class(w, ids[i].blendOp, blendClass, NULL, 0, dataId);
            boMeta[mode] = ids[i].blendOp;
        }
        if (!memMeta) {
            Member m[] = {
                { "length64", B_PRIM, P_INT64, NULL, 0 },
                { "hasParent", B_PRIM, P_BOOL, NULL, 0 },
                { "deferred", B_PRIM, P_BOOL, NULL, 0 } };
            rec_class(w, ids[i].block, "PaintDotNet.MemoryBlock", m, 3, coreId);
            memMeta = ids[i].block;
        } else {
            rec_class_id(w, ids[i].block, memMeta);
        }
        b_i64(w, (int64_t)width * 4 * height);
        b_u8(w, 0);      /* hasParent */
        b_u8(w, 1);      /* deferred */
        if (i == 0) rec_kv_array_head(w, emptyMetaId, 0);
    }
    free(ids);
    ids = NULL;
    b_u8(w, 11);         /* MessageEnd */
    if (nrbf.oom) goto done;

    /* --- пиксели каждого слоя: BGRA кусками по 256 КБ, gzip --- */
    const uint64_t length = (uint64_t)width * 4 * height;
    const uint32_t chunks = (uint32_t)((length + CHUNK_SIZE - 1) / CHUNK_SIZE);
    scratch = malloc(CHUNK_SIZE);
    if (!scratch) goto done;
    for (int li = 0; li < count; li++) {
        b_u8(&pix, 0);
        b_be32(&pix, CHUNK_SIZE);
        for (uint32_t c = 0; c < chunks; c++) {
            uint64_t off = (uint64_t)c * CHUNK_SIZE;
            size_t n = (size_t)(length - off < CHUNK_SIZE ? length - off : CHUNK_SIZE);
            const uint8_t *s = layers[li].bgra + off;
            if (src_rgba) {
                for (size_t i = 0; i < n; i += 4) {          /* RGBA -> BGRA */
                    scratch[i] = s[i + 2]; scratch[i + 1] = s[i + 1]; scratch[i + 2] = s[i]; scratch[i + 3] = s[i + 3];
                }
            } else {
                memcpy(scratch, s, n);
            }
            z_stream zs;
            memset(&zs, 0, sizeof zs);
            if (deflateInit2(&zs, level, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
                goto done;
            uLong bound = deflateBound(&zs, (uLong)n) + 32;
            uint8_t *zbuf = malloc(bound);
            if (!zbuf) { deflateEnd(&zs); goto done; }
            zs.next_in = scratch; zs.avail_in = (uInt)n;
            zs.next_out = zbuf;   zs.avail_out = (uInt)bound;
            int rc = deflate(&zs, Z_FINISH);
            size_t produced = bound - zs.avail_out;
            deflateEnd(&zs);
            if (rc != Z_STREAM_END) { free(zbuf); st = PDN_ERR_CORRUPT; goto done; }
            b_be32(&pix, c);
            b_be32(&pix, (uint32_t)produced);
            b_put(&pix, zbuf, produced);
            free(zbuf);
            if (pix.oom) goto done;
        }
    }

    /* --- XML-заголовок с миниатюрой --- */
    uint32_t tw = 0, th = 0;
    thumb = make_thumb(rgba, width, height, &tw, &th);
    if (!thumb || !png_encode(thumb, tw, th, &png)) goto done;
    thumb_b64 = base64(png.p, png.n);
    if (!thumb_b64) goto done;
    size_t xn = strlen(thumb_b64) + 256;
    xml_text = malloc(xn);
    if (!xml_text) goto done;
    int xl = snprintf(xml_text, xn,
        "<pdnImage width=\"%u\" height=\"%u\" layers=\"%d\" savedWithVersion=\"%s\">"
        "<custom><thumb png=\"%s\" /></custom></pdnImage>",
        width, height, count, PDN_WRITE_VERSION, thumb_b64);
    if (xl <= 0 || (size_t)xl >= xn || xl >= (1 << 24)) { st = PDN_ERR_TOO_BIG; goto done; }

    /* --- сборка файла --- */
    b_put(&file, "PDN3", 4);
    b_u8(&file, xl & 0xff); b_u8(&file, (xl >> 8) & 0xff); b_u8(&file, (xl >> 16) & 0xff);
    b_put(&file, xml_text, (size_t)xl);
    b_u8(&file, 0x00); b_u8(&file, 0x01);
    b_put(&file, nrbf.p, nrbf.n);
    b_put(&file, pix.p, pix.n);
    if (file.oom) goto done;

    *out_data = file.p;
    *out_len = file.n;
    file.p = NULL;
    st = PDN_OK;

done:
    if (st == PDN_ERR_MEMORY)       set_err(err, errlen, "out of memory");
    else if (st == PDN_ERR_TOO_BIG) set_err(err, errlen, "image is too large");
    else if (st != PDN_OK)          set_err(err, errlen, "could not write the file");
    for (int i = 0; i < 3; i++) free(kv_values[i]);
    free(ids);
    free(nrbf.p); free(png.p); free(pix.p); free(file.p);
    free(thumb); free(scratch); free(thumb_b64); free(xml_text);
    return st;
}

PdnStatus pdn_encode(const uint8_t *rgba, uint32_t width, uint32_t height,
                     const PdnEncodeOptions *opts,
                     uint8_t **out_data, size_t *out_len, char *err, size_t errlen)
{
    PdnLayer one = { (char *)"Background", 1, 255, 0, (uint8_t *)rgba };
    return encode_impl(width, height, 1, &one, 1, rgba, opts, out_data, out_len, err, errlen);
}

PdnStatus pdn_encode_document(const PdnDocument *doc, const PdnEncodeOptions *opts,
                              uint8_t **out_data, size_t *out_len, char *err, size_t errlen)
{
    *out_data = NULL;
    *out_len = 0;
    if (!doc || doc->n_layers < 1 || !doc->layers) {
        set_err(err && errlen ? err : (char[4]){0}, err && errlen ? errlen : 4, "could not write the file");
        return PDN_ERR_UNSUPPORTED;
    }
    for (int i = 0; i < doc->n_layers; i++)
        if (!doc->layers[i].bgra) return PDN_ERR_CORRUPT;
    PdnEncodeOptions o = PDN_ENCODE_OPTIONS_INIT;
    if (opts) o = *opts;
    if (o.dpi_x <= 0) o.dpi_x = doc->dpi_x;
    if (o.dpi_y <= 0) o.dpi_y = doc->dpi_y;
    uint8_t *flat = NULL;
    PdnStatus st = pdn_document_flatten(doc, &flat, NULL);
    if (st != PDN_OK) return st;
    st = encode_impl(doc->width, doc->height, doc->n_layers, doc->layers, 0, flat, &o,
                     out_data, out_len, err, errlen);
    free(flat);
    return st;
}
