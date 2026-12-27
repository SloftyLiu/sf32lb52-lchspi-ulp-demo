#include <rtthread.h>
#include <math.h>
#include "bf0_hal.h"
#include "dancer_carousel_image.h"
#include "gfx_common.h"
#include "page_dancer.h"

#define PI_F                    3.14159265358979323846f
#define ROTATE_3D_DEG_PER_PX    0.5f
#define VIEW_Y_PER_PX           1.0f
#define CAROUSEL_COUNT          6
#define CAROUSEL_ANGLE_STEP     60.0f
#define CAROUSEL_IMAGE_W        DANCER_CAROUSEL_IMAGE_WIDTH
#define CAROUSEL_IMAGE_H        DANCER_CAROUSEL_IMAGE_HEIGHT
#define CAROUSEL_SRC_BYTES      (CAROUSEL_IMAGE_W * CAROUSEL_IMAGE_H * 2)
#define CAROUSEL_RING_Y         285.0f
#define CAROUSEL_ORBIT_RADIUS_Z 160.0f
#define CAROUSEL_FRONT_Z        (-(SCREEN_H * 5 / 4))
#define CAROUSEL_PIVOT_Z        (CAROUSEL_FRONT_Z - CAROUSEL_ORBIT_RADIUS_Z)
#define CAROUSEL_CLIP_HALF_W    110.0f
#define CAROUSEL_CLIP_Y0        100
#define CAROUSEL_CLIP_Y1        (SCREEN_H - 50)

ALIGN(64) static uint8_t carousel_sram[CAROUSEL_SRC_BYTES];
static rt_bool_t image_loaded;
static float dancer_angle;
static float dancer_view_y = 80.0f;
static rt_bool_t single_down;
static rt_uint16_t single_x;
static rt_uint16_t single_y;
static rt_bool_t state_dirty;

static float normalize_angle_deg(float angle)
{
    while (angle > 180.0f) angle -= 360.0f;
    while (angle <= -180.0f) angle += 360.0f;
    return angle;
}

static void page_dancer_reset(void)
{
    if (!image_loaded)
    {
        rt_memcpy(carousel_sram, dancer_carousel_rgb565, CAROUSEL_SRC_BYTES);
        image_loaded = RT_TRUE;
        rt_kprintf("dancer image copied to SRAM, %d bytes\n", CAROUSEL_SRC_BYTES);
    }
    dancer_angle = 0.0f;
    dancer_view_y = 80.0f;
    single_down = RT_FALSE;
    state_dirty = RT_FALSE;
}

static rt_bool_t page_dancer_update(const input_state_t *input, rt_tick_t now)
{
    rt_bool_t dirty;

    (void)now;
    if (input->touch_count == 1)
    {
        int slot = input->touch[0].active ? 0 : 1;
        rt_uint16_t x = input->touch[slot].x;
        rt_uint16_t y = input->touch[slot].y;

        if (single_down)
        {
            float dx = (float)x - (float)single_x;
            float dy = (float)y - (float)single_y;

            dancer_angle = normalize_angle_deg(dancer_angle - dx * ROTATE_3D_DEG_PER_PX);
            dancer_view_y += dy * VIEW_Y_PER_PX;
            if (dancer_view_y < 0.0f) dancer_view_y = 0.0f;
            if (dancer_view_y > (float)SCREEN_H) dancer_view_y = (float)SCREEN_H;
            state_dirty = RT_TRUE;
        }
        single_x = x;
        single_y = y;
        single_down = RT_TRUE;
    }
    else
    {
        single_down = RT_FALSE;
    }

    dirty = state_dirty;
    state_dirty = RT_FALSE;
    return dirty;
}

