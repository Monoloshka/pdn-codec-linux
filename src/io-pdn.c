/*
 * io-pdn.c - gdk-pixbuf module for Paint.NET files (.pdn): reading and writing.
 *
 * Once installed and loaders.cache is updated, any GTK/gdk-pixbuf program
 * (Xviewer, Eye of GNOME, Nemo, Nautilus, Thunar, gThumb, Cinnamon/GNOME/MATE wallpapers ...)
 * opens and saves .pdn just like .png or .jpg.
 *
 * Like the PNG/JPEG loaders, the module:
 *   - reports the resolution in the "x-dpi" / "y-dpi" options (gdk_pixbuf_get_option);
 *   - understands the "x-dpi", "y-dpi" and "compression" (0..9) options when saving,
 *     and if they are not given, takes the resolution from the image's own options;
 *   - saves a rotated or flipped multi-layer file with all its layers (pdn_keep.c),
 *     other edits as a separate top layer "Edits",
 *     and shows a desktop notification if the layers cannot be kept.
 *
 * SPDX-License-Identifier: Zlib
 */
#define GDK_PIXBUF_ENABLE_BACKEND
#include <gdk-pixbuf/gdk-pixbuf-io.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pdn.h"
#include "pdn-i18n.h"
#include "pdn-pixbuf.h"
#include "pdn_keep.h"

static void warn_if_saved_elsewhere(const guint8 *data, gsize len, int n_layers);
/* the program has already saved .pdn through this module, so it does not lose layers */
static gint saved_through_loader;

#include <gio/gio.h>

#define MAX_FILE_SIZE ((gsize)1536 * 1024 * 1024)

typedef struct {
    GdkPixbufModuleSizeFunc     size_func;
    GdkPixbufModulePreparedFunc prepared_func;
    GdkPixbufModuleUpdatedFunc  updated_func;
    gpointer                    user_data;
    GByteArray                 *buf;
    int                         sized;      /* 0 - not known yet, 1 - size from the header reported, -1 - no header */
    guint32                     hdr_w, hdr_h;
    gint                        req_w, req_h;   /* size requested by the caller */
    gboolean                    info_only;  /* only the size was asked for (gdk_pixbuf_get_file_info) */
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
    if (ctx->info_only) return TRUE;            /* the size has been reported, the rest is not needed */
    g_byte_array_append(ctx->buf, buf, size);

    /* Report the size as soon as the XML header is read (like the PNG module after IHDR):
     * file "Properties" and wallpaper lists do not wait for all layers to be decoded, and a file
     * with damaged layers still shows its size. */
    if (ctx->sized == 0 && ctx->buf->len >= 7) {
        const guint8 *d = ctx->buf->data;
        if (!pdn_is_pdn(d, ctx->buf->len)) {
            ctx->sized = -1;
        } else {
            gsize need = 7 + ((gsize)d[4] | ((gsize)d[5] << 8) | ((gsize)d[6] << 16));
            if (ctx->buf->len >= need) {
                guint32 w = 0, h = 0;
                ctx->sized = -1;
                if (pdn_header_info(d, ctx->buf->len, &w, &h, NULL) == PDN_OK &&
                    w > 0 && h > 0 && w <= 65535 && h <= 65535) {
                    gint rw = (gint)w, rh = (gint)h;
                    if (ctx->size_func) ctx->size_func(&rw, &rh, ctx->user_data);
                    ctx->hdr_w = w;
                    ctx->hdr_h = h;
                    ctx->req_w = rw;
                    ctx->req_h = rh;
                    ctx->sized = 1;
                    if (rw <= 0 || rh <= 0) ctx->info_only = TRUE;
                }
            }
        }
    }
    return TRUE;
}

