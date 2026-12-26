/*
 * SPDX-FileCopyrightText: 2019-2022 SiFli Technologies(Nanjing) Co., Ltd
 * SPDX-License-Identifier: Apache-2.0
 *
 * Picture move / zoom / rotate with the EPIC GPU (render list mode), for
 * sf32lb52-lchspi-ulp (390x450 CO5300 LCD, single-touch FT6146 panel).
 */
#include <rtthread.h>
#include <rtdevice.h>
#include <math.h>
#include "board.h"
#include "bf0_hal.h"
#include "drv_epic.h"
#include "drv_lcd.h"
#include "mem_section.h"
#include "ft6146_mt.h"
#include "doge_image.h"
#include "cpu_usage_profiler.h"

#define SCREEN_W                LCD_HOR_RES_MAX
#define SCREEN_H                LCD_VER_RES_MAX

#define IMAGE_W                 DOGE_IMAGE_WIDTH
#define IMAGE_H                 DOGE_IMAGE_HEIGHT

#define ZOOM_MIN                0.5f
#define ZOOM_MAX                3.0f
#define TOUCH_POLL_MS           10
#define RENDER_MIN_INTERVAL_MS  20
#define PI_F                    3.14159265358979323846f
#define ROTATE_DEG_PER_PX       0.3f
#define ZOOM_PER_PX             0.004f
#define PERF_PRINT_PERIOD_MS    1000

/*
 * EPIC render list mode works on tiles; the driver renders one strip of the
 * screen at a time into the two ping-pong buffers below and flushes each
 * strip to the LCD from its partial-done callback.
 */
#define RENDER_BUF_WIDTH        LCD_HOR_RES_MAX
#define RENDER_BUF_HEIGHT       (LCD_VER_RES_MAX / 8)
#define RENDER_BUF_CF           RTGRAPHIC_PIXEL_FORMAT_RGB888
#define RENDER_BUF_PIXEL_BYTES  3
#define RENDER_BUF_BYTES        (RENDER_BUF_WIDTH * RENDER_BUF_HEIGHT * RENDER_BUF_PIXEL_BYTES)

ALIGN(64) static uint8_t render_buffer[RENDER_BUF_BYTES * 2];

/* Keep the whole RGB565 source image in internal SRAM: rotating it from
   flash/PSRAM causes random external-memory reads, which is much slower. */
#define IMAGE_BYTES             (IMAGE_W * IMAGE_H * 2)
ALIGN(64) static uint8_t doge_sram[IMAGE_BYTES];

extern rt_device_t open_lcd(uint8_t *pixel_align, uint16_t framebuffer_color_format);
extern void lcd_flush(rt_device_t dev, const EPIC_LayerConfigTypeDef *dst, uint32_t last);
extern void wait_lcd_flush_done(void);

static rt_device_t lcd_dev = RT_NULL;
static uint8_t lcd_pixel_align = 1;
static struct rt_semaphore render_done_sema;

static const EPIC_AreaTypeDef screen_area =
{
    .x0 = 0,
    .y0 = 0,
    .x1 = SCREEN_W - 1,
    .y1 = SCREEN_H - 1,
};

/* Current picture transform. */
static float img_center_x = SCREEN_W / 2.0f;
static float img_center_y = SCREEN_H / 2.0f;
static float img_zoom = 1.0f;
static float img_angle = 0.0f; /* degrees, clockwise positive */

/* State of the last frame actually rendered (used to throttle redraws). */
static float rendered_center_x;
static float rendered_center_y;
static float rendered_zoom;
static float rendered_angle;
static rt_tick_t last_render_ms;

static void partial_done_cb(drv_epic_render_list_t rl, EPIC_LayerConfigTypeDef *p_dst,
                            void *usr_data, uint32_t last)
{
    (void)rl;
    lcd_flush((rt_device_t)usr_data, p_dst, last);
    if (last)
    {
        rt_sem_release(&render_done_sema);
    }
}

