/*
 * pdn.c - Paint.NET (.pdn) decoder. Only C99 + zlib.
 *
 * How it works:
 *   1. Read the PDN3 header and find the start of the BinaryFormatter (MS-NRBF) stream.
 *   2. Parse the WHOLE object graph with a generic NRBF parser (classes, arrays, strings,
 *      references). No types are loaded and no code is executed - it is plain data reading.
 *   3. From the graph take Document -> LayerList -> BitmapLayer -> Surface -> MemoryBlock.
 *   4. MemoryBlock data with the deferred flag follows right after MessageEnd, in the order
 *      the blocks appear in the stream: format byte (0 = gzip, 1 = uncompressed), chunk size
 *      (uint32 BE), then chunks: number (BE), size (BE), data.
 *   5. Layers are blended bottom to top with the generic Paint.NET formula
 *         G = (a - ab)A + (b - ab)B + ab*F(A,B)
 *      where F is the blend mode function (Multiply, Screen, Overlay ...).
 *
 * The format was worked out from: pypdn (reader.py), Kaint/Pdn.cpp, Pane/PdnFormat.cpp,
 * paintnotnet/mod.rs and the MS-NRBF specification.
 *
 * SPDX-License-Identifier: Zlib
 */
#include "pdn.h"
#include "pdn-i18n.h"

#ifndef PDN_DISABLE_NLS
#include <libintl.h>
#include <pthread.h>
#endif
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

/* ---------- translation ---------- */
#ifndef PDN_DISABLE_NLS
static pthread_once_t pdn_i18n_once = PTHREAD_ONCE_INIT;

static void pdn_i18n_init(void)
{
    bindtextdomain(GETTEXT_PACKAGE, PDN_LOCALEDIR);
    /* messages go to GTK, which expects UTF-8 */
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
}

const char *pdn_gettext(const char *msgid)
{
    pthread_once(&pdn_i18n_once, pdn_i18n_init);
    return dgettext(GETTEXT_PACKAGE, msgid);
}
#else
const char *pdn_gettext(const char *msgid) { return msgid; }
#endif

/* Store a translated error message (fmt is the original English string). */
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

/* ---------- limits ---------- */
#define MAX_SIDE        65535u
#define MAX_PIXELS      ((uint64_t)1 << 28)   /* 268 Mpixels per layer */
#define MAX_DEPTH       200
#define MAX_OBJECTS     (1u << 22)
#define MAX_ELEMS_TOTAL ((uint64_t)1 << 24)
#define MAX_LAYERS      4096

/* ---------- NRBF values and objects ---------- */
typedef enum { V_NULL, V_BOOL, V_INT, V_DBL, V_STR, V_REF, V_OBJ } VType;

struct Obj;
typedef struct {
    uint8_t t;
    union {
        int64_t     i;
        double      d;
        const char *s;
        int32_t     id;     /* V_REF */
        struct Obj *o;      /* V_OBJ */
    } u;
} Value;

typedef struct {
    char     *name;
    uint32_t  n;
    char    **names;
    uint8_t  *btype;   /* BinaryTypeEnumeration for each member */
    uint8_t  *extra;   /* primitive type for btype 0 and 7 */
} ClassInfo;

enum { K_CLASS, K_STRING, K_ARRAY, K_BYTES };

typedef struct Obj {
    int32_t    id;
    uint8_t    kind;
    ClassInfo *ci;      /* K_CLASS */
    Value     *vals;    /* class members or array elements */
    uint32_t   nvals;
    char      *str;     /* K_STRING */
    uint8_t   *bytes;   /* K_BYTES */
    size_t     nbytes;
    int        owner;   /* for MemoryBlock: index of the layer it belongs to */
} Obj;

/* ---------- simple hash table int32 -> void* ---------- */
typedef struct {
    int32_t *keys;
    void   **vals;
    uint8_t *used;
    size_t   cap, n;
} IntMap;

/* ---------- parser state ---------- */
typedef struct {
    const uint8_t *d;
    size_t         n, pos;

    jmp_buf        jb;
    PdnStatus      status;
    char           msg[160];

    void         **allocs;          /* everything that has to be freed */
    size_t         nallocs, capallocs;

    IntMap         objs, classes;
    Obj          **blocks;          /* MemoryBlock in order of appearance */
    size_t         nblocks, capblocks;

    int32_t        root;
    int            ended;
    int64_t        null_run;
    int            depth;
    uint64_t       elems_total;
    uint32_t       nobjs;
} P;

#if defined(__GNUC__)
__attribute__((noreturn, format(printf, 3, 4)))
#endif
static void fail(P *p, PdnStatus st, const char *fmt, ...)
{
    va_list ap;
    p->status = st;
    va_start(ap, fmt);
    vsnprintf(p->msg, sizeof p->msg, _(fmt), ap);
    va_end(ap);
    longjmp(p->jb, 1);
}

/* The same, but the text is already translated (not a format string, gettext does not touch it). */
#if defined(__GNUC__)
__attribute__((noreturn))
#endif
static void fail_text(P *p, PdnStatus st, const char *text)
{
    p->status = st;
    snprintf(p->msg, sizeof p->msg, "%s", text);
    longjmp(p->jb, 1);
}

static void *track(P *p, void *ptr)
{
    if (!ptr) fail(p, PDN_ERR_MEMORY, "out of memory");
    if (p->nallocs == p->capallocs) {
        size_t nc = p->capallocs ? p->capallocs * 2 : 256;
        void **na = realloc(p->allocs, nc * sizeof *na);
        if (!na) { free(ptr); fail(p, PDN_ERR_MEMORY, "out of memory"); }
        p->allocs = na;
        p->capallocs = nc;
    }
    p->allocs[p->nallocs++] = ptr;
    return ptr;
}

static void *pzalloc(P *p, size_t n)
{
    return track(p, calloc(1, n ? n : 1));
}

/* ---------- IntMap ---------- */
static void map_put(P *p, IntMap *m, int32_t key, void *val);

static void map_grow(P *p, IntMap *m)
{
    IntMap nm = {0};
    nm.cap = m->cap ? m->cap * 2 : 1024;
    nm.keys = calloc(nm.cap, sizeof *nm.keys);
    nm.vals = calloc(nm.cap, sizeof *nm.vals);
    nm.used = calloc(nm.cap, 1);
    if (!nm.keys || !nm.vals || !nm.used) {
        free(nm.keys); free(nm.vals); free(nm.used);
        fail(p, PDN_ERR_MEMORY, "out of memory");
    }
    for (size_t i = 0; i < m->cap; i++)
        if (m->used[i]) map_put(p, &nm, m->keys[i], m->vals[i]);
    free(m->keys); free(m->vals); free(m->used);
    *m = nm;
}

static size_t hash32(int32_t k, size_t cap)
{
    uint32_t x = (uint32_t)k * 2654435761u;
    return (x >> 7) & (cap - 1);
}

static void map_put(P *p, IntMap *m, int32_t key, void *val)
{
    if (!m->cap || (m->n + 1) * 2 > m->cap) map_grow(p, m);
    size_t i = hash32(key, m->cap);
    while (m->used[i] && m->keys[i] != key) i = (i + 1) & (m->cap - 1);
    if (!m->used[i]) { m->used[i] = 1; m->n++; }
    m->keys[i] = key;
    m->vals[i] = val;
}

static void *map_get(const IntMap *m, int32_t key)
{
    if (!m->cap) return NULL;
    size_t i = hash32(key, m->cap);
    while (m->used[i]) {
        if (m->keys[i] == key) return m->vals[i];
        i = (i + 1) & (m->cap - 1);
    }
    return NULL;
}

