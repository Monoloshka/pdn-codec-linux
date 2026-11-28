/*
 * io-pdn.c - модуль (кодек) gdk-pixbuf для файлов Paint.NET (.pdn): чтение и запись.
 *
 * После установки и обновления loaders.cache любая программа на GTK/gdk-pixbuf
 * (Xviewer, Eye of GNOME, Nemo, Nautilus, Thunar, gThumb, обои Cinnamon/GNOME/MATE ...)
 * открывает и сохраняет .pdn так же, как .png или .jpg.
 *
 * Как и загрузчики PNG/JPEG, модуль:
 *   - отдаёт разрешение в параметрах "x-dpi" / "y-dpi" (gdk_pixbuf_get_option);
 *   - при сохранении понимает параметры "x-dpi", "y-dpi" и "compression" (0..9),
 *     а если они не заданы, берёт разрешение из параметров самого изображения.
 *
 * SPDX-License-Identifier: Zlib
 */
#define GDK_PIXBUF_ENABLE_BACKEND
#include <gdk-pixbuf/gdk-pixbuf-io.h>
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pdn.h"
#include "pdn-i18n.h"
#include "pdn-pixbuf.h"

#define MAX_FILE_SIZE ((gsize)1536 * 1024 * 1024)

typedef struct {
    GdkPixbufModuleSizeFunc     size_func;
    GdkPixbufModulePreparedFunc prepared_func;
    GdkPixbufModuleUpdatedFunc  updated_func;
    gpointer                    user_data;
    GByteArray                 *buf;
} PdnContext;

static gpointer
pdn_begin_load(GdkPixbufModuleSizeFunc size_func,
               GdkPixbufModulePreparedFunc prepared_func,
               GdkPixbufModuleUpdatedFunc updated_func,
               gpointer user_data, GError **error)
{
    (void)error;
    PdnContext *ctx = g_new0(PdnContext, 1);
    ctx->size_func = size_func;
    ctx->prepared_func = prepared_func;
    ctx->updated_func = updated_func;
    ctx->user_data = user_data;
    ctx->buf = g_byte_array_new();
    return ctx;
}

static gboolean
pdn_load_increment(gpointer data, const guchar *buf, guint size, GError **error)
{
    PdnContext *ctx = data;
    if ((gsize)ctx->buf->len + size > MAX_FILE_SIZE) {
        g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY,
                            _("The Paint.NET file is too large"));
        return FALSE;
    }
    g_byte_array_append(ctx->buf, buf, size);
    return TRUE;
}

static void
set_dpi_options(GdkPixbuf *pb, double dpi_x, double dpi_y)
{
    if (dpi_x <= 0 || dpi_y <= 0) return;
    /* как у загрузчика PNG: целое число точек на дюйм */
    gchar *x = g_strdup_printf("%d", (int)(dpi_x + 0.5));
    gchar *y = g_strdup_printf("%d", (int)(dpi_y + 0.5));
    gdk_pixbuf_set_option(pb, "x-dpi", x);
    gdk_pixbuf_set_option(pb, "y-dpi", y);
    g_free(x);
    g_free(y);
}