static void render_image(void)
{
    drv_epic_render_buf render_buf;
    drv_epic_render_list_t rl;
    EPIC_AreaTypeDef ow_area;
    drv_epic_operation *o;
    EPIC_LayerConfigTypeDef *img;
    EPIC_MsgTypeDef msg;
    uint32_t scale = (uint32_t)lroundf((float)EPIC_INPUT_SCALE_NONE / img_zoom);
    rt_err_t err;

    /* Virtual full-screen output descriptor: render_list_mode picks the real
       tile buffers that were registered with drv_epic_setup_render_buffer(). */
    render_buf.cf = EPIC_COLOR_RGB888;
    render_buf.data = (uint8_t *)0xCCCCCCCC;
    render_buf.area = screen_area;

    rl = drv_epic_alloc_render_list(&render_buf, &ow_area);
    RT_ASSERT(rl != NULL);
    (void)ow_area;

    /* 1) Clear the whole screen to black. */
    o = drv_epic_alloc_op(&render_buf);
    RT_ASSERT(o != NULL);
    o->op = DRV_EPIC_DRAW_FILL;
    o->clip_area = screen_area;
    HAL_EPIC_LayerConfigInit(&o->mask);
    o->desc.fill.r = 0;
    o->desc.fill.g = 0;
    o->desc.fill.b = 0;
    o->desc.fill.opa = 255;
    drv_epic_commit_op(o);

    /* 2) Draw the RGB565 picture on top, transformed by EPIC. */
    o = drv_epic_alloc_op(&render_buf);
    RT_ASSERT(o != NULL);
    o->op = DRV_EPIC_DRAW_IMAGE;
    o->clip_area = screen_area;
    HAL_EPIC_LayerConfigInit(&o->mask);
    o->desc.blend.use_dest_as_bg = EPIC_BLEND_MODE_NORMAL;

    img = &o->desc.blend.layer;
    HAL_EPIC_LayerConfigInit(img);
    img->data = (uint8_t *)doge_sram;
    img->color_mode = EPIC_COLOR_RGB565;
    img->width = IMAGE_W;
    img->height = IMAGE_H;
    img->total_width = IMAGE_W;
    img->x_offset = (int16_t)lroundf(img_center_x - IMAGE_W / 2.0f);
    img->y_offset = (int16_t)lroundf(img_center_y - IMAGE_H / 2.0f);
    img->color_en = false;
    img->alpha = 255;
    img->ax_mode = ALPHA_BLEND_RGBCOLOR;

    /* EPIC angle unit is 0.1 degree. scale < 1024 enlarges, > 1024 shrinks. */
    img->transform_cfg.angle = (int16_t)lroundf(img_angle * 10.0f);
    img->transform_cfg.pivot_x = IMAGE_W / 2;
    img->transform_cfg.pivot_y = IMAGE_H / 2;
    img->transform_cfg.scale_x = scale;
    img->transform_cfg.scale_y = scale;
    img->transform_cfg.h_mirror = 0;
    img->transform_cfg.v_mirror = 0;
    drv_epic_commit_op(o);

    /* 3) Submit the list; EPIC renders tiles and calls partial_done_cb()
       for every finished strip, which flushes that strip to the LCD. */
    rt_memset(&msg, 0, sizeof(msg));
    msg.id = EPIC_MSG_RENDER_DRAW;
    msg.render_list = rl;
    msg.content.rd.area = screen_area;
    msg.content.rd.usr_data = lcd_dev;
    msg.content.rd.pixel_align = lcd_pixel_align;
    msg.content.rd.partial_done_cb = partial_done_cb;
    drv_epic_render_msg_commit(&msg);

    err = rt_sem_take(&render_done_sema, rt_tick_from_millisecond(10000));
    RT_ASSERT(RT_EOK == err);
    wait_lcd_flush_done();
}

static float angle_delta_deg(float a, float b)
{
    float d = a - b;

    while (d > 180.0f)
    {
        d -= 360.0f;
    }
    while (d < -180.0f)
    {
        d += 360.0f;
    }

    return fabsf(d);
}

static void print_state(const char *tag)
{
    rt_kprintf("%s: zoom=%d%% angle=%d(0.1deg) center=(%d,%d)\n",
               tag,
               (int)(img_zoom * 100.0f),
               (int)(img_angle * 10.0f),
               (int)img_center_x,
               (int)img_center_y);
}

