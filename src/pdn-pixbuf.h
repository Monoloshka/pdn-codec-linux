/* pdn-pixbuf.h - превращает результат pdn_decode() в GdkPixbuf. SPDX-License-Identifier: Zlib */
#ifndef PDN_PIXBUF_H
#define PDN_PIXBUF_H

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <string.h>
#include "pdn.h"

/* Если полупрозрачных пикселей нет, отдаём RGB без альфа-канала: быстрее и экономнее. */
static inline GdkPixbuf *pdn_image_to_pixbuf(const PdnImage *img)
{
    GdkPixbuf *pb = gdk_pixbuf_new(GDK_COLORSPACE_RGB, img->has_alpha, 8,
                                   (int)img->width, (int)img->height);
    if (!pb) return NULL;
    guchar *dst = gdk_pixbuf_get_pixels(pb);
    int stride = gdk_pixbuf_get_rowstride(pb);
    for (uint32_t y = 0; y < img->height; y++) {
        const uint8_t *s = img->rgba + (size_t)y * img->width * 4;
        guchar *d = dst + (size_t)y * (size_t)stride;
        if (img->has_alpha) {
            memcpy(d, s, (size_t)img->width * 4);
        } else {
            for (uint32_t x = 0; x < img->width; x++, s += 4, d += 3) {
                d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
            }
        }
    }
    return pb;
}

/* GdkPixbuf -> RGBA с прямой альфой (строки подряд). Освободить через g_free(). */
static inline guint8 *pdn_pixbuf_to_rgba(GdkPixbuf *pb)
{
    if (gdk_pixbuf_get_colorspace(pb) != GDK_COLORSPACE_RGB || gdk_pixbuf_get_bits_per_sample(pb) != 8 ||
        gdk_pixbuf_get_n_channels(pb) < 3)
        return NULL;
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    int nch = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
#if GDK_PIXBUF_CHECK_VERSION(2, 32, 0)
    const guchar *src = gdk_pixbuf_read_pixels(pb);
#else
    const guchar *src = gdk_pixbuf_get_pixels(pb);
#endif
    guint8 *out = g_try_malloc((gsize)w * (gsize)h * 4);
    if (!out) return NULL;
    for (int y = 0; y < h; y++) {
        const guchar *s = src + (gsize)y * (gsize)rs;
        guint8 *d = out + (gsize)y * (gsize)w * 4;
        for (int x = 0; x < w; x++, s += nch, d += 4) {
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
            d[3] = nch >= 4 ? s[3] : 255;
        }
    }
    return out;
}

#endif
