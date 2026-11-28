/*
 * pdn-thumbnailer - миниатюры и конвертация файлов Paint.NET (.pdn).
 *
 * Одна программа под тремя именами:
 *     pdn-thumbnailer [-s РАЗМЕР] [--full] INPUT OUTPUT.png   миниатюра (вызывают файловые менеджеры)
 *     pdn2png INPUT OUTPUT.png                                 .pdn -> .png в полном размере
 *     png2pdn INPUT OUTPUT.pdn                                 любая картинка -> однослойный .pdn
 *
 *   INPUT       путь или URI (file:///...), как передают Nemo/Nautilus/Thunar
 *   -s РАЗМЕР   максимальная сторона миниатюры в пикселях; 0 = полный размер
 *   --full      не использовать встроенную миниатюру, всегда сводить слои заново
 *   --layers 0,3  (отладка) показать только перечисленные слои, нумерация с 0 снизу
 *
 * Порядок работы миниатюр:
 *   1. Если нужна маленькая миниатюра и в файле есть встроенная (Paint.NET кладёт
 *      туда PNG до 256 px) - берём её: это мгновенно даже для огромных файлов.
 *   2. Иначе полностью декодируем файл и сводим слои.
 *   3. Если декодирование не удалось, но встроенная миниатюра есть - берём её.
 *
 * SPDX-License-Identifier: Zlib
 */
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "pdn.h"
#include "pdn-i18n.h"
#include "pdn-pixbuf.h"

#ifndef PDN_VERSION
#define PDN_VERSION "dev"
#endif

static const char *prog = "pdn-thumbnailer";

/* Сохранить PNG с разрешением (блок pHYs). Обычный gdk-pixbuf понимает x-dpi/y-dpi сам,
   а сборка на glycin (gdk-pixbuf 2.44+ в Arch и др.) - нет: тогда пишем PNG в память
   и вставляем pHYs сразу после IHDR (8 байт подписи + 25 байт IHDR). */
static gboolean save_png_dpi(GdkPixbuf *pb, const char *outpath, int dx, int dy, GError **err)
{
    GdkPixbufFormat *png = NULL;
    GSList *fl = gdk_pixbuf_get_formats();
    for (GSList *l = fl; l; l = l->next)
        if (!g_strcmp0(gdk_pixbuf_format_get_name(l->data), "png")) { png = l->data; break; }
    gboolean native = png && gdk_pixbuf_format_is_save_option_supported(png, "x-dpi");
    g_slist_free(fl);
    if (native) {
        gchar sx[32], sy[32];
        g_snprintf(sx, sizeof sx, "%d", dx);
        g_snprintf(sy, sizeof sy, "%d", dy);
        return gdk_pixbuf_save(pb, outpath, "png", err, "x-dpi", sx, "y-dpi", sy, NULL);
    }
    gchar *buf = NULL;
    gsize len = 0;
    if (!gdk_pixbuf_save_to_buffer(pb, &buf, &len, "png", err, NULL)) return FALSE;
    if (len < 33 || memcmp(buf + 12, "IHDR", 4) != 0) {   /* неожиданный PNG: пишем как есть */
        gboolean ok = g_file_set_contents(outpath, buf, len, err);
        g_free(buf);
        return ok;
    }
    guchar ph[21];
    uint32_t ppm_x = (uint32_t)(dx / 0.0254 + 0.5), ppm_y = (uint32_t)(dy / 0.0254 + 0.5);
    const uint32_t v[3] = { 9, ppm_x, ppm_y };
    for (int i = 0; i < 3; i++) {
        int o = i == 0 ? 0 : 4 + i * 4;
        ph[o] = v[i] >> 24; ph[o + 1] = v[i] >> 16; ph[o + 2] = v[i] >> 8; ph[o + 3] = v[i];
    }
    memcpy(ph + 4, "pHYs", 4);
    ph[16] = 1;                                   /* единица - метр */
    uint32_t crc = crc32(0L, ph + 4, 13);
    ph[17] = crc >> 24; ph[18] = crc >> 16; ph[19] = crc >> 8; ph[20] = crc;
    GByteArray *out = g_byte_array_sized_new(len + 21);
    g_byte_array_append(out, (guchar *)buf, 33);
    g_byte_array_append(out, ph, 21);
    g_byte_array_append(out, (guchar *)buf + 33, len - 33);
    gboolean ok = g_file_set_contents(outpath, (gchar *)out->data, out->len, err);
    g_byte_array_free(out, TRUE);
    g_free(buf);
    return ok;
}

static GdkPixbuf *pixbuf_from_png(const uint8_t *png, size_t len)
{
    GdkPixbufLoader *ld = gdk_pixbuf_loader_new_with_type("png", NULL);
    if (!ld) return NULL;
    GdkPixbuf *pb = NULL;
    if (gdk_pixbuf_loader_write(ld, png, len, NULL) && gdk_pixbuf_loader_close(ld, NULL)) {
        pb = gdk_pixbuf_loader_get_pixbuf(ld);
        if (pb) g_object_ref(pb);
    } else {
        gdk_pixbuf_loader_close(ld, NULL);
    }
    g_object_unref(ld);
    return pb;
}