static void apply_zoom_factor(float factor)
{
    float zoom = img_zoom * factor;

    if (zoom < ZOOM_MIN)
    {
        zoom = ZOOM_MIN;
    }
    else if (zoom > ZOOM_MAX)
    {
        zoom = ZOOM_MAX;
    }
    img_zoom = zoom;
}

static void apply_rotate_delta(float delta_deg)
{
    img_angle += delta_deg;
    while (img_angle > 180.0f)
    {
        img_angle -= 360.0f;
    }
    while (img_angle <= -180.0f)
    {
        img_angle += 360.0f;
    }
}

#ifndef BSP_KEY2_PIN
#define BSP_KEY2_PIN            43
#endif
#ifndef BSP_KEY2_ACTIVE_HIGH
#define BSP_KEY2_ACTIVE_HIGH    1
#endif

#define MOD_AXIS_LOCK_PX        3.0f

#define KEY_DEBOUNCE_POLLS      3

struct key_state
{
    rt_base_t pin;
    int active_high;
    int raw;
    int stable;
    int debounce;
};

static int key_raw_pressed(const struct key_state *key)
{
    int level = rt_pin_read(key->pin);
    int pressed = key->active_high ? (level == PIN_HIGH) : (level == PIN_LOW);

    return pressed;
}

static void key_init(struct key_state *key, rt_base_t pin, int active_high)
{
    rt_memset(key, 0, sizeof(*key));
    key->pin = pin;
    key->active_high = active_high;
    key->raw = key_raw_pressed(key);
    key->stable = key->raw;
    key->debounce = KEY_DEBOUNCE_POLLS;
}

static void key_update(struct key_state *key)
{
    int raw = key_raw_pressed(key);

    if (raw != key->raw)
    {
        key->raw = raw;
        key->debounce = 0;
    }
    else if (key->debounce < KEY_DEBOUNCE_POLLS)
    {
        key->debounce++;
    }

    if (key->debounce >= KEY_DEBOUNCE_POLLS)
    {
        key->stable = raw;
    }
}