static gboolean
pdn_stop_load(gpointer data, GError **error)
{
    PdnContext *ctx = data;
    gboolean ok = FALSE;
    PdnImage img;
    char msg[256];
    GdkPixbuf *pb = NULL;

    if (ctx->buf->len == 0) {
        g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_CORRUPT_IMAGE,
                            _("The Paint.NET file is empty"));
        goto out;
    }

    PdnStatus st = pdn_decode(ctx->buf->data, ctx->buf->len, &img, msg, sizeof msg);
    if (st != PDN_OK) {
        GdkPixbufError code = GDK_PIXBUF_ERROR_CORRUPT_IMAGE;
        if (st == PDN_ERR_MEMORY || st == PDN_ERR_TOO_BIG) code = GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY;
        else if (st == PDN_ERR_UNSUPPORTED || st == PDN_ERR_NOT_PDN) code = GDK_PIXBUF_ERROR_UNKNOWN_TYPE;
        /* TRANSLATORS: %s is a detailed reason, e.g. "file is truncated" */
        g_set_error(error, GDK_PIXBUF_ERROR, code, _("Paint.NET: %s"), msg);
        goto out;
    }

    gint w = (gint)img.width, h = (gint)img.height;
    if (ctx->size_func) {
        ctx->size_func(&w, &h, ctx->user_data);
        if (w == 0 || h == 0) {
            /* вызывающий только спросил размер (gdk_pixbuf_get_file_info) */
            g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_FAILED,
                                _("Image size is zero after scaling"));
            pdn_image_free(&img);
            goto out;
        }
    }

    pb = pdn_image_to_pixbuf(&img);
    double dpi_x = img.dpi_x, dpi_y = img.dpi_y;
    pdn_image_free(&img);
    if (!pb) {
        g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY,
                            _("Not enough memory to load the image"));
        goto out;
    }

    if (w != gdk_pixbuf_get_width(pb) || h != gdk_pixbuf_get_height(pb)) {
        GdkPixbuf *scaled = gdk_pixbuf_scale_simple(pb, w, h, GDK_INTERP_BILINEAR);
        g_object_unref(pb);
        pb = scaled;
        if (!pb) {
            g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY,
                                _("Not enough memory to scale the image"));
            goto out;
        }
    }
    set_dpi_options(pb, dpi_x, dpi_y);

    if (ctx->prepared_func) ctx->prepared_func(pb, NULL, ctx->user_data);
    if (ctx->updated_func)
        ctx->updated_func(pb, 0, 0, gdk_pixbuf_get_width(pb), gdk_pixbuf_get_height(pb), ctx->user_data);
    ok = TRUE;

out:
    if (pb) g_object_unref(pb);
    g_byte_array_free(ctx->buf, TRUE);
    g_free(ctx);
    return ok;
}

/* ---------- сохранение ----------
 * Пишется однослойный документ: gdk-pixbuf передаёт плоскую картинку, слоёв в ней нет. */

static gboolean
parse_dpi(const gchar *key, const gchar *val, double *out, GError **error)
{
    gchar *end = NULL;
    double d = g_ascii_strtod(val, &end);
    if (end == val || *end || d <= 0 || d > 65536) {
        /* TRANSLATORS: first %s is the option name (x-dpi or y-dpi), second is the bad value */
        g_set_error(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_BAD_OPTION,
                    _("Paint.NET: %s must be a number from 1 to 65536, not \"%s\""), key, val);
        return FALSE;
    }
    *out = d;
    return TRUE;
}

static gboolean
parse_options(GdkPixbuf *pixbuf, gchar **keys, gchar **values, PdnEncodeOptions *o, GError **error)
{
    PdnEncodeOptions def = PDN_ENCODE_OPTIONS_INIT;
    *o = def;
    /* по умолчанию - разрешение, которое было у изображения при загрузке */
    const gchar *ox = gdk_pixbuf_get_option(pixbuf, "x-dpi");
    const gchar *oy = gdk_pixbuf_get_option(pixbuf, "y-dpi");
    if (ox) { double d = g_ascii_strtod(ox, NULL); if (d > 0 && d <= 65536) o->dpi_x = d; }
    if (oy) { double d = g_ascii_strtod(oy, NULL); if (d > 0 && d <= 65536) o->dpi_y = d; }

    for (int i = 0; keys && keys[i]; i++) {
        const gchar *k = keys[i], *v = values[i];
        if (!strcmp(k, "x-dpi")) {
            if (!parse_dpi(k, v, &o->dpi_x, error)) return FALSE;
        } else if (!strcmp(k, "y-dpi")) {
            if (!parse_dpi(k, v, &o->dpi_y, error)) return FALSE;
        } else if (!strcmp(k, "compression")) {
            gchar *end = NULL;
            gint64 c = g_ascii_strtoll(v, &end, 10);
            if (end == v || *end || c < 0 || c > 9) {
                g_set_error(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_BAD_OPTION,
                            _("Paint.NET: compression must be a number from 0 to 9, not \"%s\""), v);
                return FALSE;
            }
            o->compression = (int)c;
        }
        /* прочие параметры (например "quality" для JPEG) молча пропускаем, как и другие загрузчики */
    }
    return TRUE;
}