static void map_free(IntMap *m)
{
    free(m->keys); free(m->vals); free(m->used);
    memset(m, 0, sizeof *m);
}

/* ---------- reading bytes ---------- */
static void need(P *p, size_t n)
{
    if (p->pos > p->n || n > p->n - p->pos)
        fail(p, PDN_ERR_TRUNCATED, "file is truncated (NRBF stream)");
}

static uint8_t rd_u8(P *p) { need(p, 1); return p->d[p->pos++]; }

static uint32_t rd_u32(P *p)
{
    need(p, 4);
    const uint8_t *b = p->d + p->pos;
    p->pos += 4;
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}
static int32_t rd_i32(P *p) { return (int32_t)rd_u32(p); }

static uint64_t rd_u64(P *p)
{
    uint64_t lo = rd_u32(p);
    uint64_t hi = rd_u32(p);
    return lo | (hi << 32);
}

static uint16_t rd_u16(P *p)
{
    need(p, 2);
    const uint8_t *b = p->d + p->pos;
    p->pos += 2;
    return (uint16_t)(b[0] | (b[1] << 8));
}

/* LengthPrefixedString: 7-bit encoded length + UTF-8 */
static const char *rd_string(P *p)
{
    uint32_t len = 0;
    for (int shift = 0; shift < 35; shift += 7) {
        uint8_t b = rd_u8(p);
        len |= (uint32_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) goto done;
    }
    fail(p, PDN_ERR_CORRUPT, "invalid string length");
done:
    need(p, len);
    char *s = track(p, malloc((size_t)len + 1));
    memcpy(s, p->d + p->pos, len);
    s[len] = 0;
    p->pos += len;
    return s;
}

/* ---------- primitives ---------- */
static Value prim(P *p, int type)
{
    Value v = {V_NULL, {0}};
    switch (type) {
    case 1:  v.t = V_BOOL; v.u.i = rd_u8(p) != 0; break;
    case 2:  v.t = V_INT;  v.u.i = rd_u8(p); break;
    case 3: {                                   /* Char: one UTF-8 character */
        uint8_t b = rd_u8(p);
        int extra = b >= 0xf0 ? 3 : b >= 0xe0 ? 2 : b >= 0xc0 ? 1 : 0;
        need(p, (size_t)extra);
        p->pos += (size_t)extra;
        v.t = V_INT; v.u.i = b;
        break;
    }
    case 5:  v.t = V_STR; v.u.s = rd_string(p); break;          /* Decimal */
    case 6: {
        uint64_t u = rd_u64(p);
        double dd; memcpy(&dd, &u, 8);
        v.t = V_DBL; v.u.d = dd; break;
    }
    case 7:  v.t = V_INT; v.u.i = (int16_t)rd_u16(p); break;
    case 8:  v.t = V_INT; v.u.i = rd_i32(p); break;
    case 9:  v.t = V_INT; v.u.i = (int64_t)rd_u64(p); break;
    case 10: v.t = V_INT; v.u.i = (int8_t)rd_u8(p); break;
    case 11: {
        uint32_t u = rd_u32(p);
        float f; memcpy(&f, &u, 4);
        v.t = V_DBL; v.u.d = f; break;
    }
    case 12:
    case 13: v.t = V_INT; v.u.i = (int64_t)rd_u64(p); break;   /* TimeSpan, DateTime */
    case 14: v.t = V_INT; v.u.i = rd_u16(p); break;
    case 15: v.t = V_INT; v.u.i = rd_u32(p); break;
    case 16: v.t = V_INT; v.u.i = (int64_t)rd_u64(p); break;
    case 17: break;                                              /* Null */
    case 18: v.t = V_STR; v.u.s = rd_string(p); break;
    default: fail(p, PDN_ERR_UNSUPPORTED, "unknown NRBF primitive type (%d)", type);
    }
    return v;
}

/* ---------- objects ---------- */
static Obj *new_obj(P *p, int32_t id, uint8_t kind)
{
    if (++p->nobjs > MAX_OBJECTS) fail(p, PDN_ERR_TOO_BIG, "too many objects in the file");
    Obj *o = pzalloc(p, sizeof *o);
    o->id = id;
    o->kind = kind;
    o->owner = -1;
    map_put(p, &p->objs, id, o);
    return o;
}

static Value vobj(Obj *o) { Value v; v.t = V_OBJ; v.u.o = o; return v; }

static Value rec(P *p);

static void member_types(P *p, ClassInfo *ci)
{
    ci->btype = pzalloc(p, ci->n);
    ci->extra = pzalloc(p, ci->n);
    for (uint32_t i = 0; i < ci->n; i++) ci->btype[i] = rd_u8(p);
    for (uint32_t i = 0; i < ci->n; i++) {
        switch (ci->btype[i]) {
        case 0: case 7: ci->extra[i] = rd_u8(p); break;
        case 3: (void)rd_string(p); break;
        case 4: (void)rd_string(p); (void)rd_i32(p); break;
        default: break;
        }
    }
}

static size_t name_len(const char *s) { return strlen(s); }

static int ends_with(const char *s, const char *suf)
{
    size_t a = name_len(s), b = name_len(suf);
    return a >= b && memcmp(s + a - b, suf, b) == 0;
}

static Obj *make_instance(P *p, int32_t id, ClassInfo *ci)
{
    Obj *o = new_obj(p, id, K_CLASS);
    o->ci = ci;
    o->nvals = ci->n;
    o->vals = pzalloc(p, (size_t)ci->n * sizeof(Value));
    if (ends_with(ci->name, "MemoryBlock")) {
        if (p->nblocks == p->capblocks) {
            size_t nc = p->capblocks ? p->capblocks * 2 : 16;
            Obj **nb = realloc(p->blocks, nc * sizeof *nb);
            if (!nb) fail(p, PDN_ERR_MEMORY, "out of memory");
            p->blocks = nb;
            p->capblocks = nc;
        }
        p->blocks[p->nblocks++] = o;
    }
    for (uint32_t i = 0; i < ci->n; i++) {
        if (ci->btype[i] == 0) o->vals[i] = prim(p, ci->extra[i]);
        else                   o->vals[i] = rec(p);
    }
    return o;
}

/* object array elements, including null runs (records 13 and 14) */
static void read_elems(P *p, Obj *o, uint64_t count)
{
    p->elems_total += count;
    if (count > MAX_ELEMS_TOTAL || p->elems_total > MAX_ELEMS_TOTAL)
        fail(p, PDN_ERR_TOO_BIG, "array is too large");
    o->nvals = (uint32_t)count;
    o->vals = pzalloc(p, (size_t)count * sizeof(Value));
    uint64_t i = 0;
    while (i < count) {
        p->null_run = 0;
        Value v = rec(p);
        if (p->ended) fail(p, PDN_ERR_CORRUPT, "MessageEnd inside an array");
        if (p->null_run > 0) {
            uint64_t k = (uint64_t)p->null_run;
            i += k > count - i ? count - i : k;
            p->null_run = 0;
        } else {
            o->vals[i++] = v;
        }
    }
}

