/*
 * pdn-thumbnailer - делает PNG-миниатюру из файла Paint.NET (.pdn).
 *
 * Использование:
 *     pdn-thumbnailer [-s РАЗМЕР] [--full] INPUT OUTPUT.png
 *     pdn2png INPUT OUTPUT.png          (та же программа под другим именем: полный размер)
 *
 *   INPUT       путь или URI (file:///...), как передают Nemo/Nautilus/Thunar
 *   -s РАЗМЕР   максимальная сторона миниатюры в пикселях; 0 = полный размер
 *               (тогда это просто конвертер .pdn -> .png)
 *   --full      не использовать встроенную миниатюру, всегда сводить слои заново
 *   --layers 0,3  (отладка) показать только перечисленные слои, нумерация с 0 снизу
 *
 * Порядок работы:
 *   1. Если нужна маленькая миниатюра и в файле есть встроенная (Paint.NET кладёт
 *      туда PNG до 256 px) - берём её: это мгновенно даже для огромных файлов.
 *   2. Иначе полностью декодируем файл и сводим слои.
 *   3. Если декодирование не удалось, но встроенная миниатюра есть - берём её.
 *
 * SPDX-License-Identifier: MIT
 */
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pdn.h"
#include "pdn-pixbuf.h"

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

int main(int argc, char **argv)
{
    int size = 256, force_full = 0;
    const char *in = NULL, *outpath = NULL;
    uint8_t mask[4096];
    int n_mask = -1;                              /* -1: брать видимость из файла */

    /* под именем pdn2png работает как конвертер: полный размер, слои сводятся заново */
    const char *base = strrchr(argv[0], '/');
    base = base ? base + 1 : argv[0];
    if (!strcmp(base, "pdn2png")) { size = 0; force_full = 1; }

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-s") && i + 1 < argc) size = atoi(argv[++i]);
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
        fprintf(stderr, "Использование: %s [-s РАЗМЕР] [--full] INPUT OUTPUT.png\n", argv[0]);
        return 2;
    }

    GFile *f = g_file_new_for_commandline_arg(in);
    gchar *contents = NULL;
    gsize length = 0;
    GError *gerr = NULL;
    if (!g_file_load_contents(f, NULL, &contents, &length, NULL, &gerr)) {
        fprintf(stderr, "pdn-thumbnailer: не удалось прочитать %s: %s\n", in, gerr->message);
        return 1;
    }
    g_object_unref(f);

    const uint8_t *data = (const uint8_t *)contents;
    if (!pdn_is_pdn(data, length)) {
        fprintf(stderr, "pdn-thumbnailer: %s - не файл Paint.NET\n", in);
        return 1;
    }

    GdkPixbuf *pb = NULL;
    uint8_t *tpng = NULL;
    size_t tlen = 0;
    int have_thumb = pdn_embedded_thumbnail(data, length, &tpng, &tlen) == PDN_OK;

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
            pdn_image_free(&img);
        } else {
            fprintf(stderr, "pdn-thumbnailer: %s\n", msg);
            /* 3. запасной вариант - встроенная миниатюра */
            if (have_thumb) pb = pixbuf_from_png(tpng, tlen);
        }
    }

    free(tpng);
    g_free(contents);
    if (!pb) return 1;

    pb = fit(pb, size);
    if (!pb || !gdk_pixbuf_save(pb, outpath, "png", &gerr, NULL)) {
        fprintf(stderr, "pdn-thumbnailer: не удалось сохранить %s: %s\n", outpath,
                gerr ? gerr->message : "ошибка масштабирования");
        return 1;
    }
    g_object_unref(pb);
    return 0;
}