static gboolean
pdn_encode_pixbuf(GdkPixbuf *pixbuf, gchar **keys, gchar **values,
                  guint8 **data, gsize *len, GError **error)
{
    PdnEncodeOptions opts;
    if (!parse_options(pixbuf, keys, values, &opts, error)) return FALSE;

    guint8 *rgba = pdn_pixbuf_to_rgba(pixbuf);
    if (!rgba) {
        g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_UNKNOWN_TYPE,
                            _("Paint.NET: unsupported pixel format (8-bit RGB or RGBA is required)"));
        return FALSE;
    }
    char msg[256];
    uint8_t *out = NULL;
    size_t out_len = 0;
    PdnStatus st = pdn_encode(rgba, (uint32_t)gdk_pixbuf_get_width(pixbuf),
                              (uint32_t)gdk_pixbuf_get_height(pixbuf), &opts, &out, &out_len, msg, sizeof msg);
    g_free(rgba);
    if (st != PDN_OK) {
        g_set_error(error, GDK_PIXBUF_ERROR,
                    (st == PDN_ERR_MEMORY || st == PDN_ERR_TOO_BIG) ? GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY
                                                                    : GDK_PIXBUF_ERROR_FAILED,
                    _("Paint.NET: %s"), msg);
        return FALSE;
    }
    *data = out;
    *len = out_len;
    return TRUE;
}

static gboolean
pdn_save(FILE *f, GdkPixbuf *pixbuf, gchar **keys, gchar **values, GError **error)
{
    guint8 *data = NULL;
    gsize len = 0;
    if (!pdn_encode_pixbuf(pixbuf, keys, values, &data, &len, error)) return FALSE;
    gboolean ok = fwrite(data, 1, len, f) == len;
    free(data);
    if (!ok)
        g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_FAILED,
                            _("Paint.NET: could not write data to the file"));
    return ok;
}

static gboolean
pdn_save_to_callback(GdkPixbufSaveFunc save_func, gpointer user_data, GdkPixbuf *pixbuf,
                     gchar **keys, gchar **values, GError **error)
{
    guint8 *data = NULL;
    gsize len = 0;
    if (!pdn_encode_pixbuf(pixbuf, keys, values, &data, &len, error)) return FALSE;
    gboolean ok = TRUE;
    for (gsize off = 0; ok && off < len; ) {
        gsize n = len - off > 65536 ? 65536 : len - off;
        ok = save_func((const gchar *)data + off, n, error, user_data);
        off += n;
    }
    free(data);
    return ok;
}

#if GDK_PIXBUF_CHECK_VERSION(2, 36, 0)
static gboolean
pdn_is_save_option_supported(const gchar *option_key)
{
    return !strcmp(option_key, "x-dpi") || !strcmp(option_key, "y-dpi") ||
           !strcmp(option_key, "compression");
}
#endif

G_MODULE_EXPORT void
fill_vtable(GdkPixbufModule *module)
{
    module->begin_load               = pdn_begin_load;
    module->stop_load                = pdn_stop_load;
    module->load_increment           = pdn_load_increment;
    module->save                     = pdn_save;
    module->save_to_callback         = pdn_save_to_callback;
#if GDK_PIXBUF_CHECK_VERSION(2, 36, 0)
    module->is_save_option_supported = pdn_is_save_option_supported;   /* появилось в gdk-pixbuf 2.36 */
#endif
}

G_MODULE_EXPORT void
fill_info(GdkPixbufFormat *info)
{
    static GdkPixbufModulePattern signature[] = {
        { "PDN3", NULL, 100 },
        { NULL, NULL, 0 }
    };
    static gchar *mime_types[] = { "image/x-paintnet", NULL };
    static gchar *extensions[] = { "pdn", NULL };

    info->name        = "pdn";
    info->signature   = signature;
    /* Описание переводит сам gdk-pixbuf через домен из info->domain */
    info->domain      = GETTEXT_PACKAGE;
    info->description = (gchar *)N_("Paint.NET image");
    info->mime_types  = mime_types;
    info->extensions  = extensions;
    info->flags       = GDK_PIXBUF_FORMAT_WRITABLE | GDK_PIXBUF_FORMAT_THREADSAFE;
    info->license     = "Zlib";
}