static GdkPixbuf *fit(GdkPixbuf *pb, int size)
{
    if (size <= 0) return pb;
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    int m = w > h ? w : h;
    if (m <= size) return pb;                    /* увеличивать не нужно */
    int nw = (int)((double)w * size / m + 0.5), nh = (int)((double)h * size / m + 0.5);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    GdkPixbuf *out = gdk_pixbuf_scale_simple(pb, nw, nh, GDK_INTERP_BILINEAR);
    g_object_unref(pb);
    return out;
}

static void usage(FILE *to)
{
    fprintf(to, _("Usage:\n"
                  "  %s [-s SIZE] [--full] INPUT OUTPUT.png   make a thumbnail of a Paint.NET file\n"
                  "  pdn2png INPUT OUTPUT.png                 convert .pdn to .png at full size\n"
                  "  png2pdn INPUT OUTPUT.pdn                 convert any image to a one-layer .pdn\n"
                  "\n"
                  "Options:\n"
                  "  -s SIZE       largest side of the thumbnail in pixels (0 = full size)\n"
                  "  --full        ignore the thumbnail stored in the file, merge the layers again\n"
                  "  -h, --help    show this help\n"
                  "  --version     show the version\n"), prog);
}

/* png2pdn: любая картинка, которую понимает gdk-pixbuf, -> однослойный .pdn */
static int to_pdn(const char *in, const char *outpath)
{
    GFile *src = g_file_new_for_commandline_arg(in);
    gchar *path = g_file_get_path(src);
    g_object_unref(src);
    GError *e = NULL;
    GdkPixbuf *img = path ? gdk_pixbuf_new_from_file(path, &e) : NULL;
    g_free(path);
    if (!img) {
        /* TRANSLATORS: %1$s - program name, %2$s - file, %3$s - reason */
        fprintf(stderr, _("%s: cannot open %s: %s\n"), prog, in, e ? e->message : _("not a local file"));
        return 1;
    }
    GdkPixbuf *oriented = gdk_pixbuf_apply_embedded_orientation(img);   /* поворот из EXIF у JPEG */
    g_object_unref(img);
    img = oriented;

    /* разрешение исходной картинки, если оно было (PNG pHYs, JPEG JFIF/EXIF) */
    const gchar *dx = gdk_pixbuf_get_option(img, "x-dpi");
    const gchar *dy = gdk_pixbuf_get_option(img, "y-dpi");
    gboolean ok;
    if (dx && dy) ok = gdk_pixbuf_save(img, outpath, "pdn", &e, "x-dpi", dx, "y-dpi", dy, NULL);
    else ok = gdk_pixbuf_save(img, outpath, "pdn", &e, NULL);
    if (!ok && e && e->domain == GDK_PIXBUF_ERROR && e->code == GDK_PIXBUF_ERROR_UNKNOWN_TYPE) {
        /* модуль pdn ещё не установлен в систему (запуск из папки сборки) - пишем напрямую */
        g_clear_error(&e);
        guint8 *rgba = pdn_pixbuf_to_rgba(img);
        PdnEncodeOptions o = PDN_ENCODE_OPTIONS_INIT;
        if (dx) o.dpi_x = g_ascii_strtod(dx, NULL);
        if (dy) o.dpi_y = g_ascii_strtod(dy, NULL);
        uint8_t *data = NULL;
        size_t n = 0;
        char msg[256] = "";
        ok = rgba && pdn_encode(rgba, (uint32_t)gdk_pixbuf_get_width(img), (uint32_t)gdk_pixbuf_get_height(img),
                                &o, &data, &n, msg, sizeof msg) == PDN_OK
             && g_file_set_contents(outpath, (const gchar *)data, (gssize)n, &e);
        if (!ok && !e) g_set_error_literal(&e, G_FILE_ERROR, G_FILE_ERROR_FAILED, msg[0] ? msg : _("out of memory"));
        g_free(rgba);
        free(data);
    }
    g_object_unref(img);
    if (!ok) {
        fprintf(stderr, _("%s: cannot save %s: %s\n"), prog, outpath, e ? e->message : "?");
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "");
    int size = 256, force_full = 0;
    const char *in = NULL, *outpath = NULL;
    uint8_t mask[4096];
    int n_mask = -1;                              /* -1: брать видимость из файла */

    const char *base = strrchr(argv[0], '/');
    base = base ? base + 1 : argv[0];
    prog = base;
    const int is_pdn2png = !strcmp(base, "pdn2png");
    const int is_png2pdn = !strcmp(base, "png2pdn");
    if (is_pdn2png) { size = 0; force_full = 1; }

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { usage(stdout); return 0; }
        else if (!strcmp(argv[i], "--version")) { printf("%s %s\n", prog, PDN_VERSION); return 0; }
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) size = atoi(argv[++i]);
        else if (!strncmp(argv[i], "--size=", 7)) size = atoi(argv[i] + 7);
        else if (!strcmp(argv[i], "--full")) force_full = 1;
        else if (!strcmp(argv[i], "--layers") && i + 1 < argc) {
            /* отладка: --layers 0,3,5 показывает только эти слои (нумерация с 0, снизу) */
            memset(mask, 0, sizeof mask);
            n_mask = 0;
            for (char *tok = strtok(argv[++i], ","); tok; tok = strtok(NULL, ",")) {
                int idx = atoi(tok);
                if (idx >= 0 && idx < (int)sizeof mask) { mask[idx] = 1; if (idx + 1 > n_mask) n_mask = idx + 1; }
            }
            force_full = 1;
        }
        else if (!in) in = argv[i];
        else if (!outpath) outpath = argv[i];
    }
    if (!in || !outpath) {
        usage(stderr);
        return 2;
    }
    if (is_png2pdn) return to_pdn(in, outpath);

    GFile *f = g_file_new_for_commandline_arg(in);
    gchar *contents = NULL;
    gsize length = 0;
    GError *gerr = NULL;
    if (!g_file_load_contents(f, NULL, &contents, &length, NULL, &gerr)) {
        fprintf(stderr, _("%s: cannot read %s: %s\n"), prog, in, gerr->message);
        return 1;
    }
    g_object_unref(f);

    const uint8_t *data = (const uint8_t *)contents;
    GdkPixbuf *pb = NULL;
    if (!pdn_is_pdn(data, length)) {
        /* миниатюра файла .pdn, внутри которого другой формат (PNG, JPEG ...): файловый менеджер
         * выбрал нас по расширению, а картинку покажет модуль настоящего формата */
        if (!is_pdn2png && size > 0) {
            GdkPixbufLoader *l = gdk_pixbuf_loader_new();
            if (gdk_pixbuf_loader_write(l, (const guchar *)contents, length, NULL) && gdk_pixbuf_loader_close(l, NULL)) {
                GdkPixbuf *p = gdk_pixbuf_loader_get_pixbuf(l);
                if (p) pb = g_object_ref(p);
            } else {
                gdk_pixbuf_loader_close(l, NULL);
            }
            g_object_unref(l);
        }
        if (!pb) {
            /* TRANSLATORS: %1$s - program name, %2$s - file name */
            fprintf(stderr, _("%s: %s is not a Paint.NET file\n"), prog, in);
            return 1;
        }
        g_free(contents);
        contents = NULL;
        length = 0;
        data = NULL;
    }

    uint8_t *tpng = NULL;
    size_t tlen = 0;
    double dpi_x = 0, dpi_y = 0;
    int have_thumb = data && pdn_embedded_thumbnail(data, length, &tpng, &tlen) == PDN_OK;

    /* 1. встроенная миниатюра - если просят маленькую */
    if (have_thumb && !force_full && size > 0) {
        GdkPixbuf *t = pixbuf_from_png(tpng, tlen);
        if (t) {
            int m = gdk_pixbuf_get_width(t) > gdk_pixbuf_get_height(t) ? gdk_pixbuf_get_width(t)
                                                                      : gdk_pixbuf_get_height(t);
            uint32_t fw = 0, fh = 0;
            pdn_header_info(data, length, &fw, &fh, NULL);
            uint32_t fm = fw > fh ? fw : fh;
            /* годится, если запрошенный размер не больше миниатюры
               или сама картинка не больше миниатюры */
            if (size <= m || (fm && fm <= (uint32_t)m)) pb = t;
            else g_object_unref(t);
        }
    }

    /* 2. полное декодирование */
    if (!pb) {
        PdnImage img;
        char msg[256];
        PdnStatus st = pdn_decode_ex(data, length, &img, msg, sizeof msg,
                                     n_mask >= 0 ? mask : NULL, n_mask < 0 ? 0 : n_mask);
        if (st == PDN_OK) {
            pb = pdn_image_to_pixbuf(&img);
            dpi_x = img.dpi_x;
            dpi_y = img.dpi_y;
            pdn_image_free(&img);
        } else {
            fprintf(stderr, "%s: %s\n", prog, msg);
            /* 3. запасной вариант - встроенная миниатюра */
            if (have_thumb) pb = pixbuf_from_png(tpng, tlen);
        }
    }

    free(tpng);
    g_free(contents);
    if (!pb) return 1;

    pb = fit(pb, size);
    gboolean saved = FALSE;
    if (pb) {
        if (size <= 0 && dpi_x > 0 && dpi_y > 0) {
            /* pdn2png: переносим разрешение в PNG (блок pHYs) */
            saved = save_png_dpi(pb, outpath, (int)(dpi_x + 0.5), (int)(dpi_y + 0.5), &gerr);
        } else {
            saved = gdk_pixbuf_save(pb, outpath, "png", &gerr, NULL);
        }
    }
    if (!saved) {
        fprintf(stderr, _("%s: cannot save %s: %s\n"), prog, outpath,
                gerr ? gerr->message : _("scaling failed"));
        return 1;
    }
    g_object_unref(pb);
    return 0;
}
