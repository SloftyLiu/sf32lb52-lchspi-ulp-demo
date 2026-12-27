#ifndef __GFX_COMMON_H__
#define __GFX_COMMON_H__

#include <rtthread.h>
#include "drv_epic.h"

#define SCREEN_W                390
#define SCREEN_H                450
#define SCREEN_FB_BYTES         (SCREEN_W * SCREEN_H * 3)

void gfx_fill_rect(drv_epic_render_buf *render_buf,
                   int x0, int y0, int x1, int y1,
                   uint8_t r, uint8_t g, uint8_t b);
void gfx_add_image(drv_epic_render_buf *render_buf, const void *data,
                   uint32_t color_mode, int width, int height, int total_width,
                   int x_offset, int y_offset, uint32_t data_size,
                   const EPIC_AreaTypeDef *clip_area);
void gfx_draw_text(drv_epic_render_buf *render_buf, const char *text,
                   int center_x, int y, int scale,
                   uint8_t r, uint8_t g, uint8_t b);
void gfx_uint_to_text(uint32_t value, char *out);

#endif /* __GFX_COMMON_H__ */
