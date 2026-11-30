/*
 * pdn.h - decoder for Paint.NET files (.pdn), depends only on zlib.
 *
 * Format (PDN3):
 *   "PDN3", XML length (24 bits LE), XML header (size, PNG thumbnail in base64),
 *   bytes 00 01, then a .NET BinaryFormatter object graph (MS-NRBF).
 *   Layer pixels are not in the graph: every MemoryBlock has the "deferred" flag,
 *   and the data itself (BGRA, chunks gzip-compressed or uncompressed) follows right after MessageEnd.
 *
 * SPDX-License-Identifier: Zlib
 */
#ifndef PDN_H
#define PDN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PDN_OK = 0,
    PDN_ERR_NOT_PDN,      /* not a Paint.NET file */
    PDN_ERR_TRUNCATED,    /* the file is truncated */
    PDN_ERR_CORRUPT,      /* the data is damaged */
    PDN_ERR_UNSUPPORTED,  /* unknown structure */
    PDN_ERR_TOO_BIG,      /* size limits exceeded */
    PDN_ERR_MEMORY        /* out of memory */
} PdnStatus;

typedef struct {
    uint32_t width, height;
    int      n_layers;      /* total layers in the file */
    int      has_alpha;     /* whether there are translucent pixels */
    uint8_t *rgba;          /* width*height*4, RGBA, straight (not premultiplied) alpha */
    double   dpi_x, dpi_y;  /* resolution in dots per inch, 0 - not specified in the file */
} PdnImage;

/* Write options. Initialise with PDN_ENCODE_OPTIONS_INIT, then change the fields. */
typedef struct {
    double dpi_x, dpi_y;    /* resolution; 0 - 96 dpi, like a new Paint.NET document */
    int    compression;     /* 0..9 like zlib/PNG (0 - no compression); -1 - default (6) */
} PdnEncodeOptions;

#define PDN_ENCODE_OPTIONS_INIT { 0.0, 0.0, -1 }

/* Quick check of the "PDN3" signature. */
int pdn_is_pdn(const uint8_t *data, size_t size);

/* Full decoding: all visible layers are flattened into one image
 * taking each layer's opacity and blend mode into account. */
PdnStatus pdn_decode(const uint8_t *data, size_t size, PdnImage *out,
                     char *err, size_t errlen);

/* The same, but with an explicit choice of layers (for tests and tools): layer_mask[i] != 0 - layer i
 * is shown regardless of the visibility flag in the file; layers beyond n_mask are hidden.
 * If layer_mask == NULL, behaves like pdn_decode(). */
PdnStatus pdn_decode_ex(const uint8_t *data, size_t size, PdnImage *out,
                        char *err, size_t errlen,
                        const uint8_t *layer_mask, int n_mask);

void pdn_image_free(PdnImage *img);

/* Writing: a single-layer document from RGBA (straight alpha, rows packed, width*4 bytes).
 * opts may be NULL. *out_data receives a malloc'ed buffer: free it with free().
 * The original document's layers are not kept here: gdk-pixbuf passes one flat picture. */
PdnStatus pdn_encode(const uint8_t *rgba, uint32_t width, uint32_t height,
                     const PdnEncodeOptions *opts,
                     uint8_t **out_data, size_t *out_len, char *err, size_t errlen);

/* ---------- document with layers (for rotating and flipping without losing layers) ---------- */

typedef struct {
    char    *name;          /* layer name (UTF-8) or NULL */
    int      visible;       /* 0/1 */
    int      opacity;       /* 0..255 */
    int      blend_mode;    /* 0..13: Normal, Multiply, Additive, ColorBurn, ColorDodge, Reflect, Glow,
                               Overlay, Difference, Negation, Lighten, Darken, Screen, Xor */
    uint8_t *bgra;          /* width*height*4, BGRA with straight alpha, as in the file */
} PdnLayer;

typedef struct {
    uint32_t  width, height;
    double    dpi_x, dpi_y; /* 0 - not specified */
    int       n_layers;
    PdnLayer *layers;       /* bottom to top */
} PdnDocument;

/* Rotations and flips - the same ones viewers do (no pixel resampling). */
typedef enum {
    PDN_TRANSFORM_NONE = 0,
    PDN_TRANSFORM_ROT90,       /* clockwise */
    PDN_TRANSFORM_ROT180,
    PDN_TRANSFORM_ROT270,      /* counterclockwise */
    PDN_TRANSFORM_FLIP_H,      /* mirror left to right */
    PDN_TRANSFORM_FLIP_V,      /* mirror top to bottom */
    PDN_TRANSFORM_TRANSPOSE,   /* mirror along the main diagonal */
    PDN_TRANSFORM_TRANSVERSE,  /* mirror along the anti-diagonal */
    PDN_TRANSFORM_COUNT
} PdnTransform;

/* Read all layers with their properties. Free with pdn_document_free(). */
PdnStatus pdn_decode_document(const uint8_t *data, size_t size, PdnDocument *doc,
                              char *err, size_t errlen);
void pdn_document_free(PdnDocument *doc);

/* Rotate or flip all layers in place (width and height, and the resolution, are swapped on a
 * 90/270-degree rotation). */
PdnStatus pdn_document_transform(PdnDocument *doc, PdnTransform t);

/* Flatten the document's layers into RGBA (like pdn_decode). Free *rgba with free(). */
PdnStatus pdn_document_flatten(const PdnDocument *doc, uint8_t **rgba, int *has_alpha);

/* Write a multi-layer document (layers, names, visibility, opacity, blend modes).
 * The resolution is taken from opts if set, otherwise from the document. */
PdnStatus pdn_encode_document(const PdnDocument *doc, const PdnEncodeOptions *opts,
                              uint8_t **out_data, size_t *out_len, char *err, size_t errlen);

/* Pixel (x, y) of the result of transform t comes from point (*sx, *sy) of the w x h source. */
void pdn_transform_source(PdnTransform t, uint32_t w, uint32_t h, uint32_t x, uint32_t y,
                          uint32_t *sx, uint32_t *sy);

/* From the XML header only (fast, without parsing the layers). */
PdnStatus pdn_header_info(const uint8_t *data, size_t size,
                          uint32_t *width, uint32_t *height, int *layers);

/* Embedded thumbnail (PNG, usually up to 256 px). Free *png with free(). */
PdnStatus pdn_embedded_thumbnail(const uint8_t *data, size_t size,
                                 uint8_t **png, size_t *png_len);

const char *pdn_status_string(PdnStatus s);

#ifdef __cplusplus
}
#endif
#endif