static void
set_dpi_options(GdkPixbuf *pb, double dpi_x, double dpi_y)
{
    if (dpi_x <= 0 || dpi_y <= 0) return;
    /* like the PNG loader: an integer number of dots per inch */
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

    if (ctx->info_only) {
        /* the caller only asked for the size (gdk_pixbuf_get_file_info): already answered */
        g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_FAILED,
                            _("Image size is zero after scaling"));
        goto out;
    }
    if (ctx->buf->len == 0) {
        g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_CORRUPT_IMAGE,
                            _("The Paint.NET file is empty"));
        goto out;
    }

    PdnStatus st = pdn_decode(ctx->buf->data, ctx->buf->len, &img, msg, sizeof msg);
    if (st == PDN_ERR_NOT_PDN && (pb = pdn_load_foreign(ctx->buf->data, ctx->buf->len)) != NULL) {
        /* a file with the .pdn extension but PNG/JPEG/... inside: programs pick the module by the type
         * detected from the extension, so hand the data over to the module of the real format
         * (only common formats, see pdn_load_foreign) */
        gint w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
        if (ctx->size_func) {
            ctx->size_func(&w, &h, ctx->user_data);
            if (w == 0 || h == 0) {
                g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_FAILED,
                                    _("Image size is zero after scaling"));
                goto out;
            }
        }
        if (w != gdk_pixbuf_get_width(pb) || h != gdk_pixbuf_get_height(pb)) {
            GdkPixbuf *scaled = gdk_pixbuf_scale_simple(pb, w, h, GDK_INTERP_BILINEAR);
            if (scaled) gdk_pixbuf_copy_options(pb, scaled);
            g_object_unref(pb);
            pb = scaled;
            if (!pb) {
                g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY,
                                    _("Not enough memory to scale the image"));
                goto out;
            }
        }
        if (ctx->prepared_func) ctx->prepared_func(pb, NULL, ctx->user_data);
        if (ctx->updated_func)
            ctx->updated_func(pb, 0, 0, gdk_pixbuf_get_width(pb), gdk_pixbuf_get_height(pb), ctx->user_data);
        ok = TRUE;
        goto out;
    }
    if (st != PDN_OK) {
        GdkPixbufError code = GDK_PIXBUF_ERROR_CORRUPT_IMAGE;
        if (st == PDN_ERR_MEMORY || st == PDN_ERR_TOO_BIG) code = GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY;
        else if (st == PDN_ERR_UNSUPPORTED || st == PDN_ERR_NOT_PDN) code = GDK_PIXBUF_ERROR_UNKNOWN_TYPE;
        /* TRANSLATORS: %s is a detailed reason, e.g. "file is truncated" */
        g_set_error(error, GDK_PIXBUF_ERROR, code, _("Paint.NET: %s"), msg);
        goto out;
    }

    gint w = (gint)img.width, h = (gint)img.height;
    if (ctx->sized == 1) {
        /* the size was agreed from the header. If the header lied about the size: a caller that
         * wanted the natural size gets the real one, any other caller gets the real picture fitted
         * into the box it asked for. Never multiply by the header's ratio: a header claiming 1x1
         * for an 800x600 picture would turn a 128 px thumbnail request into 102400 x 76800. */
        w = ctx->req_w;
        h = ctx->req_h;
        if (img.width != ctx->hdr_w || img.height != ctx->hdr_h) {
            if ((guint32)ctx->req_w == ctx->hdr_w && (guint32)ctx->req_h == ctx->hdr_h) {
                w = (gint)img.width;
                h = (gint)img.height;
            } else {
                double s = MIN((double)ctx->req_w / img.width, (double)ctx->req_h / img.height);
                w = (gint)MAX(1.0, img.width * s + 0.5);
                h = (gint)MAX(1.0, img.height * s + 0.5);
            }
        }
    } else if (ctx->size_func) {
        ctx->size_func(&w, &h, ctx->user_data);
        if (w == 0 || h == 0) {
            /* the caller only asked for the size (gdk_pixbuf_get_file_info) */
            g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_FAILED,
                                _("Image size is zero after scaling"));
            pdn_image_free(&img);
            goto out;
        }
    }

    /* a multi-layer file opened at full size (not a thumbnail): remember it so that rotation keeps the layers */
    if (img.n_layers > 1 && w == (gint)img.width && h == (gint)img.height) {
        pdn_keep_remember(ctx->buf->data, ctx->buf->len, img.rgba, img.width, img.height, img.n_layers);
        warn_if_saved_elsewhere(ctx->buf->data, ctx->buf->len, img.n_layers);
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

/* ---------- saving ----------
 * gdk-pixbuf passes a flat picture. If it is a rotation/flip of a recently opened multi-layer
 * file, all its layers are written (pdn_keep.c), otherwise one layer. */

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
    /* by default - the resolution the image had when it was loaded */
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
        /* other options (e.g. "quality" for JPEG) are silently ignored, like other loaders do */
    }
    return TRUE;
}

