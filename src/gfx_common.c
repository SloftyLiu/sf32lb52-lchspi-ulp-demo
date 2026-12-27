#include <rtthread.h>
#include "bf0_hal.h"
#include "gfx_common.h"

static const uint8_t font5x7[][7] =
{
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0 */
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1 */
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, /* 2 */
    {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, /* 3 */
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4 */
    {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 5 */
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, /* 6 */
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7 */
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8 */
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 9 */
    {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, /* A */
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* B */
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, /* C */
    {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, /* D */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, /* E */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* F */
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, /* G */
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* H */
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, /* I */
    {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}, /* J */
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, /* K */
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* L */
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, /* M */
    {0x11,0x19,0x15,0x13,0x11,0x11,0x11}, /* N */
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, /* O */
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* P */
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, /* Q */
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* R */
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, /* S */
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* T */
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, /* U */
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* V */
    {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, /* W */
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* X */
    {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, /* Y */
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* Z */
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, /* - */
    {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}, /* # */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* space */
};

void gfx_fill_rect(drv_epic_render_buf *render_buf,
                   int x0, int y0, int x1, int y1,
                   uint8_t r, uint8_t g, uint8_t b)
{
    drv_epic_operation *o;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= SCREEN_W) x1 = SCREEN_W - 1;
    if (y1 >= SCREEN_H) y1 = SCREEN_H - 1;
    if (x1 < x0 || y1 < y0) return;

    o = drv_epic_alloc_op(render_buf);
    RT_ASSERT(o != RT_NULL);
    o->op = DRV_EPIC_DRAW_FILL;
    o->clip_area.x0 = x0;
    o->clip_area.y0 = y0;
    o->clip_area.x1 = x1;
    o->clip_area.y1 = y1;
    HAL_EPIC_LayerConfigInit(&o->mask);
    o->desc.fill.r = r;
    o->desc.fill.g = g;
    o->desc.fill.b = b;
    o->desc.fill.opa = 255;
    drv_epic_commit_op(o);
}

void gfx_add_image(drv_epic_render_buf *render_buf, const void *data,
                   uint32_t color_mode, int width, int height, int total_width,
                   int x_offset, int y_offset, uint32_t data_size,
                   const EPIC_AreaTypeDef *clip_area)
{
    drv_epic_operation *o = drv_epic_alloc_op(render_buf);
    EPIC_LayerConfigTypeDef *img;

    RT_ASSERT(o != RT_NULL);
    o->op = DRV_EPIC_DRAW_IMAGE;
    if (clip_area)
    {
        o->clip_area = *clip_area;
    }
    else
    {
        o->clip_area.x0 = x_offset;
        o->clip_area.y0 = y_offset;
        o->clip_area.x1 = x_offset + width - 1;
        o->clip_area.y1 = y_offset + height - 1;
    }
    HAL_EPIC_LayerConfigInit(&o->mask);
    o->desc.blend.use_dest_as_bg = EPIC_BLEND_MODE_NORMAL;

    img = &o->desc.blend.layer;
    HAL_EPIC_LayerConfigInit(img);
    img->data = (uint8_t *)data;
    img->color_mode = color_mode;
    img->width = width;
    img->height = height;
    img->total_width = total_width;
    img->x_offset = x_offset;
    img->y_offset = y_offset;
    img->data_size = data_size;
    img->color_en = false;
    img->alpha = 255;
    img->ax_mode = ALPHA_BLEND_RGBCOLOR;
    img->transform_cfg.scale_x = EPIC_INPUT_SCALE_NONE;
    img->transform_cfg.scale_y = EPIC_INPUT_SCALE_NONE;
    drv_epic_commit_op(o);
}

static const uint8_t *glyph_for(char c)
{
    if (c >= '0' && c <= '9') return font5x7[c - '0'];
    if (c >= 'A' && c <= 'Z') return font5x7[10 + c - 'A'];
    if (c == '-') return font5x7[36];
    if (c == '#') return font5x7[37];
    return font5x7[38];
}

void gfx_draw_text(drv_epic_render_buf *render_buf, const char *text,
                   int center_x, int y, int scale,
                   uint8_t r, uint8_t g, uint8_t b)
{
    int count = 0;
    int x;
    int index;

    while (text[count]) count++;
    x = center_x - (count * 6 - 1) * scale / 2;
    for (index = 0; index < count; index++)
    {
        const uint8_t *glyph = glyph_for(text[index]);
        int row;

        for (row = 0; row < 7; row++)
        {
            int col = 0;

            while (col < 5)
            {
                int end;

                if (!(glyph[row] & (1u << (4 - col))))
                {
                    col++;
                    continue;
                }
                end = col + 1;
                while (end < 5 && (glyph[row] & (1u << (4 - end)))) end++;
                gfx_fill_rect(render_buf,
                              x + col * scale, y + row * scale,
                              x + end * scale - 1, y + (row + 1) * scale - 1,
                              r, g, b);
                col = end;
            }
        }
        x += 6 * scale;
    }
}

void gfx_uint_to_text(uint32_t value, char *out)
{
    char reverse[10];
    int count = 0;
    int i;

    do
    {
        reverse[count++] = (char)('0' + value % 10u);
        value /= 10u;
    }
    while (value && count < (int)sizeof(reverse));
    for (i = 0; i < count; i++) out[i] = reverse[count - 1 - i];
    out[count] = '\0';
}