static Value rec(P *p)
{
    if (++p->depth > MAX_DEPTH) fail(p, PDN_ERR_CORRUPT, "nesting is too deep");
    Value v = {V_NULL, {0}};
    uint8_t t = rd_u8(p);
    switch (t) {
    case 0:                                  /* SerializedStreamHeader */
        p->root = rd_i32(p);
        (void)rd_i32(p); (void)rd_i32(p); (void)rd_i32(p);
        break;
    case 1: {                                /* ClassWithId */
        int32_t id = rd_i32(p);
        int32_t meta = rd_i32(p);
        ClassInfo *ci = map_get(&p->classes, meta);
        if (!ci) fail(p, PDN_ERR_CORRUPT, "reference to an unknown class");
        map_put(p, &p->classes, id, ci);
        v = vobj(make_instance(p, id, ci));
        break;
    }
    case 4:
    case 5: {                                /* (System)ClassWithMembersAndTypes */
        int32_t id = rd_i32(p);
        ClassInfo *ci = pzalloc(p, sizeof *ci);
        ci->name = (char *)rd_string(p);
        int32_t cnt = rd_i32(p);
        if (cnt < 0 || cnt > 4096) fail(p, PDN_ERR_CORRUPT, "invalid number of class members");
        ci->n = (uint32_t)cnt;
        ci->names = pzalloc(p, (size_t)cnt * sizeof(char *));
        for (int32_t i = 0; i < cnt; i++) ci->names[i] = (char *)rd_string(p);
        member_types(p, ci);
        if (t == 5) (void)rd_i32(p);         /* LibraryId */
        map_put(p, &p->classes, id, ci);
        v = vobj(make_instance(p, id, ci));
        break;
    }
    case 2: case 3:
        fail(p, PDN_ERR_UNSUPPORTED, "untyped class records (2/3) are not supported");
        break;
    case 6: {                                /* BinaryObjectString */
        int32_t id = rd_i32(p);
        const char *s = rd_string(p);
        Obj *o = new_obj(p, id, K_STRING);
        o->str = (char *)s;
        v = vobj(o);
        break;
    }
    case 7: {                                /* BinaryArray */
        int32_t id = rd_i32(p);
        uint8_t atype = rd_u8(p);
        int32_t rank = rd_i32(p);
        if (rank < 1 || rank > 32) fail(p, PDN_ERR_CORRUPT, "invalid array rank");
        uint64_t count = 1;
        for (int32_t i = 0; i < rank; i++) {
            int32_t len = rd_i32(p);
            if (len < 0) fail(p, PDN_ERR_CORRUPT, "negative array length");
            count *= (uint64_t)len;
            if (count > MAX_ELEMS_TOTAL) fail(p, PDN_ERR_TOO_BIG, "array is too large");
        }
        if (atype >= 3 && atype <= 5)
            for (int32_t i = 0; i < rank; i++) (void)rd_i32(p);
        uint8_t bt = rd_u8(p);
        uint8_t pt = 0;
        if (bt == 0 || bt == 7) pt = rd_u8(p);
        else if (bt == 3) (void)rd_string(p);
        else if (bt == 4) { (void)rd_string(p); (void)rd_i32(p); }
        Obj *o = new_obj(p, id, K_ARRAY);
        if (bt == 0) {
            p->elems_total += count;
            if (p->elems_total > MAX_ELEMS_TOTAL) fail(p, PDN_ERR_TOO_BIG, "array is too large");
            if (count > p->n - p->pos) fail(p, PDN_ERR_TRUNCATED, "file is truncated (array)");
            for (uint64_t i = 0; i < count; i++) (void)prim(p, pt);
        } else {
            read_elems(p, o, count);
        }
        v = vobj(o);
        break;
    }
    case 8: {                                /* MemberPrimitiveTyped */
        uint8_t pt = rd_u8(p);
        v = prim(p, pt);
        break;
    }
    case 9:                                  /* MemberReference */
        v.t = V_REF;
        v.u.id = rd_i32(p);
        break;
    case 10: break;                          /* ObjectNull */
    case 11: p->ended = 1; break;            /* MessageEnd */
    case 12:                                 /* BinaryLibrary: the record itself follows */
        (void)rd_i32(p);
        (void)rd_string(p);
        p->depth--;
        return rec(p);
    case 13: p->null_run = rd_u8(p); break;  /* ObjectNullMultiple256 */
    case 14: p->null_run = rd_i32(p); break; /* ObjectNullMultiple */
    case 15: {                               /* ArraySinglePrimitive */
        int32_t id = rd_i32(p);
        int32_t len = rd_i32(p);
        uint8_t pt = rd_u8(p);
        if (len < 0) fail(p, PDN_ERR_CORRUPT, "negative array length");
        Obj *o = new_obj(p, id, K_BYTES);
        if (pt == 2) {
            need(p, (size_t)len);
            o->bytes = pzalloc(p, (size_t)len);
            memcpy(o->bytes, p->d + p->pos, (size_t)len);
            o->nbytes = (size_t)len;
            p->pos += (size_t)len;
        } else {
            if ((uint64_t)len > p->n - p->pos) fail(p, PDN_ERR_TRUNCATED, "file is truncated (array)");
            for (int32_t i = 0; i < len; i++) (void)prim(p, pt);
        }
        v = vobj(o);
        break;
    }
    case 16:                                 /* ArraySingleObject */
    case 17: {                               /* ArraySingleString */
        int32_t id = rd_i32(p);
        int32_t len = rd_i32(p);
        if (len < 0) fail(p, PDN_ERR_CORRUPT, "negative array length");
        Obj *o = new_obj(p, id, K_ARRAY);
        read_elems(p, o, (uint64_t)len);
        v = vobj(o);
        break;
    }
    default:
        fail(p, PDN_ERR_UNSUPPORTED, "unknown NRBF record (%u)", t);
    }
    p->depth--;
    return v;
}

/* ---------- graph access ---------- */
static Obj *deref(const P *p, Value v)
{
    if (v.t == V_OBJ) return v.u.o;
    if (v.t == V_REF) return map_get(&p->objs, v.u.id);
    return NULL;
}

/* Find a member by name: exact match, then "Something+name" (base class fields). */
static const Value *member(const Obj *o, const char *name)
{
    if (!o || o->kind != K_CLASS) return NULL;
    for (uint32_t i = 0; i < o->ci->n; i++)
        if (strcmp(o->ci->names[i], name) == 0) return &o->vals[i];
    size_t nl = strlen(name);
    for (uint32_t i = 0; i < o->ci->n; i++) {
        const char *s = o->ci->names[i];
        size_t sl = strlen(s);
        if (sl > nl + 1 && s[sl - nl - 1] == '+' && strcmp(s + sl - nl, name) == 0)
            return &o->vals[i];
    }
    return NULL;
}

static const Value *member_exact(const Obj *o, const char *name)
{
    if (!o || o->kind != K_CLASS) return NULL;
    for (uint32_t i = 0; i < o->ci->n; i++)
        if (strcmp(o->ci->names[i], name) == 0) return &o->vals[i];
    return NULL;
}

static int64_t as_int(const Value *v, int64_t def)
{
    if (!v) return def;
    if (v->t == V_INT || v->t == V_BOOL) return v->u.i;
    if (v->t == V_DBL) return (int64_t)v->u.d;
    return def;
}

static const char *as_str(const P *p, const Value *v)
{
    if (!v) return NULL;
    if (v->t == V_STR) return v->u.s;
    Obj *o = deref(p, *v);
    return (o && o->kind == K_STRING) ? o->str : NULL;
}

/* ---------- Paint.NET blend modes ---------- */
enum {
    BM_NORMAL, BM_MULTIPLY, BM_ADDITIVE, BM_COLORBURN, BM_COLORDODGE, BM_REFLECT, BM_GLOW,
    BM_OVERLAY, BM_DIFFERENCE, BM_NEGATION, BM_LIGHTEN, BM_DARKEN, BM_SCREEN, BM_XOR, BM_COUNT
};