static void gesture_loop(void)
{
    struct ft6146_point cur[FT6146_MT_MAX_POINTS];
    struct ft6146_point prev[FT6146_MT_MAX_POINTS];
    rt_bool_t prev_both = RT_FALSE;
    rt_bool_t gesture_started = RT_FALSE;
    rt_bool_t dirty = RT_FALSE;
    rt_bool_t touch_active = RT_FALSE;
    rt_bool_t single_down = RT_FALSE;
    rt_uint16_t single_x = 0;
    rt_uint16_t single_y = 0;
    int drag_mode = 0;
    float mod_acc_x = 0.0f;
    float mod_acc_y = 0.0f;
    uint32_t perf_frames = 0;
    rt_tick_t perf_last_ms;
    struct key_state key2;

    key_init(&key2, BSP_KEY2_PIN, BSP_KEY2_ACTIVE_HIGH);
    last_render_ms = rt_tick_get_millisecond();
    perf_last_ms = last_render_ms;

    while (1)
    {
        int count = 0;

        /* Read the touch chip only while it is being touched. Continuous
           idle polling occasionally hits an FT6146 I2C NACK and makes the
           I2C driver log a bus reset. */
        if (ft6146_mt_irq_take()
                || rt_pin_read(TOUCH_IRQ_PIN) == PIN_LOW)
        {
            touch_active = RT_TRUE;
        }

        if (touch_active)
        {
            count = ft6146_mt_read(cur);
            if (count == 0)
            {
                touch_active = RT_FALSE;
            }
            else if (count < 0)
            {
                /* The SDK I2C driver already resets the bus; retry. */
                count = 0;
            }
        }

        key_update(&key2);

        if (count == 2)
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

            if (prev_both)
            {
                /* Finger pair geometry before/after this poll. */
                float m0x = (prev[0].x + prev[1].x) * 0.5f;
                float m0y = (prev[0].y + prev[1].y) * 0.5f;
                float m1x = (cur[0].x + cur[1].x) * 0.5f;
                float m1y = (cur[0].y + cur[1].y) * 0.5f;
                float dx0 = (float)prev[1].x - (float)prev[0].x;
                float dy0 = (float)prev[1].y - (float)prev[0].y;
                float dx1 = (float)cur[1].x - (float)cur[0].x;
                float dy1 = (float)cur[1].y - (float)cur[0].y;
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
                    float nx;
                    float ny;

                    /* Clamp zoom before applying the similarity transform. */
                    if (new_zoom < ZOOM_MIN)
                    {
                        ratio = ZOOM_MIN / img_zoom;
                    }
                    else if (new_zoom > ZOOM_MAX)
                    {
                        ratio = ZOOM_MAX / img_zoom;
                    }
                    new_zoom = img_zoom * ratio;

                    /*
                     * Apply the similarity transform that maps the previous
                     * finger pair onto the current one:
                     *   p' = M1 + ratio * R(dtheta) * (p - M0)
                     * so the picture follows the fingers for pan and stays
                     * anchored under the pinch/twist midpoint for zoom/rotate.
                     */
                    nx = m1x + ratio * (cs * rx - sn * ry);
                    ny = m1y + ratio * (sn * rx + cs * ry);

                    if (nx < 0.0f)
                    {
                        nx = 0.0f;
                    }
                    else if (nx > (float)SCREEN_W)
                    {
                        nx = (float)SCREEN_W;
                    }
                    if (ny < 0.0f)
                    {
                        ny = 0.0f;
                    }
                    else if (ny > (float)SCREEN_H)
                    {
                        ny = (float)SCREEN_H;
                    }

                    img_center_x = nx;
                    img_center_y = ny;
                    img_zoom = new_zoom;
                    img_angle += dtheta * (180.0f / PI_F);
                    while (img_angle > 180.0f)
                    {
                        img_angle -= 360.0f;
                    }
                    while (img_angle < -180.0f)
                    {
                        img_angle += 360.0f;
                    }
                }
            }

            rt_memcpy(prev, cur, sizeof(prev));
            prev_both = RT_TRUE;
        }
        else if (count == 1)
        {
            int slot = cur[0].active ? 0 : 1;
            rt_uint16_t x = cur[slot].x;
            rt_uint16_t y = cur[slot].y;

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

                if (key2.stable)
                {
                    if (drag_mode == 0)
                    {
                        /* Wait until the drag direction is clear, then lock
                           the whole touch drag to that axis. */
                        mod_acc_x += dx;
                        mod_acc_y += dy;
                        if (fabsf(mod_acc_x) + fabsf(mod_acc_y) >= MOD_AXIS_LOCK_PX)
                        {
                            drag_mode = (fabsf(mod_acc_x) >= fabsf(mod_acc_y)) ? 1 : 2;
                            dx = mod_acc_x;
                            dy = mod_acc_y;
                            mod_acc_x = 0.0f;
                            mod_acc_y = 0.0f;
                        }
                    }

                    if (drag_mode == 1)
                    {
                        /* KEY2 + left/right drag: right -> CW, left -> CCW. */
                        apply_rotate_delta(dx * ROTATE_DEG_PER_PX);
                    }
                    else if (drag_mode == 2)
                    {
                        /* KEY2 + up/down drag: up -> zoom in, down -> zoom out. */
                        apply_zoom_factor(expf(-dy * ZOOM_PER_PX));
                    }
                }
                else
                {
                    if (drag_mode != 0)
                    {
                        /* KEY2 was released while dragging: skip this frame
                           and go back to move mode. */
                        drag_mode = 0;
                        mod_acc_x = 0.0f;
                        mod_acc_y = 0.0f;
                    }
                    else
                    {
                        float nx = img_center_x + dx;
                        float ny = img_center_y + dy;

                        if (nx < 0.0f)
                        {
                            nx = 0.0f;
                        }
                        else if (nx > (float)SCREEN_W)
                        {
                            nx = (float)SCREEN_W;
                        }
                        if (ny < 0.0f)
                        {
                            ny = 0.0f;
                        }
                        else if (ny > (float)SCREEN_H)
                        {
                            ny = (float)SCREEN_H;
                        }
                        img_center_x = nx;
                        img_center_y = ny;
                    }
                }

                single_x = x;
                single_y = y;
            }

            if (gesture_started)
            {
                gesture_started = RT_FALSE;
                print_state("two fingers up");
            }
            prev_both = RT_FALSE;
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
            prev_both = RT_FALSE;
        }

        if (fabsf(img_center_x - rendered_center_x) > 0.05f
                || fabsf(img_center_y - rendered_center_y) > 0.05f
                || fabsf(img_zoom - rendered_zoom) > 0.002f
                || angle_delta_deg(img_angle, rendered_angle) > 0.1f)
        {
            dirty = RT_TRUE;
        }

        if (dirty)
        {
            rt_tick_t now = rt_tick_get_millisecond();

            if ((now - last_render_ms) >= RENDER_MIN_INTERVAL_MS)
            {
                render_image();
                rendered_center_x = img_center_x;
                rendered_center_y = img_center_y;
                rendered_zoom = img_zoom;
                rendered_angle = img_angle;
                last_render_ms = rt_tick_get_millisecond();
                perf_frames++;
                dirty = RT_FALSE;
            }
        }

        {
            rt_tick_t now = rt_tick_get_millisecond();

            if ((now - perf_last_ms) >= PERF_PRINT_PERIOD_MS)
            {
                uint32_t elapsed = now - perf_last_ms;
                uint32_t fps_x10 = (perf_frames * 10000u + elapsed / 2u) / elapsed;
                int fps_int = (int)(fps_x10 / 10u);
                int fps_dec = (int)(fps_x10 % 10u);
                float cpu = cpu_get_usage();

                if (cpu < 0.0f)
                {
                    rt_kprintf("perf: fps=%d.%d cpu=--\n", fps_int, fps_dec);
                }
                else
                {
                    uint32_t cpu_x10 = (uint32_t)(cpu * 10.0f + 0.5f);

                    rt_kprintf("perf: fps=%d.%d cpu=%d.%d%%\n",
                               fps_int, fps_dec,
                               (int)(cpu_x10 / 10u), (int)(cpu_x10 % 10u));
                }

                perf_frames = 0;
                perf_last_ms = now;
            }
        }

        rt_thread_mdelay(TOUCH_POLL_MS);
    }
}

