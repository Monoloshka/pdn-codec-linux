/*
 * io-pdn.c - модуль (кодек) gdk-pixbuf для файлов Paint.NET (.pdn).
 *
 * После установки и обновления loaders.cache любая программа на GTK/gdk-pixbuf
 * (Xviewer, Eye of GNOME, Nemo, Nautilus, Thunar, gThumb, ...) умеет открывать .pdn
 * так же, как .png или .jpg.
 *
 * SPDX-License-Identifier: MIT
 */
#define GDK_PIXBUF_ENABLE_BACKEND
#include <gdk-pixbuf/gdk-pixbuf-io.h>
#include <glib.h>
#include <string.h>

#include "pdn.h"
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
                            "Файл Paint.NET слишком большой");
        return FALSE;
    }
    g_byte_array_append(ctx->buf, buf, size);
    return TRUE;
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
                            "Пустой файл Paint.NET");
        goto out;
    }

    PdnStatus st = pdn_decode(ctx->buf->data, ctx->buf->len, &img, msg, sizeof msg);
    if (st != PDN_OK) {
        GdkPixbufError code = GDK_PIXBUF_ERROR_CORRUPT_IMAGE;
        if (st == PDN_ERR_MEMORY || st == PDN_ERR_TOO_BIG) code = GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY;
        else if (st == PDN_ERR_UNSUPPORTED || st == PDN_ERR_NOT_PDN) code = GDK_PIXBUF_ERROR_UNKNOWN_TYPE;
        g_set_error(error, GDK_PIXBUF_ERROR, code, "Paint.NET: %s", msg);
        goto out;
    }

    gint w = (gint)img.width, h = (gint)img.height;
    if (ctx->size_func) {
        ctx->size_func(&w, &h, ctx->user_data);
        if (w == 0 || h == 0) {
            g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_FAILED,
                                "Нулевой размер после масштабирования");
            pdn_image_free(&img);
            goto out;
        }
    }

    pb = pdn_image_to_pixbuf(&img);
    pdn_image_free(&img);
    if (!pb) {
        g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY,
                            "Не хватило памяти для изображения");
        goto out;
    }

    if (w != gdk_pixbuf_get_width(pb) || h != gdk_pixbuf_get_height(pb)) {
        GdkPixbuf *scaled = gdk_pixbuf_scale_simple(pb, w, h, GDK_INTERP_BILINEAR);
        g_object_unref(pb);
        pb = scaled;
        if (!pb) {
            g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY,
                                "Не хватило памяти для масштабирования");
            goto out;
        }
    }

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

G_MODULE_EXPORT void
fill_vtable(GdkPixbufModule *module)
{
    module->begin_load     = pdn_begin_load;
    module->stop_load      = pdn_stop_load;
    module->load_increment = pdn_load_increment;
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
    info->description = "Paint.NET image";
    info->mime_types  = mime_types;
    info->extensions  = extensions;
    info->flags       = GDK_PIXBUF_FORMAT_THREADSAFE;
    info->license     = "MIT";
}