static int blend_from_class_name(const char *cls)
{
    static const char *const names[BM_COUNT] = {
        "Normal", "Multiply", "Additive", "ColorBurn", "ColorDodge", "Reflect", "Glow",
        "Overlay", "Difference", "Negation", "Lighten", "Darken", "Screen", "Xor"
    };
    if (!cls) return BM_NORMAL;
    const char *s = cls;
    for (const char *q = cls; *q; q++)
        if (*q == '+' || *q == '.') s = q + 1;
    size_t l = strlen(s);
    if (l < 8 || strcmp(s + l - 7, "BlendOp") != 0) return BM_NORMAL;
    l -= 7;
    for (int i = 0; i < BM_COUNT; i++)
        if (strlen(names[i]) == l && strncmp(s, names[i], l) == 0) return i;
    return BM_NORMAL;
}

static inline float fclamp01(float x) { return x < 0.f ? 0.f : (x > 1.f ? 1.f : x); }

static inline float blend_fn(int mode, float A, float B)
{
    switch (mode) {
    case BM_MULTIPLY:   return A * B;
    case BM_ADDITIVE:   return fclamp01(A + B);
    case BM_COLORBURN:  return B != 0.f ? fclamp01(1.f - (1.f - A) / B) : 0.f;
    case BM_COLORDODGE: return B != 1.f ? fclamp01(A / (1.f - B)) : 1.f;
    case BM_REFLECT:    return B != 1.f ? fclamp01((A * A) / (1.f - B)) : 1.f;
    case BM_GLOW:       return A != 1.f ? fclamp01((B * B) / (1.f - A)) : 1.f;
    case BM_OVERLAY:    return A < 0.5f ? 2.f * A * B : 1.f - 2.f * (1.f - A) * (1.f - B);
    case BM_DIFFERENCE: return fabsf(A - B);
    case BM_NEGATION:   return 1.f - fabsf(1.f - A - B);
    case BM_LIGHTEN:    return A > B ? A : B;
    case BM_DARKEN:     return A < B ? A : B;
    case BM_SCREEN:     return A + B - A * B;
    case BM_XOR:        return (float)((int)(A * 255.f + 0.5f) ^ (int)(B * 255.f + 0.5f)) / 255.f;
    default:            return B;
    }
}

/* Blend a layer (BGRA or BGR, honouring stride) onto the RGBA accumulator. */
static void composite(uint8_t *acc, uint32_t W, uint32_t H,
                      const uint8_t *src, size_t stride, int bpp, uint32_t lw, uint32_t lh,
                      int opacity, int mode)
{
    uint32_t w = lw < W ? lw : W, h = lh < H ? lh : H;
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *s = src + (size_t)y * stride;
        uint8_t *d = acc + (size_t)y * W * 4;
        for (uint32_t x = 0; x < w; x++, s += bpp, d += 4) {
            int sa = bpp == 4 ? s[3] : 255;
            if (opacity != 255) sa = (sa * opacity + 127) / 255;
            if (sa == 0) continue;
            uint8_t sr = s[2], sg = s[1], sb = s[0];
            int da = d[3];

            if (mode == BM_NORMAL) {
                if (sa == 255 || da == 0) { d[0] = sr; d[1] = sg; d[2] = sb; d[3] = (uint8_t)sa; continue; }
            } else if (da == 0) {            /* on an empty spot any mode gives the layer colour */
                d[0] = sr; d[1] = sg; d[2] = sb; d[3] = (uint8_t)sa; continue;
            }

            float a = da / 255.f, b = sa / 255.f;
            float x_ = a * b;                /* ab */
            float y_ = a - x_;               /* a - ab */
            float z_ = b - x_;               /* b - ab */
            float ta = y_ + b;               /* resulting alpha */
            float inv = 1.f / ta;
            const uint8_t dc[3] = { d[0], d[1], d[2] };
            const uint8_t sc[3] = { sr, sg, sb };
            for (int c = 0; c < 3; c++) {
                float A = dc[c] / 255.f, B = sc[c] / 255.f;
                float F = mode == BM_NORMAL ? B : blend_fn(mode, A, B);
                float v = (A * y_ + B * z_ + F * x_) * inv;
                int iv = (int)(v * 255.f + 0.5f);
                d[c] = (uint8_t)(iv < 0 ? 0 : iv > 255 ? 255 : iv);
            }
            int ia = (int)(ta * 255.f + 0.5f);
            d[3] = (uint8_t)(ia > 255 ? 255 : ia);
        }
    }
}

/* ---------- deferred pixel data ---------- */
typedef struct {
    const uint8_t *d;
    size_t         n, pos;
} Tail;

static int t_u32be(Tail *t, uint32_t *out)
{
    if (t->pos > t->n || t->n - t->pos < 4) return 0;
    const uint8_t *b = t->d + t->pos;
    *out = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
    t->pos += 4;
    return 1;
}

/* Read the header of a deferred block. If dst == NULL, just skip it. */
static PdnStatus read_deferred(Tail *t, uint64_t length, uint8_t *dst, char *err, size_t errlen)
{
#define BAD(st, ...) do { set_err(err, errlen, __VA_ARGS__); return (st); } while (0)
    if (t->pos >= t->n) BAD(PDN_ERR_TRUNCATED, "pixel data is missing");
    uint8_t format = t->d[t->pos++];
    uint32_t chunk;
    if (!t_u32be(t, &chunk)) BAD(PDN_ERR_TRUNCATED, "pixel data is missing");
    if (format > 1 || chunk == 0) BAD(PDN_ERR_UNSUPPORTED, "unknown pixel block format (%u)", format);
    uint64_t count = (length + chunk - 1) / chunk;
    if (count > 0xffffffffu || count > (uint64_t)(t->n - t->pos) / 8)
        BAD(PDN_ERR_TRUNCATED, "pixel data is missing");

    uint8_t *seen = NULL;
    if (dst) {
        seen = calloc((size_t)count, 1);
        if (!seen) BAD(PDN_ERR_MEMORY, "out of memory");
    }
    PdnStatus st = PDN_OK;
    for (uint64_t i = 0; i < count && st == PDN_OK; i++) {
        uint32_t num, size;
        if (!t_u32be(t, &num) || !t_u32be(t, &size)) {
            set_err(err, errlen, "pixel data is missing"); st = PDN_ERR_TRUNCATED; break;
        }
        if (size > t->n - t->pos) {
            set_err(err, errlen, "file is truncated inside a pixel block"); st = PDN_ERR_TRUNCATED; break;
        }
        const uint8_t *src = t->d + t->pos;
        t->pos += size;
        if (!dst) continue;
        if (num >= count || seen[num]) {
            set_err(err, errlen, "invalid pixel chunk number"); st = PDN_ERR_CORRUPT; break;
        }
        seen[num] = 1;
        uint64_t off = (uint64_t)num * chunk;
        uint64_t want = length - off < chunk ? length - off : chunk;
        if (format == 1) {
            if (size < want) { set_err(err, errlen, "pixel chunk is shorter than expected"); st = PDN_ERR_CORRUPT; break; }
            memcpy(dst + off, src, (size_t)want);
        } else {
            z_stream zs;
            memset(&zs, 0, sizeof zs);
            if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) {
                set_err(err, errlen, "zlib error"); st = PDN_ERR_MEMORY; break;
            }
            zs.next_in = (Bytef *)(uintptr_t)src;
            zs.avail_in = size;
            zs.next_out = dst + off;
            zs.avail_out = (uInt)want;
            int rc = inflate(&zs, Z_FINISH);
            uLong got = zs.total_out;
            inflateEnd(&zs);
            if ((rc != Z_STREAM_END && rc != Z_BUF_ERROR) || got != want) {
                set_err(err, errlen, "could not decompress a pixel chunk"); st = PDN_ERR_CORRUPT; break;
            }
        }
    }
    free(seen);
    return st;