int main(int argc, char *argv[])
{
    uint8_t pixel_align = 1;

    rt_kprintf("EPIC picture transform demo (render list mode, single-touch panel)\n");
    rt_kprintf("No key + drag: move | KEY2 + left/right: rotate (right=CW, left=CCW) | KEY2 + up/down: zoom (up=in, down=out)\n");

    lcd_dev = open_lcd(&pixel_align, RENDER_BUF_CF);
    if (lcd_dev == RT_NULL)
    {
        rt_kprintf("lcd open failed\n");
        return -1;
    }
    lcd_pixel_align = pixel_align;

    drv_gpu_open();
    drv_epic_setup_render_buffer(&render_buffer[0], &render_buffer[RENDER_BUF_BYTES],
                                 RENDER_BUF_BYTES);
    rt_sem_init(&render_done_sema, "rl_done", 0, RT_IPC_FLAG_FIFO);

    /* Copy the picture from flash to SRAM once, then never read it from
       flash again while rotating/zooming. */
    rt_memcpy(doge_sram, doge_rgb565, IMAGE_BYTES);
    rt_kprintf("image copied to SRAM, %d bytes\n", IMAGE_BYTES);

    /* Show the picture once before touch is enabled. */
    render_image();
    rendered_center_x = img_center_x;
    rendered_center_y = img_center_y;
    rendered_zoom = img_zoom;
    rendered_angle = img_angle;

    if (ft6146_mt_init() == RT_EOK)
    {
        rt_kprintf("FT6146 touch ready (1 point)\n");
    }
    else
    {
        rt_kprintf("FT6146 init failed, touch disabled\n");
    }

    gesture_loop();

    return 0;
}
