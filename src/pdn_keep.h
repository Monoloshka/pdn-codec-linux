/* pdn_keep.h - поворот, отражение и правка многослойного .pdn без потери слоёв (см. pdn_keep.c).
 * SPDX-License-Identifier: Zlib */
#ifndef PDN_KEEP_H
#define PDN_KEEP_H

#include "pdn.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PDN_KEEP_NOT_LAYERED = 0,   /* картинка не связана с открытым многослойным файлом: писать один слой */
    PDN_KEEP_SAVED,             /* *out_data - документ со всеми слоями (повёрнутыми, если нужно) */
    PDN_KEEP_LAYERS_LOST,       /* картинка того же размера, что открытый многослойный файл, но
                                   правку нельзя записать отдельным слоем: слои сохранить нельзя */
    PDN_KEEP_SAVED_EDITS        /* *out_data - документ со всеми слоями, а правки (рисование и т. п.)
                                   записаны отдельным верхним слоем edit_layer_name */
} PdnKeepResult;

/* Запомнить только что открытый файл (вызывается загрузчиком после pdn_decode).
 * rgba - сведённая картинка width x height. Однослойные файлы не запоминаются. */
void pdn_keep_remember(const uint8_t *data, size_t size, const uint8_t *rgba,
                       uint32_t width, uint32_t height, int n_layers);

/* Попытаться сохранить картинку как запомненный документ: поворот/отражение - слои поворачиваются;
 * другая правка - слои остаются, а изменённые пиксели пишутся верхним слоем edit_layer_name
 * (NULL - "Edits"). Повторное сохранение в том же процессе обновляет этот же слой.
 * *n_layers - число слоёв исходного документа (для сообщения пользователю).
 * *out_data освободить через free(). */
PdnKeepResult pdn_keep_encode(const uint8_t *rgba, uint32_t width, uint32_t height,
                              const PdnEncodeOptions *opts, const char *edit_layer_name,
                              uint8_t **out_data, size_t *out_len, int *n_layers);

/* То же, но против заданного исходного файла orig (а не запомненных): для программ, которые
 * сохраняют .pdn мимо кодека (Drawing пишет PNG) - кодек потом переписывает файл со слоями. */
PdnKeepResult pdn_keep_encode_against(const uint8_t *orig, size_t orig_len,
                                      const uint8_t *rgba, uint32_t width, uint32_t height,
                                      const PdnEncodeOptions *opts, const char *edit_layer_name,
                                      uint8_t **out_data, size_t *out_len, int *n_layers);

/* Забыть всё (для тестов). */
void pdn_keep_forget_all(void);

#ifdef __cplusplus
}
#endif
#endif