#undef BAD
}

/* ---------- gzip of the whole stream (old format variant: 1f 8b after the header) ---------- */
#if defined(__GNUC__)
__attribute__((noinline))
#endif
static uint8_t *gunzip_all(const uint8_t *src, size_t n, size_t *out_len)
{
    z_stream zs;
    memset(&zs, 0, sizeof zs);
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) return NULL;
    size_t cap = n * 4 + 4096, len = 0;
    uint8_t *buf = malloc(cap);
    if (!buf) { inflateEnd(&zs); return NULL; }
    zs.next_in = (Bytef *)(uintptr_t)src;
    zs.avail_in = (uInt)n;
    int rc;
    do {
        if (len == cap) {
            if (cap > ((size_t)1 << 31)) { free(buf); inflateEnd(&zs); return NULL; }
            cap *= 2;
            uint8_t *nb = realloc(buf, cap);
            if (!nb) { free(buf); inflateEnd(&zs); return NULL; }
            buf = nb;
        }
        zs.next_out = buf + len;
        zs.avail_out = (uInt)(cap - len);
        rc = inflate(&zs, Z_NO_FLUSH);
        len = cap - zs.avail_out;
        if (rc == Z_BUF_ERROR && zs.avail_in == 0) break;
    } while (rc == Z_OK);
    inflateEnd(&zs);
    if (rc != Z_STREAM_END) { free(buf); return NULL; }
    *out_len = len;
    return buf;
}

/* ---------- public API ---------- */
int pdn_is_pdn(const uint8_t *data, size_t size)
{
    return size >= 4 && memcmp(data, "PDN3", 4) == 0;
}

const char *pdn_status_string(PdnStatus s)
{
    switch (s) {
    case PDN_OK:              return _("ok");
    case PDN_ERR_NOT_PDN:     return _("not a Paint.NET file");
    case PDN_ERR_TRUNCATED:   return _("file is truncated");
    case PDN_ERR_CORRUPT:     return _("file is damaged");
    case PDN_ERR_UNSUPPORTED: return _("unsupported file structure");
    case PDN_ERR_TOO_BIG:     return _("image is too large");
    case PDN_ERR_MEMORY:      return _("out of memory");
    }
    return _("error");
}

void pdn_image_free(PdnImage *img)
{
    if (!img) return;
    free(img->rgba);
    memset(img, 0, sizeof *img);
}

/* Offset of the XML start and the end of the header. */
static PdnStatus header_span(const uint8_t *d, size_t n, size_t *xml_off, size_t *xml_len)
{
    if (!pdn_is_pdn(d, n)) return PDN_ERR_NOT_PDN;
    if (n < 7) return PDN_ERR_TRUNCATED;
    size_t len = (size_t)d[4] | ((size_t)d[5] << 8) | ((size_t)d[6] << 16);
    if (len > n - 7) return PDN_ERR_TRUNCATED;
    *xml_off = 7;
    *xml_len = len;
    return PDN_OK;
}

/* Find the value of attribute name="..." in the XML (simple search, no full parser). */
/* Text inside quotes ("..." or '...') is skipped, so a name inside another attribute's value
 * (note='width="5"') is not taken for the attribute. The order of attributes does not matter. */
static const char *xml_attr(const char *xml, size_t len, const char *name, size_t *vlen)
{
    size_t nl = strlen(name);
    char quote = 0;
    for (size_t i = 0; i + nl + 2 < len; i++) {
        if (quote) { if (xml[i] == quote) quote = 0; continue; }
        if (xml[i] == '"' || xml[i] == '\'') { quote = xml[i]; continue; }
        if ((i == 0 || xml[i - 1] == ' ' || xml[i - 1] == '<' || xml[i - 1] == '\t' || xml[i - 1] == '\n') &&
            memcmp(xml + i, name, nl) == 0 && xml[i + nl] == '=' && xml[i + nl + 1] == '"') {
            const char *v = xml + i + nl + 2;
            size_t k = 0;
            while (i + nl + 2 + k < len && v[k] != '"') k++;
            *vlen = k;
            return v;
        }
    }
    return NULL;
}

/* Decimal number of at most vl characters (an attribute value is not NUL-terminated: it may end
 * exactly at the end of the buffer). Leading spaces are skipped, a non-digit stops the number,
 * values that do not fit are clamped to max. */
static uint32_t xml_uint(const char *v, size_t vl, uint32_t max)
{
    size_t i = 0;
    uint64_t x = 0;
    while (i < vl && (v[i] == ' ' || v[i] == '\t')) i++;
    for (; i < vl && v[i] >= '0' && v[i] <= '9'; i++) {
        x = x * 10 + (uint64_t)(v[i] - '0');
        if (x > max) return max;
    }
    return (uint32_t)x;
}

PdnStatus pdn_header_info(const uint8_t *data, size_t size,
                          uint32_t *width, uint32_t *height, int *layers)
{
    size_t off, len;
    PdnStatus st = header_span(data, size, &off, &len);
    if (st != PDN_OK) return st;
    const char *xml = (const char *)data + off;
    /* only the first tag (<pdnImage ...>): width/height of inner tags such as <thumb> are not the image's */
    char quote = 0;
    for (size_t i = 0; i < len; i++) {
        if (quote) { if (xml[i] == quote) quote = 0; }
        else if (xml[i] == '"' || xml[i] == '\'') quote = xml[i];
        else if (xml[i] == '>') { len = i; break; }
    }
    size_t vl;
    const char *v;
    if (width  && (v = xml_attr(xml, len, "width",  &vl))) *width  = xml_uint(v, vl, UINT32_MAX);
    if (height && (v = xml_attr(xml, len, "height", &vl))) *height = xml_uint(v, vl, UINT32_MAX);
    if (layers && (v = xml_attr(xml, len, "layers", &vl))) *layers = (int)xml_uint(v, vl, INT32_MAX);
    return PDN_OK;
}

static int b64val(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

PdnStatus pdn_embedded_thumbnail(const uint8_t *data, size_t size, uint8_t **png, size_t *png_len)
{
    size_t off, len;
    PdnStatus st = header_span(data, size, &off, &len);
    if (st != PDN_OK) return st;
    const char *xml = (const char *)data + off;
    size_t vl;
    const char *v = xml_attr(xml, len, "png", &vl);
    if (!v || vl < 8) return PDN_ERR_UNSUPPORTED;
    uint8_t *out = malloc(vl / 4 * 3 + 3);
    if (!out) return PDN_ERR_MEMORY;
    size_t o = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < vl; i++) {
        if (v[i] == '=') break;
        int x = b64val((unsigned char)v[i]);
        if (x < 0) continue;                    /* skip spaces and line breaks */
        acc = (acc << 6) | (uint32_t)x;
        bits += 6;
        if (bits >= 8) { bits -= 8; out[o++] = (uint8_t)(acc >> bits); }
    }
    if (o < 8 || memcmp(out, "\x89PNG", 4) != 0) { free(out); return PDN_ERR_CORRUPT; }
    *png = out;
    *png_len = o;
    return PDN_OK;
}

/* Resolution from the document metadata. Paint.NET 4/5 stores EXIF tags as strings like
 *   <exif id="282" len="8" type="5" value="BASE64" />
 * 282/283 - X/Y resolution (a fraction: two uint32 LE), 296 - unit (2 = inch, 3 = centimetre). */
