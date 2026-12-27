#include <rtthread.h>
#include <math.h>
#include "bf0_hal.h"
#include "doge_image.h"
#include "gfx_common.h"
#include "page_doge.h"

#define IMAGE_W                 DOGE_IMAGE_WIDTH
#define IMAGE_H                 DOGE_IMAGE_HEIGHT
#define IMAGE_BYTES             (IMAGE_W * IMAGE_H * 2)
#define ZOOM_MIN                0.5f
#define ZOOM_MAX                3.0f
#define PI_F                    3.14159265358979323846f
#define ROTATE_DEG_PER_PX       0.3f
#define ZOOM_PER_PX             0.004f
#define MOD_AXIS_LOCK_PX        3.0f

/* Keep the RGB565 source in SRAM to avoid slow random flash/PSRAM reads. */
ALIGN(64) static uint8_t doge_sram[IMAGE_BYTES];
static rt_bool_t image_loaded;

static float img_center_x = SCREEN_W / 2.0f;
static float img_center_y = SCREEN_H / 2.0f;
static float img_zoom = 1.0f;
static float img_angle;
static rt_bool_t state_dirty;
static struct ft6146_point previous[FT6146_MT_MAX_POINTS];
static rt_bool_t previous_both;
static rt_bool_t gesture_started;
static rt_bool_t single_down;
static rt_uint16_t single_x;
static rt_uint16_t single_y;
static int drag_mode;
static float mod_acc_x;
static float mod_acc_y;

static float clamp_float(float value, float min_value, float max_value)
{
    if (value < min_value) return min_value;
    if (value > max_value) return max_value;
    return value;
}

static void print_state(const char *tag)
{
    rt_kprintf("%s: zoom=%d%% angle=%d(0.1deg) center=(%d,%d)\n",
               tag, (int)(img_zoom * 100.0f), (int)(img_angle * 10.0f),
               (int)img_center_x, (int)img_center_y);
}

static void page_doge_reset(void)
{
    if (!image_loaded)
    {
        rt_memcpy(doge_sram, doge_rgb565, IMAGE_BYTES);
        image_loaded = RT_TRUE;
        rt_kprintf("doge image copied to SRAM, %d bytes\n", IMAGE_BYTES);
    }
    img_center_x = SCREEN_W / 2.0f;
    img_center_y = SCREEN_H / 2.0f;
    img_zoom = 1.0f;
    img_angle = 0.0f;
    state_dirty = RT_FALSE;
    previous_both = RT_FALSE;
    gesture_started = RT_FALSE;
    single_down = RT_FALSE;
    drag_mode = 0;
    mod_acc_x = 0.0f;
    mod_acc_y = 0.0f;
}

static void apply_rotate_delta(float delta_deg)
{
    img_angle += delta_deg;
    while (img_angle > 180.0f) img_angle -= 360.0f;
    while (img_angle <= -180.0f) img_angle += 360.0f;
}

static void apply_zoom_factor(float factor)
{
    img_zoom = clamp_float(img_zoom * factor, ZOOM_MIN, ZOOM_MAX);
}

static void update_two_fingers(const input_state_t *input)
{
    single_down = RT_FALSE;
    drag_mode = 0;
    mod_acc_x = 0.0f;
    mod_acc_y = 0.0f;
    if (!gesture_started)
    {
        gesture_started = RT_TRUE;
        print_state("two fingers down");
    }

    if (previous_both)
    {
        float m0x = (previous[0].x + previous[1].x) * 0.5f;
        float m0y = (previous[0].y + previous[1].y) * 0.5f;
        float m1x = (input->touch[0].x + input->touch[1].x) * 0.5f;
        float m1y = (input->touch[0].y + input->touch[1].y) * 0.5f;
        float dx0 = (float)previous[1].x - (float)previous[0].x;
        float dy0 = (float)previous[1].y - (float)previous[0].y;
        float dx1 = (float)input->touch[1].x - (float)input->touch[0].x;
        float dy1 = (float)input->touch[1].y - (float)input->touch[0].y;
        float d0 = sqrtf(dx0 * dx0 + dy0 * dy0);
        float d1 = sqrtf(dx1 * dx1 + dy1 * dy1);

        if (d0 > 1.0f && d1 > 1.0f)
        {
            float ratio = d1 / d0;
            float new_zoom = img_zoom * ratio;
            float a0 = atan2f(dy0, dx0);
            float a1 = atan2f(dy1, dx1);
            float dtheta = atan2f(sinf(a1 - a0), cosf(a1 - a0));
            float rx = img_center_x - m0x;
            float ry = img_center_y - m0y;
            float cs = cosf(dtheta);
            float sn = sinf(dtheta);

            if (new_zoom < ZOOM_MIN) ratio = ZOOM_MIN / img_zoom;
            else if (new_zoom > ZOOM_MAX) ratio = ZOOM_MAX / img_zoom;
            new_zoom = img_zoom * ratio;

            /* Similarity transform maps the previous finger pair to current. */
            img_center_x = clamp_float(m1x + ratio * (cs * rx - sn * ry),
                                       0.0f, (float)SCREEN_W);
            img_center_y = clamp_float(m1y + ratio * (sn * rx + cs * ry),
                                       0.0f, (float)SCREEN_H);
            img_zoom = new_zoom;
            apply_rotate_delta(dtheta * (180.0f / PI_F));
            state_dirty = RT_TRUE;
        }
    }
    rt_memcpy(previous, input->touch, sizeof(previous));
    previous_both = RT_TRUE;
}