/* Desktop notification (org.freedesktop.Notifications). The save itself is not cancelled. */
static void
desktop_notify(const char *icon, const char *summary, const char *body, gboolean warn)
{
    if (warn) g_warning("%s: %s", summary, body);
    else g_message("%s: %s", summary, body);
    if (g_getenv("PDN_NO_NOTIFY")) return;

    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (bus) {
        GVariantBuilder actions, hints;
        g_variant_builder_init(&actions, G_VARIANT_TYPE("as"));
        g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&hints, "{sv}", "urgency", g_variant_new_byte(warn ? 1 : 0));
        GVariant *r = g_dbus_connection_call_sync(bus, "org.freedesktop.Notifications",
            "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
            g_variant_new("(susssasa{sv}i)", "pdn-pixbuf", 0u, icon, summary, body,
                          &actions, &hints, warn ? 15000 : 8000),
            G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
        if (r) g_variant_unref(r);
        g_object_unref(bus);
    }
}

/* the layers of the original file were merged */
static void
notify_layers_lost(int n_layers)
{
    /* TRANSLATORS: desktop notification title */
    const char *summary = _("Paint.NET layers were merged");
    /* TRANSLATORS: desktop notification text, %d is the number of layers in the original file */
    gchar *body = g_strdup_printf(_("The changes could not be stored as a separate layer (part of the image was "
                                    "made more transparent), so the image was saved as a single layer. The %d "
                                    "layers of the original file were merged into one and can no longer be "
                                    "edited separately."), n_layers);
    desktop_notify("dialog-warning", summary, body, TRUE);
    g_free(body);
}

/* the edits were written as a separate top layer */
static void
notify_edits_layer(int n_layers, const char *layer_name)
{
    /* TRANSLATORS: desktop notification title */
    const char *summary = _("Paint.NET: changes saved on a new layer");
    /* TRANSLATORS: desktop notification text; %d is the number of layers, %s is the layer name */
    gchar *body = g_strdup_printf(_("The %d layers of the file were kept, and the changes were saved as a "
                                    "separate top layer \"%s\". It can be edited, hidden or deleted in Paint.NET."),
                                  n_layers, layer_name);
    desktop_notify("dialog-information", summary, body, FALSE);
    g_free(body);
}

/* ---------- programs that save .pdn BYPASSING the loader ----------
 *
 * Drawing (com.github.maoschanz.drawing) opens .pdn through this module, but writes a file with an
 * extension it does not know as PNG - the loader is not called on save and the layers are lost.
 * Drawing itself is not touched. The module runs inside the Drawing process, so it remembers which
 * multi-layer file is open (path and original bytes), and when the program exits it checks the file:
 * if it now contains PNG, the file is rewritten as a real .pdn - the original layers plus the edits
 * as a separate top layer "Edits" (pdn_keep_encode_against). While the program is open the file is
 * left alone: otherwise Drawing would offer to "reload the changed file" and could lose unsaved work.
 * If the program has already saved through the module (a patched Drawing), this is not needed. */

typedef struct {
    gchar  *path;
    guint8 *orig;
    gsize   len;
} Watched;

static GPtrArray *watched;              /* Watched*, guarded by watch_mu */
static GMutex watch_mu;

static gboolean
is_saved_elsewhere_app(void)
{
    const char *prg = g_get_prgname();
    return prg && (!strcmp(prg, "drawing") || !strcmp(prg, "com.github.maoschanz.drawing"));
}

/* Path of the file gdk_pixbuf_new_from_file is reading right now: it is still open in this process.
 * Look among the open descriptors for a .pdn file of the same size and with the same beginning. */