static int exif_tag_bytes(const char *s, int tag, uint8_t *out, size_t cap, size_t *outn)
{
    char needle[32];
    snprintf(needle, sizeof needle, "<exif id=\"%d\"", tag);
    const char *t = strstr(s, needle);
    if (!t) return 0;
    const char *v = strstr(t, "value=\"");
    if (!v) return 0;
    v += 7;
    size_t o = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (; *v && *v != '"' && *v != '='; v++) {
        int x = b64val((unsigned char)*v);
        if (x < 0) continue;
        acc = (acc << 6) | (uint32_t)x;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o < cap) out[o++] = (uint8_t)(acc >> bits);
        }
    }
    *outn = o;
    return 1;
}

static void read_dpi(const P *p, Obj *doc, double *dpi_x, double *dpi_y)
{
    *dpi_x = *dpi_y = 0;
    const Value *mv = member(doc, "userMetadataItems");
    Obj *arr = mv ? deref(p, *mv) : NULL;
    if (!arr || arr->kind != K_ARRAY) return;
    int unit = 2;
    double x = 0, y = 0;
    for (uint32_t i = 0; i < arr->nvals; i++) {
        Obj *kv = deref(p, arr->vals[i]);
        const char *val = as_str(p, member(kv, "value"));
        if (!val) continue;
        uint8_t b[16];
        size_t n = 0;
        if (exif_tag_bytes(val, 296, b, sizeof b, &n) && n >= 2) unit = b[0] | (b[1] << 8);
        for (int tag = 282; tag <= 283; tag++) {
            if (exif_tag_bytes(val, tag, b, sizeof b, &n) && n >= 8) {
                uint32_t num = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
                uint32_t den = (uint32_t)b[4] | ((uint32_t)b[5] << 8) | ((uint32_t)b[6] << 16) | ((uint32_t)b[7] << 24);
                if (den) { if (tag == 282) x = (double)num / den; else y = (double)num / den; }
            }
        }
    }
    if (unit == 3) { x *= 2.54; y *= 2.54; }       /* dots per centimetre -> per inch */
    if (x > 0 && x <= 1e6) *dpi_x = x;
    if (y > 0 && y <= 1e6) *dpi_y = y;
    if (*dpi_x > 0 && *dpi_y <= 0) *dpi_y = *dpi_x;
    if (*dpi_y > 0 && *dpi_x <= 0) *dpi_x = *dpi_y;
}

typedef struct {
    int         visible;
    int         opacity;
    int         mode;
    Obj        *block;
    uint32_t    w, h;
    size_t      stride;
    int         bpp;
    int         needed;
    uint8_t    *buf;      /* unpacked layer pixels (BGRA) */
} LayerRef;

/* Layer pixels -> a document-sized BGRA buffer (excess is cropped, missing parts are transparent). */
static uint8_t *layer_to_doc(const LayerRef *L, uint32_t W, uint32_t H)
{
    uint8_t *d = calloc((size_t)W * H * 4, 1);
    if (!d) return NULL;
    uint32_t w = L->w < W ? L->w : W, h = L->h < H ? L->h : H;
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *s = L->buf + (size_t)y * L->stride;
        uint8_t *o = d + (size_t)y * W * 4;
        if (L->bpp == 4) memcpy(o, s, (size_t)w * 4);
        else for (uint32_t x = 0; x < w; x++, s += 3, o += 4) { o[0] = s[0]; o[1] = s[1]; o[2] = s[2]; o[3] = 255; }
    }
    return d;
}

static PdnStatus decode_impl(const uint8_t *data, size_t size, PdnImage *out, PdnDocument *docout,
                             char *err, size_t errlen, const uint8_t *layer_mask, int n_mask);

PdnStatus pdn_decode(const uint8_t *data, size_t size, PdnImage *out, char *err, size_t errlen)
{
    return decode_impl(data, size, out, NULL, err, errlen, NULL, 0);
}

PdnStatus pdn_decode_ex(const uint8_t *data, size_t size, PdnImage *out, char *err, size_t errlen,
                        const uint8_t *layer_mask, int n_mask)
{
    return decode_impl(data, size, out, NULL, err, errlen, layer_mask, n_mask);
}

PdnStatus pdn_decode_document(const uint8_t *data, size_t size, PdnDocument *doc, char *err, size_t errlen)
{
    return decode_impl(data, size, NULL, doc, err, errlen, NULL, 0);
}

void pdn_document_free(PdnDocument *doc)
{
    if (!doc) return;
    for (int i = 0; doc->layers && i < doc->n_layers; i++) {
        free(doc->layers[i].name);
        free(doc->layers[i].bgra);
    }
    free(doc->layers);
    memset(doc, 0, sizeof *doc);
}

