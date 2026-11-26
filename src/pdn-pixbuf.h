/* pdn-pixbuf.h - превращает результат pdn_decode() в GdkPixbuf. SPDX-License-Identifier: MIT */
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

#endif
