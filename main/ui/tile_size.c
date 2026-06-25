#include "tile_size.h"
#include "icons.h"

void tile_size_init(void)
{
}

tile_size_t tile_size_get(void)
{
    return TILE_SIZE_LARGE;
}

void tile_size_geom(tile_size_t v, tile_geom_t *out)
{
    if (!out) {
        return;
    }

    switch (v) {
    case TILE_SIZE_SMALL:
        out->tile_w = 192;
        out->tile_h = 128;
        out->cols = 6;
        out->rows = 3;
        out->col_gap = 12;
        out->row_gap = 12;
        out->icon_font = UI_ICON_FONT_M;
        out->name_font = &lv_font_montserrat_20;
        break;
    case TILE_SIZE_LARGE:
        out->tile_w = 384;
        out->tile_h = 220;
        out->cols = 3;
        out->rows = 2;
        out->col_gap = 16;
        out->row_gap = 16;
        out->icon_font = UI_ICON_FONT_L;
        out->name_font = &lv_font_montserrat_32;
        break;
    case TILE_SIZE_MEDIUM:
    default:
        out->tile_w = 280;
        out->tile_h = 180;
        out->cols = 4;
        out->rows = 2;
        out->col_gap = 16;
        out->row_gap = 16;
        out->icon_font = UI_ICON_FONT_L;
        out->name_font = &lv_font_montserrat_24;
        break;
    }
    out->tiles_per_page = out->cols * out->rows;
}