/* "Whole document" mode (docout != NULL): each layer's pixels are kept, not blended. */
static PdnStatus decode_impl(const uint8_t *data, size_t size, PdnImage *out, PdnDocument *docout,
                             char *err, size_t errlen, const uint8_t *layer_mask, int n_mask)
{
    char dummy[4];
    if (!err || !errlen) { err = dummy; errlen = sizeof dummy; }
    char *volatile errv = err;
    const volatile size_t errlenv = errlen;
    err[0] = 0;
    if (out) memset(out, 0, sizeof *out);
    if (docout) memset(docout, 0, sizeof *docout);
    PdnLayer *volatile dl = NULL;

    P p;
    memset(&p, 0, sizeof p);
    LayerRef *volatile layers = NULL;
    uint8_t *volatile inflated = NULL;
    uint8_t *volatile acc = NULL;
    volatile int nlayers = 0;
    PdnStatus st = PDN_OK;

    /* --- header --- */
    size_t pos = 0;
    if (pdn_is_pdn(data, size)) {
        size_t off, len;
        st = header_span(data, size, &off, &len);
        if (st != PDN_OK) { snprintf(err, errlen, "%s", pdn_status_string(st)); return st; }
        pos = off + len;
    } else if (!(size >= 2 && data[0] == 0x1f && data[1] == 0x8b)) {
        set_err(err, errlen, "not a Paint.NET file (no PDN3 signature)");
        return PDN_ERR_NOT_PDN;
    }
    if (size < pos + 2) { set_err(err, errlen, "file is truncated"); return PDN_ERR_TRUNCATED; }

    const uint8_t *stream;
    size_t stream_len;
    int deferred_mode;
    if (data[pos] == 0x00 && data[pos + 1] == 0x01) {
        stream = data + pos + 2;
        stream_len = size - pos - 2;
        deferred_mode = 1;
    } else if (data[pos] == 0x1f && data[pos + 1] == 0x8b) {
        inflated = gunzip_all(data + pos, size - pos, &stream_len);
        if (!inflated) { set_err(err, errlen, "could not decompress the document"); return PDN_ERR_CORRUPT; }
        stream = inflated;
        deferred_mode = 0;
    } else {
        set_err(err, errlen, "unknown data format after the header");
        return PDN_ERR_UNSUPPORTED;
    }

    p.d = stream;
    p.n = stream_len;
    p.root = 1;

    if (setjmp(p.jb)) {
        st = p.status;
        snprintf(errv, errlenv, "%s", p.msg);
        goto cleanup;
    }

    /* --- parsing the NRBF graph --- */
    while (!p.ended) {
        p.depth = 0;
        (void)rec(&p);
    }

    Obj *doc = map_get(&p.objs, p.root);
    if (!doc || doc->kind != K_CLASS || !ends_with(doc->ci->name, "Document"))
        fail(&p, PDN_ERR_UNSUPPORTED, "the root object is not a Paint.NET document");

    int64_t W = as_int(member(doc, "width"), 0), H = as_int(member(doc, "height"), 0);
    if (W <= 0 || H <= 0 || W > (int64_t)MAX_SIDE || H > (int64_t)MAX_SIDE)
        fail(&p, PDN_ERR_CORRUPT, "invalid image size (%lld x %lld)", (long long)W, (long long)H);
    if ((uint64_t)W * (uint64_t)H > MAX_PIXELS)
        fail(&p, PDN_ERR_TOO_BIG, "image is too large (%lld x %lld)", (long long)W, (long long)H);

    Obj *list = deref(&p, member(doc, "layers") ? *member(doc, "layers") : (Value){V_NULL, {0}});
    if (!list) fail(&p, PDN_ERR_UNSUPPORTED, "the document has no layer list");
    const Value *itemsv = member(list, "_items");
    Obj *items = itemsv ? deref(&p, *itemsv) : NULL;
    int64_t count = as_int(member(list, "_size"), -1);
    if (!items || items->kind != K_ARRAY) fail(&p, PDN_ERR_UNSUPPORTED, "layer array not found");
    if (count < 0 || count > (int64_t)items->nvals) count = items->nvals;
    if (count == 0 || count > MAX_LAYERS) fail(&p, PDN_ERR_CORRUPT, "invalid number of layers (%lld)", (long long)count);
    nlayers = (int)count;

    layers = calloc((size_t)nlayers, sizeof *layers);
    if (!layers) fail(&p, PDN_ERR_MEMORY, "out of memory");
    if (docout) {
        dl = calloc((size_t)nlayers, sizeof *dl);
        if (!dl) fail(&p, PDN_ERR_MEMORY, "out of memory");
    }

    for (int i = 0; i < nlayers; i++) {
        LayerRef *L = &layers[i];
        Obj *lay = deref(&p, items->vals[i]);
        L->visible = 1; L->opacity = 255; L->mode = BM_NORMAL;
        if (!lay || lay->kind != K_CLASS) continue;       /* empty element - skip */

        /* layer properties: name, visibility, opacity, mode */
        Obj *props = NULL;
        const Value *pv = member_exact(lay, "Layer+properties");
        if (pv) props = deref(&p, *pv);
        if (!props) {
            pv = member_exact(lay, "properties");
            if (pv) props = deref(&p, *pv);
        }
        if (props) {
            if (docout) {
                const char *nm = as_str(&p, member(props, "name"));
                if (nm) {
                    dl[i].name = strdup(nm);
                    if (!dl[i].name) fail(&p, PDN_ERR_MEMORY, "out of memory");
                }
            }
            const Value *vis = member(props, "visible");
            if (vis) L->visible = as_int(vis, 1) != 0;
            const Value *op = member(props, "opacity");
            if (op) { int64_t o = as_int(op, 255); L->opacity = (int)(o < 0 ? 0 : o > 255 ? 255 : o); }
            const Value *bm = member(props, "blendMode");
            Obj *bmo = bm ? deref(&p, *bm) : NULL;
            if (bmo) {
                int64_t m = as_int(member(bmo, "value__"), 0);
                L->mode = (m >= 0 && m < BM_COUNT) ? (int)m : BM_NORMAL;
            } else {
                /* old variant: BitmapLayer.properties.blendOp - an object of class XxxBlendOp */
                const Value *bp = member_exact(lay, "properties");
                Obj *bpo = bp ? deref(&p, *bp) : NULL;
                const Value *bo = bpo ? member(bpo, "blendOp") : NULL;
                Obj *boo = bo ? deref(&p, *bo) : NULL;
                if (boo && boo->kind == K_CLASS) L->mode = blend_from_class_name(boo->ci->name);
            }
        }

        /* surface and pixel block */
        const Value *sv = member(lay, "surface");
        Obj *surf = sv ? deref(&p, *sv) : NULL;
        if (!surf) continue;
        L->w = (uint32_t)as_int(member(surf, "width"), 0);
        L->h = (uint32_t)as_int(member(surf, "height"), 0);
        L->stride = (size_t)as_int(member(surf, "stride"), 0);
        const Value *sc = member(surf, "scan0");
        Obj *blk = sc ? deref(&p, *sc) : NULL;
        if (!blk || blk->kind != K_CLASS || L->w == 0 || L->h == 0) continue;
        if (L->w > MAX_SIDE || L->h > MAX_SIDE || (uint64_t)L->w * L->h > MAX_PIXELS)
            fail(&p, PDN_ERR_TOO_BIG, "layer is too large");
        if (L->stride >= (size_t)L->w * 4)      L->bpp = 4;
        else if (L->stride >= (size_t)L->w * 3) L->bpp = 3;
        else fail(&p, PDN_ERR_CORRUPT, "invalid layer stride");
        L->block = blk;
        blk->owner = i;
        if (layer_mask) L->visible = i < n_mask && layer_mask[i] != 0;
        L->needed = docout ? 1 : (L->visible && L->opacity > 0);
    }
    if (docout)
        for (int i = 0; i < nlayers; i++) {
            dl[i].visible = layers[i].visible;
            dl[i].opacity = layers[i].opacity;
            dl[i].blend_mode = layers[i].mode;
            if (!layers[i].block) layers[i].needed = 0;      /* a layer without a surface is empty */
        }

    /* --- result accumulator --- */
    size_t acc_bytes = (size_t)W * (size_t)H * 4;
    if (!docout) {
        acc = calloc(acc_bytes, 1);
        if (!acc) fail(&p, PDN_ERR_MEMORY, "out of memory for the image");
    }

    /* --- pixels: blocks come in the order they appear in the stream --- */
    Tail tail = { stream, stream_len, p.pos };
    int next = 0;                         /* next layer to blend */
    char perr[160] = "";

    for (size_t b = 0; b < p.nblocks; b++) {
        Obj *blk = p.blocks[b];
        const Value *lv = member(blk, "length64");
        if (!lv) lv = member(blk, "length");
        int64_t length = as_int(lv, -1);
        if (length < 0) fail(&p, PDN_ERR_CORRUPT, "invalid pixel block length");
        if (as_int(member(blk, "hasParent"), 0)) continue;        /* nested block - has no data of its own */

        int idx = blk->owner;
        LayerRef *L = idx >= 0 ? &layers[idx] : NULL;
        int want = L && L->needed;
        if (want) {
            uint64_t need_bytes = (uint64_t)L->stride * (L->h - 1) + (uint64_t)L->w * (uint64_t)L->bpp;
            if ((uint64_t)length < need_bytes) fail(&p, PDN_ERR_CORRUPT, "pixel block is too small for the layer");
        }

        const Value *dv = member(blk, "deferred");
        if (as_int(dv, 0)) {
            if (!deferred_mode) fail(&p, PDN_ERR_CORRUPT, "deferred pixels in a compressed document");
            uint8_t *dst = NULL;
            if (want) {
                if ((uint64_t)length > (uint64_t)MAX_PIXELS * 4 + ((uint64_t)1 << 26)) fail(&p, PDN_ERR_TOO_BIG, "layer is too large");
                dst = malloc((size_t)length ? (size_t)length : 1);
                if (!dst) fail(&p, PDN_ERR_MEMORY, "out of memory for a layer");
            }
            st = read_deferred(&tail, (uint64_t)length, dst, perr, sizeof perr);
            if (st != PDN_OK) { free(dst); fail_text(&p, st, perr); }
            if (want) L->buf = dst;
        } else if (want) {
            const Value *pd = member(blk, "pointerData");
            Obj *po = pd ? deref(&p, *pd) : NULL;
            if (!po || po->kind != K_BYTES || po->nbytes < (size_t)length)
                fail(&p, PDN_ERR_UNSUPPORTED, "pixel block has no data");
            L->buf = malloc(po->nbytes ? po->nbytes : 1);
            if (!L->buf) fail(&p, PDN_ERR_MEMORY, "out of memory for a layer");
            memcpy(L->buf, po->bytes, po->nbytes);
        }

        /* blend everything that is ready, strictly bottom to top */
        while (next < nlayers && (!layers[next].needed || layers[next].buf)) {
            LayerRef *C = &layers[next];
            if (C->needed && docout) {
                dl[next].bgra = layer_to_doc(C, (uint32_t)W, (uint32_t)H);
                if (!dl[next].bgra) fail(&p, PDN_ERR_MEMORY, "out of memory for a layer");
                free(C->buf);
                C->buf = NULL;
                C->needed = 0;
            } else if (C->needed) {
                composite(acc, (uint32_t)W, (uint32_t)H, C->buf, C->stride, C->bpp, C->w, C->h, C->opacity, C->mode);
                free(C->buf);
                C->buf = NULL;
                C->needed = 0;
            }
            next++;
        }
    }
    /* layers whose data was never found */
    while (next < nlayers) {
        if (layers[next].needed && !layers[next].buf)
            fail(&p, PDN_ERR_CORRUPT, "layer %d has no pixel data", next + 1);
        if (layers[next].needed && !docout) {
            LayerRef *C = &layers[next];
            composite(acc, (uint32_t)W, (uint32_t)H, C->buf, C->stride, C->bpp, C->w, C->h, C->opacity, C->mode);
        }
        next++;
    }

    if (docout) {
        /* empty layers (without a surface) are transparent */
        for (int i = 0; i < nlayers; i++)
            if (!dl[i].bgra) {
                dl[i].bgra = calloc(acc_bytes, 1);
                if (!dl[i].bgra) fail(&p, PDN_ERR_MEMORY, "out of memory for a layer");
            }
        docout->width = (uint32_t)W;
        docout->height = (uint32_t)H;
        docout->n_layers = nlayers;
        read_dpi(&p, doc, &docout->dpi_x, &docout->dpi_y);
        docout->layers = dl;
        dl = NULL;
        st = PDN_OK;
        goto cleanup;
    }

    /* are there any translucent pixels */
    int has_alpha = 0;
    for (size_t i = 3; i < acc_bytes; i += 4)
        if (acc[i] != 255) { has_alpha = 1; break; }

    out->width = (uint32_t)W;
    out->height = (uint32_t)H;
    out->n_layers = nlayers;
    out->has_alpha = has_alpha;
    read_dpi(&p, doc, &out->dpi_x, &out->dpi_y);
    out->rgba = acc;
    acc = NULL;
    st = PDN_OK;

cleanup:
    if (dl) {
        for (int i = 0; i < nlayers; i++) { free(dl[i].name); free(dl[i].bgra); }
        free(dl);
    }
    if (layers) {
        for (int i = 0; i < nlayers; i++) free(layers[i].buf);
        free(layers);
    }
    free(acc);
    free(inflated);
    free(p.blocks);
    for (size_t i = 0; i < p.nallocs; i++) free(p.allocs[i]);
    free(p.allocs);
    map_free(&p.objs);
    map_free(&p.classes);
    return st;
}