static void update_one_finger(const input_state_t *input)
{
    int slot = input->touch[0].active ? 0 : 1;
    rt_uint16_t x = input->touch[slot].x;
    rt_uint16_t y = input->touch[slot].y;

    if (!single_down)
    {
        single_x = x;
        single_y = y;
        single_down = RT_TRUE;
        drag_mode = 0;
        mod_acc_x = 0.0f;
        mod_acc_y = 0.0f;
    }
    else
    {
        float dx = (float)x - (float)single_x;
        float dy = (float)y - (float)single_y;

        if (input->key2_down)
        {
            if (drag_mode == 0)
            {
                mod_acc_x += dx;
                mod_acc_y += dy;
                if (fabsf(mod_acc_x) + fabsf(mod_acc_y) >= MOD_AXIS_LOCK_PX)
                {
                    drag_mode = fabsf(mod_acc_x) >= fabsf(mod_acc_y) ? 1 : 2;
                    dx = mod_acc_x;
                    dy = mod_acc_y;
                    mod_acc_x = 0.0f;
                    mod_acc_y = 0.0f;
                }
            }
            if (drag_mode == 1)
                apply_rotate_delta(dx * ROTATE_DEG_PER_PX);
            else if (drag_mode == 2)
                apply_zoom_factor(expf(-dy * ZOOM_PER_PX));
        }
        else
        {
            if (drag_mode != 0)
            {
                drag_mode = 0;
                mod_acc_x = 0.0f;
                mod_acc_y = 0.0f;
            }
            else
            {
                img_center_x = clamp_float(img_center_x + dx, 0.0f, (float)SCREEN_W);
                img_center_y = clamp_float(img_center_y + dy, 0.0f, (float)SCREEN_H);
            }
        }
        single_x = x;
        single_y = y;
        state_dirty = RT_TRUE;
    }

    if (gesture_started)
    {
        gesture_started = RT_FALSE;
        print_state("two fingers up");
    }
    previous_both = RT_FALSE;
}

static rt_bool_t page_doge_update(const input_state_t *input, rt_tick_t now)
{
    rt_bool_t dirty;

    (void)now;
    if (input->touch_count == 2)
    {
        update_two_fingers(input);
    }
    else if (input->touch_count == 1)
    {
        update_one_finger(input);
    }
    else
    {
        single_down = RT_FALSE;
        drag_mode = 0;
        mod_acc_x = 0.0f;
        mod_acc_y = 0.0f;
        if (gesture_started)
        {
            gesture_started = RT_FALSE;
            print_state("two fingers up");
        }
        previous_both = RT_FALSE;
    }

    dirty = state_dirty;
    state_dirty = RT_FALSE;
    return dirty;
}

static void page_doge_render(drv_epic_render_buf *render_buf)
{
    drv_epic_operation *o = drv_epic_alloc_op(render_buf);
    EPIC_LayerConfigTypeDef *img;
    uint32_t scale = (uint32_t)lroundf((float)EPIC_INPUT_SCALE_NONE / img_zoom);

    RT_ASSERT(o != RT_NULL);
    o->op = DRV_EPIC_DRAW_IMAGE;
    o->clip_area.x0 = 0;
    o->clip_area.y0 = 0;
    o->clip_area.x1 = SCREEN_W - 1;
    o->clip_area.y1 = SCREEN_H - 1;
    HAL_EPIC_LayerConfigInit(&o->mask);
    o->desc.blend.use_dest_as_bg = EPIC_BLEND_MODE_NORMAL;

    img = &o->desc.blend.layer;
    HAL_EPIC_LayerConfigInit(img);
    img->data = doge_sram;
    img->color_mode = EPIC_COLOR_RGB565;
    img->width = IMAGE_W;
    img->height = IMAGE_H;
    img->total_width = IMAGE_W;
    img->x_offset = (int16_t)lroundf(img_center_x - IMAGE_W / 2.0f);
    img->y_offset = (int16_t)lroundf(img_center_y - IMAGE_H / 2.0f);
    img->color_en = false;
    img->alpha = 255;
    img->ax_mode = ALPHA_BLEND_RGBCOLOR;
    img->transform_cfg.angle = (int16_t)lroundf(img_angle * 10.0f);
    img->transform_cfg.pivot_x = IMAGE_W / 2;
    img->transform_cfg.pivot_y = IMAGE_H / 2;
    img->transform_cfg.scale_x = scale;
    img->transform_cfg.scale_y = scale;
    img->transform_cfg.h_mirror = 0;
    img->transform_cfg.v_mirror = 0;
    drv_epic_commit_op(o);
}

const page_ops_t doge_page =
{
    .name = "doge (2D)",
    .reset = page_doge_reset,
    .update = page_doge_update,
    .render = page_doge_render,
    .flags = 0,
    .render_interval_ms = 0,
};
