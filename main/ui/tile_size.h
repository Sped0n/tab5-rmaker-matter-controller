#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TILE_SIZE_SMALL,
    TILE_SIZE_MEDIUM,
    TILE_SIZE_LARGE,
} tile_size_t;

typedef struct {
    int32_t tile_w;
    int32_t tile_h;
    int32_t cols;
    int32_t rows;
    int32_t col_gap;
    int32_t row_gap;
    int32_t tiles_per_page;
    const lv_font_t *icon_font;
    const lv_font_t *name_font;
} tile_geom_t;

void tile_size_init(void);
tile_size_t tile_size_get(void);
void tile_size_geom(tile_size_t v, tile_geom_t *out);

#ifdef __cplusplus
}
#endif