/* ---------- document: flattening, rotations and flips ---------- */

PdnStatus pdn_document_flatten(const PdnDocument *doc, uint8_t **rgba, int *has_alpha)
{
    *rgba = NULL;
    if (!doc || !doc->width || !doc->height) return PDN_ERR_CORRUPT;
    size_t n = (size_t)doc->width * doc->height * 4;
    uint8_t *acc = calloc(n, 1);
    if (!acc) return PDN_ERR_MEMORY;
    for (int i = 0; i < doc->n_layers; i++) {
        const PdnLayer *L = &doc->layers[i];
        if (!L->visible || L->opacity <= 0 || !L->bgra) continue;
        int mode = L->blend_mode >= 0 && L->blend_mode < BM_COUNT ? L->blend_mode : BM_NORMAL;
        composite(acc, doc->width, doc->height, L->bgra, (size_t)doc->width * 4, 4,
                  doc->width, doc->height, L->opacity > 255 ? 255 : L->opacity, mode);
    }
    if (has_alpha) {
        *has_alpha = 0;
        for (size_t i = 3; i < n; i += 4)
            if (acc[i] != 255) { *has_alpha = 1; break; }
    }
    *rgba = acc;
    return PDN_OK;
}

static int transform_swaps(PdnTransform t)
{
    return t == PDN_TRANSFORM_ROT90 || t == PDN_TRANSFORM_ROT270 ||
           t == PDN_TRANSFORM_TRANSPOSE || t == PDN_TRANSFORM_TRANSVERSE;
}

void pdn_transform_source(PdnTransform t, uint32_t w, uint32_t h, uint32_t x, uint32_t y,
                          uint32_t *sx, uint32_t *sy)
{
    switch (t) {
    case PDN_TRANSFORM_ROT90:      *sx = y;         *sy = h - 1 - x; break;
    case PDN_TRANSFORM_ROT180:     *sx = w - 1 - x; *sy = h - 1 - y; break;
    case PDN_TRANSFORM_ROT270:     *sx = w - 1 - y; *sy = x;         break;
    case PDN_TRANSFORM_FLIP_H:     *sx = w - 1 - x; *sy = y;         break;
    case PDN_TRANSFORM_FLIP_V:     *sx = x;         *sy = h - 1 - y; break;
    case PDN_TRANSFORM_TRANSPOSE:  *sx = y;         *sy = x;         break;
    case PDN_TRANSFORM_TRANSVERSE: *sx = w - 1 - y; *sy = h - 1 - x; break;
    default:                       *sx = x;         *sy = y;         break;
    }
}

PdnStatus pdn_document_transform(PdnDocument *doc, PdnTransform t)
{
    if (!doc || t <= PDN_TRANSFORM_NONE || t >= PDN_TRANSFORM_COUNT) return PDN_OK;
    uint32_t w = doc->width, h = doc->height;
    int sw = transform_swaps(t);
    uint32_t ow = sw ? h : w, oh = sw ? w : h;
    size_t n = (size_t)w * h * 4;
    uint8_t **res = calloc((size_t)doc->n_layers, sizeof *res);
    if (!res) return PDN_ERR_MEMORY;
    for (int i = 0; i < doc->n_layers; i++) {
        res[i] = malloc(n ? n : 1);
        if (!res[i]) {
            for (int j = 0; j < i; j++) free(res[j]);
            free(res);
            return PDN_ERR_MEMORY;
        }
        const uint32_t *src = (const uint32_t *)(const void *)doc->layers[i].bgra;
        uint32_t *dst = (uint32_t *)(void *)res[i];
        for (uint32_t y = 0; y < oh; y++)
            for (uint32_t x = 0; x < ow; x++) {
                uint32_t sx, sy;
                pdn_transform_source(t, w, h, x, y, &sx, &sy);
                dst[(size_t)y * ow + x] = src[(size_t)sy * w + sx];
            }
    }
    for (int i = 0; i < doc->n_layers; i++) {
        free(doc->layers[i].bgra);
        doc->layers[i].bgra = res[i];
    }
    free(res);
    doc->width = ow;
    doc->height = oh;
    if (sw) { double d = doc->dpi_x; doc->dpi_x = doc->dpi_y; doc->dpi_y = d; }
    return PDN_OK;
}