static void page_dancer_render(drv_epic_render_buf *render_buf)
{
    float angles[CAROUSEL_COUNT];
    int order[CAROUSEL_COUNT];
    int i;
    int j;
    int16_t x_offset = (int16_t)lroundf(SCREEN_W / 2.0f - CAROUSEL_IMAGE_W / 2.0f);
    int16_t y_offset = (int16_t)lroundf(CAROUSEL_RING_Y - CAROUSEL_IMAGE_H / 2.0f);

    for (i = 0; i < CAROUSEL_COUNT; i++)
    {
        angles[i] = normalize_angle_deg(dancer_angle + i * CAROUSEL_ANGLE_STEP);
        order[i] = i;
    }
    for (i = 0; i < CAROUSEL_COUNT; i++)
    {
        for (j = i + 1; j < CAROUSEL_COUNT; j++)
        {
            if (cosf(angles[order[j]] * (PI_F / 180.0f))
                    < cosf(angles[order[i]] * (PI_F / 180.0f)))
            {
                int tmp = order[i];
                order[i] = order[j];
                order[j] = tmp;
            }
        }
    }

    /* Draw back cards first; one full-frame pass avoids per-strip transforms. */
    for (i = 0; i < CAROUSEL_COUNT; i++)
    {
        int idx = order[i];
        float rad = angles[idx] * (PI_F / 180.0f);
        float card_x = SCREEN_W / 2.0f - CAROUSEL_ORBIT_RADIUS_Z * 0.86f * sinf(rad);
        int16_t clip_x0 = (int16_t)lroundf(card_x - CAROUSEL_CLIP_HALF_W);
        int16_t clip_x1 = (int16_t)lroundf(card_x + CAROUSEL_CLIP_HALF_W);
        drv_epic_operation *o = drv_epic_alloc_op(render_buf);
        EPIC_LayerConfigTypeDef *img;

        RT_ASSERT(o != RT_NULL);
        if (clip_x0 < 0) clip_x0 = 0;
        if (clip_x1 > SCREEN_W - 1) clip_x1 = SCREEN_W - 1;
        o->op = DRV_EPIC_DRAW_IMAGE;
        o->clip_area.x0 = clip_x0;
        o->clip_area.y0 = CAROUSEL_CLIP_Y0;
        o->clip_area.x1 = clip_x1;
        o->clip_area.y1 = CAROUSEL_CLIP_Y1;
        HAL_EPIC_LayerConfigInit(&o->mask);
        o->desc.blend.use_dest_as_bg = EPIC_BLEND_MODE_NORMAL;

        img = &o->desc.blend.layer;
        HAL_EPIC_LayerConfigInit(img);
        img->data = carousel_sram;
        img->color_mode = EPIC_COLOR_RGB565;
        img->width = CAROUSEL_IMAGE_W;
        img->height = CAROUSEL_IMAGE_H;
        img->total_width = CAROUSEL_IMAGE_W;
        img->x_offset = x_offset;
        img->y_offset = y_offset;
        img->color_en = false;
        img->alpha = 255;
        img->ax_mode = ALPHA_BLEND_RGBCOLOR;

        /* Type-2 yaw is used because SF32LB52X lacks the matrix path. */
        img->transform_cfg.type = 2;
        img->transform_cfg.scale_x = EPIC_INPUT_SCALE_NONE;
        img->transform_cfg.scale_y = EPIC_INPUT_SCALE_NONE;
        img->transform_cfg.pivot_x = (int16_t)lroundf(SCREEN_W / 2.0f);
        img->transform_cfg.pivot_y = (int16_t)lroundf(CAROUSEL_RING_Y);
        img->transform_cfg.z_offset = CAROUSEL_FRONT_Z;
        img->transform_cfg.pivot_z = CAROUSEL_PIVOT_Z;
        img->transform_cfg.angle_adv = (int16_t)lroundf(angles[idx] * 10.0f);
        img->transform_cfg.vp_x_offset = (int16_t)lroundf(SCREEN_W / 2.0f);
        img->transform_cfg.vp_y_offset = (int16_t)lroundf(dancer_view_y);
        img->transform_cfg.dst_z_offset = CAROUSEL_FRONT_Z;
        drv_epic_commit_op(o);
    }
}

const page_ops_t dancer_page =
{
    .name = "dancer (3D)",
    .reset = page_dancer_reset,
    .update = page_dancer_update,
    .render = page_dancer_render,
    .flags = 0,
    .render_interval_ms = 0,
};
