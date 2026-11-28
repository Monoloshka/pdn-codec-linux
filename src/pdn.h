/*
 * pdn.h - декодер файлов Paint.NET (.pdn), зависит только от zlib.
 *
 * Формат (PDN3):
 *   "PDN3", длина XML (24 бита LE), XML-заголовок (размер, миниатюра PNG в base64),
 *   байты 00 01, затем граф объектов .NET BinaryFormatter (MS-NRBF).
 *   Пиксели слоёв в графе не лежат: у каждого MemoryBlock стоит флаг "deferred",
 *   а сами данные (BGRA, куски с gzip или без сжатия) идут сразу после MessageEnd.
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
    PDN_ERR_NOT_PDN,      /* это не файл Paint.NET */
    PDN_ERR_TRUNCATED,    /* файл обрезан */
    PDN_ERR_CORRUPT,      /* данные повреждены */
    PDN_ERR_UNSUPPORTED,  /* незнакомая структура */
    PDN_ERR_TOO_BIG,      /* превышены лимиты размера */
    PDN_ERR_MEMORY        /* не хватило памяти */
} PdnStatus;

typedef struct {
    uint32_t width, height;
    int      n_layers;      /* всего слоёв в файле */
    int      has_alpha;     /* есть ли полупрозрачные пиксели */
    uint8_t *rgba;          /* width*height*4, RGBA, прямой (не premultiplied) альфа-канал */
    double   dpi_x, dpi_y;  /* разрешение в точках на дюйм, 0 - не указано в файле */
} PdnImage;

/* Параметры записи. Инициализировать через PDN_ENCODE_OPTIONS_INIT, затем менять поля. */
typedef struct {
    double dpi_x, dpi_y;    /* разрешение; 0 - 96 dpi, как у нового документа Paint.NET */
    int    compression;     /* 0..9 как у zlib/PNG (0 - без сжатия); -1 - по умолчанию (6) */
} PdnEncodeOptions;

#define PDN_ENCODE_OPTIONS_INIT { 0.0, 0.0, -1 }

/* Быстрая проверка сигнатуры "PDN3". */
int pdn_is_pdn(const uint8_t *data, size_t size);

/* Полное декодирование: все видимые слои сводятся в одно изображение
 * с учётом непрозрачности и режима наложения каждого слоя. */
PdnStatus pdn_decode(const uint8_t *data, size_t size, PdnImage *out,
                     char *err, size_t errlen);

/* То же, но с явным выбором слоёв (для тестов и утилит): layer_mask[i] != 0 - слой i
 * показывается независимо от флага видимости в файле; слои за пределами n_mask скрыты.
 * Если layer_mask == NULL, поведение как у pdn_decode(). */
PdnStatus pdn_decode_ex(const uint8_t *data, size_t size, PdnImage *out,
                        char *err, size_t errlen,
                        const uint8_t *layer_mask, int n_mask);

void pdn_image_free(PdnImage *img);

/* Запись: однослойный документ из RGBA (прямой альфа-канал, строки подряд, width*4 байт).
 * opts может быть NULL. В *out_data возвращается буфер из malloc: освободить через free().
 * Слои исходного документа тут не сохраняются: gdk-pixbuf и Qt передают одну плоскую картинку. */
PdnStatus pdn_encode(const uint8_t *rgba, uint32_t width, uint32_t height,
                     const PdnEncodeOptions *opts,
                     uint8_t **out_data, size_t *out_len, char *err, size_t errlen);

/* ---------- документ со слоями (для поворота и отражения без потери слоёв) ---------- */

typedef struct {
    char    *name;          /* имя слоя (UTF-8) или NULL */
    int      visible;       /* 0/1 */
    int      opacity;       /* 0..255 */
    int      blend_mode;    /* 0..13: Normal, Multiply, Additive, ColorBurn, ColorDodge, Reflect, Glow,
                               Overlay, Difference, Negation, Lighten, Darken, Screen, Xor */
    uint8_t *bgra;          /* width*height*4, BGRA с прямой альфой, как в файле */
} PdnLayer;

typedef struct {
    uint32_t  width, height;
    double    dpi_x, dpi_y; /* 0 - не указано */
    int       n_layers;
    PdnLayer *layers;       /* снизу вверх */
} PdnDocument;

/* Повороты и отражения - те же, что делают просмотрщики (без пересчёта пикселей). */
typedef enum {
    PDN_TRANSFORM_NONE = 0,
    PDN_TRANSFORM_ROT90,       /* по часовой стрелке */
    PDN_TRANSFORM_ROT180,
    PDN_TRANSFORM_ROT270,      /* против часовой стрелки */
    PDN_TRANSFORM_FLIP_H,      /* зеркально слева направо */
    PDN_TRANSFORM_FLIP_V,      /* зеркально сверху вниз */
    PDN_TRANSFORM_TRANSPOSE,   /* отражение по главной диагонали */
    PDN_TRANSFORM_TRANSVERSE,  /* отражение по побочной диагонали */
    PDN_TRANSFORM_COUNT
} PdnTransform;

/* Прочитать все слои со свойствами. Освободить через pdn_document_free(). */
PdnStatus pdn_decode_document(const uint8_t *data, size_t size, PdnDocument *doc,
                              char *err, size_t errlen);
void pdn_document_free(PdnDocument *doc);

/* Повернуть или отразить все слои на месте (ширина и высота, разрешение меняются местами при
 * повороте на 90/270). */
PdnStatus pdn_document_transform(PdnDocument *doc, PdnTransform t);

/* Свести слои документа в RGBA (как pdn_decode). *rgba освободить через free(). */
PdnStatus pdn_document_flatten(const PdnDocument *doc, uint8_t **rgba, int *has_alpha);

/* Записать многослойный документ (слои, имена, видимость, непрозрачность, режимы наложения).
 * Разрешение берётся из opts, если задано, иначе из документа. */
PdnStatus pdn_encode_document(const PdnDocument *doc, const PdnEncodeOptions *opts,
                              uint8_t **out_data, size_t *out_len, char *err, size_t errlen);

/* Пиксель (x, y) результата преобразования t берётся из точки (*sx, *sy) исходника w x h. */
void pdn_transform_source(PdnTransform t, uint32_t w, uint32_t h, uint32_t x, uint32_t y,
                          uint32_t *sx, uint32_t *sy);

/* Только из XML-заголовка (быстро, без разбора слоёв). */
PdnStatus pdn_header_info(const uint8_t *data, size_t size,
                          uint32_t *width, uint32_t *height, int *layers);

/* Встроенная миниатюра (PNG, обычно до 256 px). *png нужно освободить через free(). */
PdnStatus pdn_embedded_thumbnail(const uint8_t *data, size_t size,
                                 uint8_t **png, size_t *png_len);

const char *pdn_status_string(PdnStatus s);

#ifdef __cplusplus
}
#endif
#endif