static gchar *
find_open_path(const guint8 *data, gsize len)
{
    GDir *dir = g_dir_open("/proc/self/fd", 0, NULL);
    if (!dir) return NULL;
    gchar *found = NULL;
    const gchar *name;
    while (!found && (name = g_dir_read_name(dir))) {
        gchar *link = g_build_filename("/proc/self/fd", name, NULL);
        gchar *target = g_file_read_link(link, NULL);
        g_free(link);
        if (target && g_str_has_prefix(target, "/")) {
            gchar *low = g_ascii_strdown(target, -1);
            GStatBuf st;
            if (g_str_has_suffix(low, ".pdn") && g_stat(target, &st) == 0 && (gsize)st.st_size == len) {
                FILE *f = fopen(target, "rb");
                if (f) {
                    guint8 head[4096];
                    size_t n = fread(head, 1, MIN(sizeof head, len), f);
                    fclose(f);
                    if (n == MIN(sizeof head, len) && !memcmp(head, data, n)) found = g_strdup(target);
                }
            }
            g_free(low);
        }
        g_free(target);
    }
    g_dir_close(dir);
    return found;
}

/* Write bytes to a file atomically (through a temporary file), keeping the permissions. */
static gboolean
replace_file(const gchar *path, const guint8 *data, gsize len)
{
    GStatBuf st;
    int mode = g_stat(path, &st) == 0 ? (int)(st.st_mode & 07777) : 0644;
#if GLIB_CHECK_VERSION(2, 66, 0)
    return g_file_set_contents_full(path, (const gchar *)data, (gssize)len,
                                    G_FILE_SET_CONTENTS_CONSISTENT, mode, NULL);
#else
    gboolean ok = g_file_set_contents(path, (const gchar *)data, (gssize)len, NULL);
    if (ok) g_chmod(path, mode);
    return ok;
#endif
}

/* The file was written bypassing the loader (as PNG): rewrite it as .pdn against the original document. */
static void
repair_one(const Watched *w)
{
    gchar *now = NULL;
    gsize now_len = 0;
    if (!g_file_get_contents(w->path, &now, &now_len, NULL)) return;
    /* Only the case this exists for: Drawing wrote PNG in place of the .pdn. Anything else (still
     * .pdn, or some other content put there by another program) is left alone and is never fed to
     * other image loaders from an exit handler. */
    if (now_len < 8 || memcmp(now, "\x89PNG\r\n\x1a\n", 8) != 0) { g_free(now); return; }

    GdkPixbufLoader *ld = gdk_pixbuf_loader_new_with_type("png", NULL);
    if (!ld) { g_free(now); return; }
    gboolean ok = gdk_pixbuf_loader_write(ld, (const guchar *)now, now_len, NULL);
    ok = gdk_pixbuf_loader_close(ld, NULL) && ok;
    g_free(now);
    GdkPixbuf *pb = ok ? gdk_pixbuf_loader_get_pixbuf(ld) : NULL;
    GdkPixbufFormat *fmt = gdk_pixbuf_loader_get_format(ld);
    gchar *fname = fmt ? gdk_pixbuf_format_get_name(fmt) : NULL;
    if (!pb || !fname || !strcmp(fname, "pdn")) { g_free(fname); g_object_unref(ld); return; }
    g_free(fname);

    guint8 *rgba = pdn_pixbuf_to_rgba(pb);
    uint32_t pw = (uint32_t)gdk_pixbuf_get_width(pb), ph = (uint32_t)gdk_pixbuf_get_height(pb);
    g_object_unref(ld);
    if (!rgba) return;

    PdnEncodeOptions opts = PDN_ENCODE_OPTIONS_INIT;
    uint8_t *out = NULL;
    size_t out_len = 0;
    int n_layers = 0;
    const char *edit_name = _("Edits");
    PdnKeepResult kr = pdn_keep_encode_against(w->orig, w->len, rgba, pw, ph, &opts, edit_name,
                                               &out, &out_len, &n_layers);
    if (kr != PDN_KEEP_SAVED && kr != PDN_KEEP_SAVED_EDITS) {
        /* the edit cannot be stored as a layer (eraser, crop): at least a real single-layer .pdn */
        free(out);
        out = NULL;
        if (pdn_encode(rgba, pw, ph, &opts, &out, &out_len, NULL, 0) != PDN_OK) { free(out); g_free(rgba); return; }
    }
    g_free(rgba);
    if (replace_file(w->path, out, out_len)) {
        if (kr == PDN_KEEP_SAVED_EDITS) notify_edits_layer(n_layers, edit_name);
        else if (kr != PDN_KEEP_SAVED) notify_layers_lost(n_layers);
    }
    free(out);
}

