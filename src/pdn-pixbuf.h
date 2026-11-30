/* pdn-pixbuf.h - turns the result of pdn_decode() into a GdkPixbuf. SPDX-License-Identifier: Zlib */
#ifndef PDN_PIXBUF_H
#define PDN_PIXBUF_H

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <string.h>
#include "pdn.h"

/* If there are no translucent pixels, return RGB without an alpha channel: faster and smaller. */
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

/* GdkPixbuf -> RGBA with straight alpha (rows packed). Free with g_free(). */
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

/* A .pdn file that holds another common format (renamed PNG/JPEG, a file Drawing saved as PNG).
 * Only these formats are accepted, recognised by their signature, and the data goes to that one
 * loader: content-sniffing would hand files from the internet to every installed gdk-pixbuf
 * loader, including rarely used ones (ANI, ICNS, TGA, XPM ...), just because they are named .pdn.
 * Returns the gdk-pixbuf loader name, or NULL. */
static inline const char *pdn_foreign_format(const guint8 *d, gsize n)
{
    if (n >= 8 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) return "png";
    if (n >= 3 && d[0] == 0xff && d[1] == 0xd8 && d[2] == 0xff) return "jpeg";
    if (n >= 6 && (!memcmp(d, "GIF87a", 6) || !memcmp(d, "GIF89a", 6))) return "gif";
    if (n >= 14 && d[0] == 'B' && d[1] == 'M') return "bmp";
    if (n >= 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) return "webp";
    return NULL;
}

/* Decode such a file with the loader of its own format. NULL if it is not one of those formats. */
static inline GdkPixbuf *pdn_load_foreign(const guint8 *d, gsize n)
{
    const char *type = pdn_foreign_format(d, n);
    GdkPixbufLoader *l = type ? gdk_pixbuf_loader_new_with_type(type, NULL) : NULL;
    if (!l) return NULL;                       /* not allowed, or that loader is not installed */
    GdkPixbuf *pb = NULL;
    if (gdk_pixbuf_loader_write(l, d, n, NULL) && gdk_pixbuf_loader_close(l, NULL)) {
        GdkPixbuf *p = gdk_pixbuf_loader_get_pixbuf(l);
        if (p) pb = g_object_ref(p);
    } else {
        gdk_pixbuf_loader_close(l, NULL);
    }
    g_object_unref(l);
    return pb;
}

#endif
