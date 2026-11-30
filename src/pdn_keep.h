/* pdn_keep.h - rotating, flipping and editing a multi-layer .pdn without losing layers (see pdn_keep.c).
 * SPDX-License-Identifier: Zlib */
#ifndef PDN_KEEP_H
#define PDN_KEEP_H

#include "pdn.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PDN_KEEP_NOT_LAYERED = 0,   /* the picture is not related to an open multi-layer file: write one layer */
    PDN_KEEP_SAVED,             /* *out_data - document with all layers (rotated if needed) */
    PDN_KEEP_LAYERS_LOST,       /* the picture has the size of an open multi-layer file, but the
                                   edit cannot be stored as a separate layer: layers cannot be kept */
    PDN_KEEP_SAVED_EDITS        /* *out_data - document with all layers, and the edits (drawing etc.)
                                   stored as a separate top layer edit_layer_name */
} PdnKeepResult;

/* Remember a file that was just opened (called by the loader after pdn_decode).
 * rgba is the flattened picture, width x height. Single-layer files are not remembered. */
void pdn_keep_remember(const uint8_t *data, size_t size, const uint8_t *rgba,
                       uint32_t width, uint32_t height, int n_layers);

/* Try to save the picture as a remembered document: rotation/flip - the layers are rotated;
 * any other edit - the layers stay and the changed pixels are written as a top layer edit_layer_name
 * (NULL - "Edits"). Saving again in the same process updates that same layer.
 * *n_layers - number of layers of the original document (for the message to the user).
 * Free *out_data with free(). */
PdnKeepResult pdn_keep_encode(const uint8_t *rgba, uint32_t width, uint32_t height,
                              const PdnEncodeOptions *opts, const char *edit_layer_name,
                              uint8_t **out_data, size_t *out_len, int *n_layers);

/* The same, but against the given original file orig (not the remembered ones): for programs that
 * save .pdn bypassing the loader (Drawing writes PNG) - the loader later rewrites the file with layers. */
PdnKeepResult pdn_keep_encode_against(const uint8_t *orig, size_t orig_len,
                                      const uint8_t *rgba, uint32_t width, uint32_t height,
                                      const PdnEncodeOptions *opts, const char *edit_layer_name,
                                      uint8_t **out_data, size_t *out_len, int *n_layers);

/* Forget everything (for tests). */
void pdn_keep_forget_all(void);

#ifdef __cplusplus
}
#endif
#endif