static void
repair_all_at_exit(void)
{
    g_mutex_lock(&watch_mu);
    if (watched && !g_atomic_int_get(&saved_through_loader))
        for (guint i = 0; i < watched->len; i++) repair_one(g_ptr_array_index(watched, i));
    g_mutex_unlock(&watch_mu);
}

static void
warn_if_saved_elsewhere(const guint8 *data, gsize len, int n_layers)
{
    if (!is_saved_elsewhere_app() || g_atomic_int_get(&saved_through_loader)) return;
    if (g_getenv("PDN_NO_REPAIR")) return;

    gchar *path = find_open_path(data, len);
    if (path) {
        g_mutex_lock(&watch_mu);
        if (!watched) {
            watched = g_ptr_array_new();
            atexit(repair_all_at_exit);
        }
        Watched *w = NULL;
        for (guint i = 0; i < watched->len; i++) {
            Watched *x = g_ptr_array_index(watched, i);
            if (!strcmp(x->path, path)) { w = x; break; }
        }
        if (!w) {
            w = g_new0(Watched, 1);
            w->path = path;
            g_ptr_array_add(watched, w);
        } else {
            g_free(path);
            g_free(w->orig);
        }
        w->orig = g_try_malloc(len ? len : 1);
        if (w->orig) memcpy(w->orig, data, len);
        w->len = w->orig ? len : 0;
        g_mutex_unlock(&watch_mu);
        return;
    }

    /* the path could not be found - then at least warn on opening */
    /* TRANSLATORS: desktop notification title */
    const char *summary = _("Paint.NET layers will be lost when saving");
    /* TRANSLATORS: desktop notification text; %s is the program name, %d is the number of layers */
    gchar *body = g_strdup_printf(_("%s saves .pdn files as PNG pictures. If you save this file, its %d layers "
                                    "will be merged into one. To keep the original with its layers, save the "
                                    "result under a different name, for example with the .png extension."),
                                  "Drawing", n_layers);
    desktop_notify("dialog-warning", summary, body, TRUE);
    g_free(body);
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
    uint32_t pw = (uint32_t)gdk_pixbuf_get_width(pixbuf), ph = (uint32_t)gdk_pixbuf_get_height(pixbuf);
    int n_layers = 0;
    /* TRANSLATORS: name of the layer that receives the changes made to a multi-layer image */
    const char *edit_name = _("Edits");
    PdnKeepResult kr = pdn_keep_encode(rgba, pw, ph, &opts, edit_name, &out, &out_len, &n_layers);
    g_atomic_int_set(&saved_through_loader, 1);
    if (kr == PDN_KEEP_SAVED || kr == PDN_KEEP_SAVED_EDITS) {
        g_free(rgba);
        if (kr == PDN_KEEP_SAVED_EDITS) notify_edits_layer(n_layers, edit_name);
        *data = out;
        *len = out_len;
        return TRUE;
    }
    PdnStatus st = pdn_encode(rgba, pw, ph, &opts, &out, &out_len, msg, sizeof msg);
    g_free(rgba);
    if (st == PDN_OK && kr == PDN_KEEP_LAYERS_LOST) notify_layers_lost(n_layers);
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
    module->is_save_option_supported = pdn_is_save_option_supported;   /* appeared in gdk-pixbuf 2.36 */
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
    /* gdk-pixbuf translates the description itself using the domain in info->domain */
    info->domain      = GETTEXT_PACKAGE;
    info->description = (gchar *)N_("Paint.NET image");
    info->mime_types  = mime_types;
    info->extensions  = extensions;
    info->flags       = GDK_PIXBUF_FORMAT_WRITABLE | GDK_PIXBUF_FORMAT_THREADSAFE;
    info->license     = "Zlib";
}
