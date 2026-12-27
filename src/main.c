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
#include "dancer_carousel_image.h"
#include "cpu_usage_profiler.h"
#include "audio_wave.h"
#include "audio_tuner.h"
#include "tuner_gfx.h"
#include "flappy_game.h"
#include "tetris_game.h"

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
#define ROTATE_3D_DEG_PER_PX    0.5f
#define VIEW_Y_PER_PX           1.0f
#define PAGE_SLIDE_DURATION_MS  300
#define CAROUSEL_COUNT          6
#define CAROUSEL_ANGLE_STEP     60.0f
#define CAROUSEL_IMAGE_W        DANCER_CAROUSEL_IMAGE_WIDTH
#define CAROUSEL_IMAGE_H        DANCER_CAROUSEL_IMAGE_HEIGHT
#define CAROUSEL_SRC_BYTES      (CAROUSEL_IMAGE_W * CAROUSEL_IMAGE_H * 2)
/* One card is fixed at the front of the ring. Six draws use the same type-2
   parameters and differ only in angle; the z difference is the orbit radius. */
#define CAROUSEL_RING_Y         285.0f
#define CAROUSEL_ORBIT_RADIUS_Z 160.0f
#define CAROUSEL_FRONT_Z        (-(SCREEN_H * 5 / 4))
#define CAROUSEL_PIVOT_Z        (CAROUSEL_FRONT_Z - CAROUSEL_ORBIT_RADIUS_Z)
/* Per-card clip estimate for performance (does not change the transform). */
#define CAROUSEL_CLIP_HALF_W    110.0f
#define CAROUSEL_CLIP_Y0        100
#define CAROUSEL_CLIP_Y1        (SCREEN_H - 50)
#define PERF_PRINT_PERIOD_MS    1000
#define AUDIO_PAGE_MODE         2
#define GAME_PAGE_MODE          3
#define TETRIS_PAGE_MODE        4
#define PAGE_MODE_COUNT         5
#define AUDIO_RENDER_INTERVAL_MS 33
#define AUDIO_WAVE_COLUMNS      96
#define AUDIO_WAVE_WINDOW_SAMPLES 512
#define AUDIO_WAVE_CENTER_Y     220
#define AUDIO_WAVE_AMPLITUDE    125
#define AUDIO_WAVE_NOISE_GATE   180
#define AUDIO_LEVEL_X0          24
#define AUDIO_LEVEL_X1          (SCREEN_W - 25)
#define AUDIO_LEVEL_Y0          406
#define AUDIO_LEVEL_Y1          419
#define TUNER_ANALYSIS_INTERVAL_MS 100
#define TUNER_GFX_Y             0
#define TUNER_METER_X0          40
#define TUNER_METER_X1          350
#define TUNER_METER_CENTER_X    195
#define TUNER_METER_Y           360

/* Both doge and the dancer carousel render into the full-frame PSRAM buffer. */
#define RENDER_BUF_CF           RTGRAPHIC_PIXEL_FORMAT_RGB888

/* Keep the whole RGB565 source image in internal SRAM: rotating it from
   flash/PSRAM causes random external-memory reads, which is much slower. */
#define IMAGE_BYTES             (IMAGE_W * IMAGE_H * 2)
ALIGN(64) static uint8_t doge_sram[IMAGE_BYTES];
/* The six small cards all read the same image; keep it in fast SRAM. */
ALIGN(64) static uint8_t carousel_sram[CAROUSEL_SRC_BYTES];

/*
 * The 6-card carousel is rendered to a full-screen buffer in one render-list
 * pass (EPIC_MSG_RENDER_TO_BUF). This is much faster than putting six 3D
 * images in a strip-rendered list, because each image is transformed once
 * per frame instead of once per 56-line LCD strip.
 */
#define CAROUSEL_FB_BYTES       (SCREEN_W * SCREEN_H * 3)
L2_NON_RET_BSS_SECT_BEGIN(carousel_fb_sect)
L2_NON_RET_BSS_SECT(carousel_fb_sect, ALIGN(64) static uint8_t carousel_fb[CAROUSEL_FB_BYTES]);
L2_NON_RET_BSS_SECT(carousel_fb_sect, ALIGN(64) static uint8_t page_next_fb[CAROUSEL_FB_BYTES]);
L2_NON_RET_BSS_SECT(carousel_fb_sect, ALIGN(64) static uint8_t page_slide_fb[CAROUSEL_FB_BYTES]);
L2_NON_RET_BSS_SECT_END

extern rt_device_t open_lcd(uint8_t *pixel_align, uint16_t framebuffer_color_format);
extern void lcd_flush(rt_device_t dev, const EPIC_LayerConfigTypeDef *dst, uint32_t last);
extern void wait_lcd_flush_done(void);

static rt_device_t lcd_dev = RT_NULL;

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
static float rendered_dancer_angle;
static float rendered_dancer_view_y;
static rt_tick_t last_render_ms;

/* 0 = doge, 1 = dancer, 2 = audio, 3 = pitch game, 4 = voice Tetris. */
static int image_mode = 0;
static float dancer_angle = 0.0f;     /* carousel base rotation */
static float dancer_view_y = 80.0f; /* shared 3D viewpoint above the ring */

static int16_t audio_pcm[AUDIO_WAVE_WINDOW_SAMPLES];
static float audio_gain = 1.0f;
static float audio_level;
static float audio_peak_level;
static rt_bool_t tuner_text_dirty = RT_TRUE;
static rt_tick_t last_tuner_analysis_ms;

static const char *image_mode_name(int mode)
{
    if (mode == 1) return "dancer (3D)";
    if (mode == AUDIO_PAGE_MODE) return "audio waveform";
    if (mode == GAME_PAGE_MODE) return "pitch flappy";
    if (mode == TETRIS_PAGE_MODE) return "voice tetris";
    return "doge (2D)";
}

static rt_bool_t mode_has_audio(int mode)
{
    return (mode == AUDIO_PAGE_MODE || mode == GAME_PAGE_MODE
            || mode == TETRIS_PAGE_MODE) ? RT_TRUE : RT_FALSE;
}

static rt_bool_t mode_is_display_only(int mode)
{
    return mode_has_audio(mode);
}

static void reset_page_states(void)
{
    img_center_x = SCREEN_W / 2.0f;
    img_center_y = SCREEN_H / 2.0f;
    img_zoom = 1.0f;
    img_angle = 0.0f;
    dancer_angle = 0.0f;
    dancer_view_y = 80.0f;
    audio_gain = 1.0f;
    audio_level = 0.0f;
    audio_peak_level = 0.0f;
    tuner_text_dirty = RT_TRUE;
    last_tuner_analysis_ms = 0;
    audio_wave_reset();
    audio_tuner_reset();
    flappy_game_reset();
    tetris_game_reset();
}

static void switch_image_mode(int new_mode);

static float normalize_angle_deg(float a)
{
    while (a > 180.0f)
    {
        a -= 360.0f;
    }
    while (a <= -180.0f)
    {
        a += 360.0f;
    }
    return a;
}

static void render_buf_done_cb(drv_epic_render_list_t rl, EPIC_LayerConfigTypeDef *p_dst,
                               void *usr_data, uint32_t last)
{
    (void)rl;
    (void)p_dst;
    (void)usr_data;
    (void)last;
    rt_sem_release(&render_done_sema);
}

static void add_fill_rect(drv_epic_render_buf *render_buf,
                          int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                          uint8_t r, uint8_t g, uint8_t b)
{
    drv_epic_operation *o;

    if (x1 < x0 || y1 < y0)
    {
        return;
    }

    o = drv_epic_alloc_op(render_buf);
    RT_ASSERT(o != NULL);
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

static void add_tuner_gfx_image(drv_epic_render_buf *render_buf)
{
    drv_epic_operation *o = drv_epic_alloc_op(render_buf);
    EPIC_LayerConfigTypeDef *img;

    RT_ASSERT(o != NULL);
    o->op = DRV_EPIC_DRAW_IMAGE;
    o->clip_area.x0 = 0;
    o->clip_area.y0 = TUNER_GFX_Y;
    o->clip_area.x1 = TUNER_GFX_WIDTH - 1;
    o->clip_area.y1 = TUNER_GFX_Y + TUNER_GFX_HEIGHT - 1;
    HAL_EPIC_LayerConfigInit(&o->mask);
    o->desc.blend.use_dest_as_bg = EPIC_BLEND_MODE_NORMAL;

    img = &o->desc.blend.layer;
    HAL_EPIC_LayerConfigInit(img);
    img->data = (uint8_t *)tuner_gfx_frame();
    img->color_mode = EPIC_COLOR_RGB888;
    img->width = TUNER_GFX_WIDTH;
    img->height = TUNER_GFX_HEIGHT;
    img->total_width = TUNER_GFX_WIDTH;
    img->x_offset = 0;
    img->y_offset = TUNER_GFX_Y;
    img->data_size = TUNER_GFX_BYTES;
    img->color_en = false;
    img->alpha = 255;
    img->ax_mode = ALPHA_BLEND_RGBCOLOR;
    img->transform_cfg.scale_x = EPIC_INPUT_SCALE_NONE;
    img->transform_cfg.scale_y = EPIC_INPUT_SCALE_NONE;
    drv_epic_commit_op(o);
}

static void render_page_to_buf(uint8_t *fb)
{
    drv_epic_render_buf render_buf;
    drv_epic_render_list_t rl;
    EPIC_AreaTypeDef ow_area;
    drv_epic_operation *o;
    EPIC_LayerConfigTypeDef *img;
    EPIC_MsgTypeDef msg;
    uint32_t scale = (uint32_t)lroundf((float)EPIC_INPUT_SCALE_NONE / img_zoom);
    rt_err_t err;

    /* Full-screen destination in PSRAM, shared by doge and the carousel. */
    render_buf.cf = EPIC_COLOR_RGB888;
    render_buf.data = fb;
    render_buf.area = screen_area;

    rl = drv_epic_alloc_render_list(&render_buf, &ow_area);
    RT_ASSERT(rl != NULL);
    (void)ow_area;

    /* 1) Clear the whole screen to black. */
    add_fill_rect(&render_buf, 0, 0, SCREEN_W - 1, SCREEN_H - 1, 0, 0, 0);

    /* 2) Draw the picture(s) on top. */
    if (image_mode == 0)
    {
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
    }
    else if (image_mode == 1)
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

        /* Draw back cards first so the front card covers them. */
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

        for (i = 0; i < CAROUSEL_COUNT; i++)
        {
            int idx = order[i];

            o = drv_epic_alloc_op(&render_buf);
            RT_ASSERT(o != NULL);
            o->op = DRV_EPIC_DRAW_IMAGE;
            {
                float rad = angles[idx] * (PI_F / 180.0f);
                float card_x = SCREEN_W / 2.0f
                               - CAROUSEL_ORBIT_RADIUS_Z * 0.86f * sinf(rad);
                int16_t clip_x0 = (int16_t)lroundf(card_x - CAROUSEL_CLIP_HALF_W);
                int16_t clip_x1 = (int16_t)lroundf(card_x + CAROUSEL_CLIP_HALF_W);
                int16_t clip_y0 = CAROUSEL_CLIP_Y0;
                int16_t clip_y1 = CAROUSEL_CLIP_Y1;

                if (clip_x0 < 0) clip_x0 = 0;
                if (clip_x1 > SCREEN_W - 1) clip_x1 = SCREEN_W - 1;
                o->clip_area.x0 = clip_x0;
                o->clip_area.y0 = clip_y0;
                o->clip_area.x1 = clip_x1;
                o->clip_area.y1 = clip_y1;
            }
            HAL_EPIC_LayerConfigInit(&o->mask);
            o->desc.blend.use_dest_as_bg = EPIC_BLEND_MODE_NORMAL;

            img = &o->desc.blend.layer;
            HAL_EPIC_LayerConfigInit(img);
            img->data = (uint8_t *)carousel_sram;
            img->color_mode = EPIC_COLOR_RGB565;
            img->width = CAROUSEL_IMAGE_W;
            img->height = CAROUSEL_IMAGE_H;
            img->total_width = CAROUSEL_IMAGE_W;
            img->x_offset = x_offset;
            img->y_offset = y_offset;
            img->color_en = false;
            img->alpha = 255;
            img->ax_mode = ALPHA_BLEND_RGBCOLOR;

            /*
             * SF32LB52X does not support the EPIC matrix transform path.
             * One card is fixed at the ring radius; the six draws use the
             * same parameters and differ only in the type-2 yaw angle.
             */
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
    else if (image_mode == AUDIO_PAGE_MODE)
    {
        int32_t sum = 0;
        int32_t mean = 0;
        int32_t peak = 0;
        uint64_t sum_sq = 0;
        rt_bool_t have_samples;
        float level;
        int i;
        int col;

        if (tuner_text_dirty)
        {
            tuner_gfx_update(audio_tuner_get());
            SCB_CleanDCache();
            tuner_text_dirty = RT_FALSE;
        }
        add_tuner_gfx_image(&render_buf);

        have_samples = audio_wave_get_recent(audio_pcm, AUDIO_WAVE_WINDOW_SAMPLES);
        if (have_samples)
        {
            for (i = 0; i < AUDIO_WAVE_WINDOW_SAMPLES; i++)
            {
                sum += audio_pcm[i];
            }
            mean = sum / AUDIO_WAVE_WINDOW_SAMPLES;
        }

        for (i = 0; i < AUDIO_WAVE_WINDOW_SAMPLES; i++)
        {
            int32_t centered = have_samples ? (int32_t)audio_pcm[i] - mean : 0;
            int32_t magnitude = centered >= 0 ? centered : -centered;

            if (magnitude > peak)
            {
                peak = magnitude;
            }
            sum_sq += (uint64_t)((int64_t)centered * (int64_t)centered);
        }

        if (have_samples)
        {
            float target_gain = 12000.0f / (float)(peak > 0 ? peak : 1);

            if (target_gain < 0.5f) target_gain = 0.5f;
            if (target_gain > 16.0f) target_gain = 16.0f;
            if (target_gain < audio_gain)
            {
                audio_gain += (target_gain - audio_gain) * 0.35f;
            }
            else
            {
                audio_gain += (target_gain - audio_gain) * 0.03f;
            }
        }
        else
        {
            audio_gain = 1.0f;
        }

        /* A faint center guide makes silence visible as a deliberate flat line. */
        add_fill_rect(&render_buf, 8, AUDIO_WAVE_CENTER_Y,
                      SCREEN_W - 9, AUDIO_WAVE_CENTER_Y, 0, 45, 45);

        for (col = 0; col < AUDIO_WAVE_COLUMNS; col++)
        {
            int start = col * AUDIO_WAVE_WINDOW_SAMPLES / AUDIO_WAVE_COLUMNS;
            int end = (col + 1) * AUDIO_WAVE_WINDOW_SAMPLES / AUDIO_WAVE_COLUMNS;
            int32_t min_value = 0;
            int32_t max_value = 0;
            int16_t x0 = (int16_t)(3 + col * 4);
            int16_t top = AUDIO_WAVE_CENTER_Y;
            int16_t bottom = AUDIO_WAVE_CENTER_Y + 1;

            if (have_samples && peak >= AUDIO_WAVE_NOISE_GATE)
            {
                min_value = 32767;
                max_value = -32768;
                for (i = start; i < end; i++)
                {
                    int32_t centered = (int32_t)audio_pcm[i] - mean;
                    int32_t value = (int32_t)(centered * audio_gain);

                    if (value > 32767) value = 32767;
                    if (value < -32768) value = -32768;
                    if (value < min_value) min_value = value;
                    if (value > max_value) max_value = value;
                }

                top = (int16_t)(AUDIO_WAVE_CENTER_Y
                                - max_value * AUDIO_WAVE_AMPLITUDE / 32768);
                bottom = (int16_t)(AUDIO_WAVE_CENTER_Y
                                   - min_value * AUDIO_WAVE_AMPLITUDE / 32768 + 1);
                if (top < AUDIO_WAVE_CENTER_Y - AUDIO_WAVE_AMPLITUDE)
                    top = AUDIO_WAVE_CENTER_Y - AUDIO_WAVE_AMPLITUDE;
                if (bottom > AUDIO_WAVE_CENTER_Y + AUDIO_WAVE_AMPLITUDE)
                    bottom = AUDIO_WAVE_CENTER_Y + AUDIO_WAVE_AMPLITUDE;
                if (bottom <= top) bottom = top + 1;
            }

            add_fill_rect(&render_buf, x0, top, x0 + 2, bottom,
                          0, 220, 180);
        }

        /* ±50-cent tuner scale, with a green ±5-cent in-tune window. */
        add_fill_rect(&render_buf, TUNER_METER_X0, TUNER_METER_Y,
                      TUNER_METER_X1, TUNER_METER_Y + 2, 0, 45, 45);
        add_fill_rect(&render_buf, TUNER_METER_CENTER_X - 15, TUNER_METER_Y - 2,
                      TUNER_METER_CENTER_X + 15, TUNER_METER_Y + 4, 0, 70, 40);
        add_fill_rect(&render_buf, TUNER_METER_X0, TUNER_METER_Y - 5,
                      TUNER_METER_X0 + 1, TUNER_METER_Y + 7, 0, 100, 100);
        add_fill_rect(&render_buf, TUNER_METER_CENTER_X - 77, TUNER_METER_Y - 3,
                      TUNER_METER_CENTER_X - 76, TUNER_METER_Y + 5, 0, 80, 80);
        add_fill_rect(&render_buf, TUNER_METER_CENTER_X, TUNER_METER_Y - 7,
                      TUNER_METER_CENTER_X + 1, TUNER_METER_Y + 9, 0, 180, 100);
        add_fill_rect(&render_buf, TUNER_METER_CENTER_X + 76, TUNER_METER_Y - 3,
                      TUNER_METER_CENTER_X + 77, TUNER_METER_Y + 5, 0, 80, 80);
        add_fill_rect(&render_buf, TUNER_METER_X1 - 1, TUNER_METER_Y - 5,
                      TUNER_METER_X1, TUNER_METER_Y + 7, 0, 100, 100);

        if (audio_tuner_get()->valid)
        {
            float cents = audio_tuner_get()->cents;
            int marker_x;

            if (cents > 50.0f) cents = 50.0f;
            if (cents < -50.0f) cents = -50.0f;
            marker_x = TUNER_METER_CENTER_X
                       + (int)(cents * (TUNER_METER_X1 - TUNER_METER_CENTER_X) / 50.0f);
            if (fabsf(cents) <= AUDIO_TUNER_IN_TUNE_CENTS)
            {
                add_fill_rect(&render_buf, marker_x - 2, TUNER_METER_Y - 12,
                              marker_x + 2, TUNER_METER_Y + 14, 0, 255, 120);
            }
            else if (cents > 0.0f)
            {
                add_fill_rect(&render_buf, marker_x - 2, TUNER_METER_Y - 12,
                              marker_x + 2, TUNER_METER_Y + 14, 255, 130, 20);
            }
            else
            {
                add_fill_rect(&render_buf, marker_x - 2, TUNER_METER_Y - 12,
                              marker_x + 2, TUNER_METER_Y + 14, 20, 170, 255);
            }
        }

        level = sqrtf((float)sum_sq / AUDIO_WAVE_WINDOW_SAMPLES)
                * audio_gain / 12000.0f;
        if (!have_samples || peak < AUDIO_WAVE_NOISE_GATE || level < 0.0f)
        {
            level = 0.0f;
        }
        if (level > 1.0f) level = 1.0f;
        if (level > audio_level)
        {
            audio_level += (level - audio_level) * 0.45f;
        }
        else
        {
            audio_level += (level - audio_level) * 0.08f;
        }
        if (level > audio_peak_level)
        {
            audio_peak_level = level;
        }
        else
        {
            audio_peak_level -= 0.004f;
            if (audio_peak_level < 0.0f) audio_peak_level = 0.0f;
        }

        add_fill_rect(&render_buf, AUDIO_LEVEL_X0, AUDIO_LEVEL_Y0,
                      AUDIO_LEVEL_X1, AUDIO_LEVEL_Y1, 0, 35, 35);
        if (audio_level > 0.001f)
        {
            int width = (int)((AUDIO_LEVEL_X1 - AUDIO_LEVEL_X0 + 1)
                              * audio_level);

            add_fill_rect(&render_buf, AUDIO_LEVEL_X0, AUDIO_LEVEL_Y0,
                          AUDIO_LEVEL_X0 + width - 1, AUDIO_LEVEL_Y1,
                          0, 200, 120);
        }
        if (audio_peak_level > 0.001f)
        {
            int range = AUDIO_LEVEL_X1 - AUDIO_LEVEL_X0 - 2;
            int x = AUDIO_LEVEL_X0 + (int)(range * audio_peak_level);

            add_fill_rect(&render_buf, x, AUDIO_LEVEL_Y0 - 2,
                          x + 2, AUDIO_LEVEL_Y1 + 2, 180, 255, 220);
        }

        /* Green = capturing, red = microphone open failed. */
        if (audio_wave_is_running())
        {
            add_fill_rect(&render_buf, SCREEN_W - 17, 16,
                          SCREEN_W - 10, 23, 0, 220, 100);
        }
        else
        {
            add_fill_rect(&render_buf, SCREEN_W - 17, 16,
                          SCREEN_W - 10, 23, 220, 40, 40);
        }
    }
    else if (image_mode == GAME_PAGE_MODE)
    {
        flappy_game_render(&render_buf);
    }
    else
    {
        tetris_game_render(&render_buf);
    }

    /* 3) Submit the list. */
    rt_memset(&msg, 0, sizeof(msg));
    /* Render the full frame once, then flush it to the LCD. */
    msg.id = EPIC_MSG_RENDER_TO_BUF;
    msg.render_list = rl;
    msg.content.r2b.dst_area = screen_area;
    msg.content.r2b.done_cb = render_buf_done_cb;
    msg.content.r2b.usr_data = RT_NULL;
    drv_epic_render_msg_commit(&msg);

    err = rt_sem_take(&render_done_sema, rt_tick_from_millisecond(10000));
    RT_ASSERT(RT_EOK == err);

    /* The GPU wrote through the data cache; invalidate before the CPU/DMA
       reads the full frame back. */
    SCB_InvalidateDCache();
}

static void display_frame(const uint8_t *fb)
{
    EPIC_LayerConfigTypeDef fb_layer;

    HAL_EPIC_LayerConfigInit(&fb_layer);
    fb_layer.data = (uint8_t *)fb;
    fb_layer.color_mode = EPIC_COLOR_RGB888;
    fb_layer.width = SCREEN_W;
    fb_layer.height = SCREEN_H;
    fb_layer.total_width = SCREEN_W;
    fb_layer.x_offset = 0;
    fb_layer.y_offset = 0;
    fb_layer.data_size = CAROUSEL_FB_BYTES;
    lcd_flush(lcd_dev, &fb_layer, 1);
    wait_lcd_flush_done();
}

static void render_image(void)
{
    render_page_to_buf(carousel_fb);
    display_frame(carousel_fb);
}

static void add_slide_image(drv_epic_render_buf *render_buf, uint8_t *fb,
                            int16_t x_offset)
{
    drv_epic_operation *o = drv_epic_alloc_op(render_buf);
    EPIC_LayerConfigTypeDef *img;

    RT_ASSERT(o != NULL);
    o->op = DRV_EPIC_DRAW_IMAGE;
    o->clip_area = screen_area;
    HAL_EPIC_LayerConfigInit(&o->mask);
    o->desc.blend.use_dest_as_bg = EPIC_BLEND_MODE_NORMAL;

    img = &o->desc.blend.layer;
    HAL_EPIC_LayerConfigInit(img);
    img->data = fb;
    img->color_mode = EPIC_COLOR_RGB888;
    img->width = SCREEN_W;
    img->height = SCREEN_H;
    img->total_width = SCREEN_W;
    img->x_offset = x_offset;
    img->y_offset = 0;
    img->data_size = CAROUSEL_FB_BYTES;
    img->color_en = false;
    img->alpha = 255;
    img->ax_mode = ALPHA_BLEND_RGBCOLOR;
    img->transform_cfg.scale_x = EPIC_INPUT_SCALE_NONE;
    img->transform_cfg.scale_y = EPIC_INPUT_SCALE_NONE;
    drv_epic_commit_op(o);
}

static void render_slide_frame(int offset)
{
    drv_epic_render_buf render_buf;
    drv_epic_render_list_t rl;
    EPIC_AreaTypeDef ow_area;
    EPIC_MsgTypeDef msg;
    int16_t old_x = (int16_t)-offset;
    int16_t new_x = (int16_t)(SCREEN_W - offset);
    rt_err_t err;

    /* All five pages move left in the cyclic doge -> dancer -> audio -> game -> tetris order. */

    render_buf.cf = EPIC_COLOR_RGB888;
    render_buf.data = page_slide_fb;
    render_buf.area = screen_area;
    rl = drv_epic_alloc_render_list(&render_buf, &ow_area);
    RT_ASSERT(rl != NULL);
    (void)ow_area;

    /* The two opaque images exactly cover the screen. Skip the image that is
       completely outside at the first/last frame. */
    if (offset < SCREEN_W)
    {
        add_slide_image(&render_buf, carousel_fb, old_x);
    }
    if (offset > 0)
    {
        add_slide_image(&render_buf, page_next_fb, new_x);
    }

    rt_memset(&msg, 0, sizeof(msg));
    msg.id = EPIC_MSG_RENDER_TO_BUF;
    msg.render_list = rl;
    msg.content.r2b.dst_area = screen_area;
    msg.content.r2b.done_cb = render_buf_done_cb;
    msg.content.r2b.usr_data = RT_NULL;
    drv_epic_render_msg_commit(&msg);

    err = rt_sem_take(&render_done_sema, rt_tick_from_millisecond(10000));
    RT_ASSERT(RT_EOK == err);
    SCB_InvalidateDCache();
}

static void switch_image_mode(int new_mode)
{
    int old_mode = image_mode;
    int last_offset = -1;
    rt_tick_t start_ms;

    if (old_mode == new_mode)
    {
        return;
    }

    /* Preserve the current page as the animation's outgoing frame. */
    render_page_to_buf(carousel_fb);
    if (mode_has_audio(old_mode))
    {
        audio_wave_stop();
    }

    /* The incoming page is rendered in its default state before sliding in. */
    image_mode = new_mode;
    reset_page_states();
    render_page_to_buf(page_next_fb);

    start_ms = rt_tick_get_millisecond();
    while (last_offset < SCREEN_W)
    {
        rt_tick_t elapsed = rt_tick_get_millisecond() - start_ms;
        int offset;

        if (elapsed >= PAGE_SLIDE_DURATION_MS)
        {
            offset = SCREEN_W;
        }
        else
        {
            offset = (int)(elapsed * SCREEN_W / PAGE_SLIDE_DURATION_MS);
        }

        if (offset != last_offset)
        {
            render_slide_frame(offset);
            display_frame(page_slide_fb);
            last_offset = offset;
        }
        else
        {
            rt_thread_mdelay(2);
        }
    }

    /* Keep the normal renderer's current framebuffer in sync with the LCD. */
    rt_memcpy(carousel_fb, page_next_fb, CAROUSEL_FB_BYTES);
    rendered_center_x = img_center_x;
    rendered_center_y = img_center_y;
    rendered_zoom = img_zoom;
    rendered_angle = img_angle;
    rendered_dancer_angle = dancer_angle;
    rendered_dancer_view_y = dancer_view_y;
    last_render_ms = rt_tick_get_millisecond();
    if (mode_has_audio(image_mode))
    {
        audio_wave_start();
    }
    rt_kprintf("image: %s (slide done, state reset)\n",
               image_mode_name(image_mode));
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

#ifndef BSP_KEY1_PIN
#define BSP_KEY1_PIN            34
#endif
#ifndef BSP_KEY1_ACTIVE_HIGH
#define BSP_KEY1_ACTIVE_HIGH    1
#endif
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
    struct key_state key1;
    struct key_state key2;
    int key1_last;
    int key2_last;

    key_init(&key1, BSP_KEY1_PIN, BSP_KEY1_ACTIVE_HIGH);
    key_init(&key2, BSP_KEY2_PIN, BSP_KEY2_ACTIVE_HIGH);
    key1_last = key1.stable;
    key2_last = key2.stable;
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

        key_update(&key1);
        key_update(&key2);

        if (key1.stable && !key1_last)
        {
            switch_image_mode((image_mode + 1) % PAGE_MODE_COUNT);
            single_down = RT_FALSE;
            drag_mode = 0;
            mod_acc_x = 0.0f;
            mod_acc_y = 0.0f;
            dirty = RT_FALSE;
        }
        key1_last = key1.stable;
        if (image_mode == GAME_PAGE_MODE && key2.stable && !key2_last)
        {
            flappy_game_reset();
            dirty = RT_TRUE;
        }
        if (image_mode == TETRIS_PAGE_MODE && key2.stable && !key2_last)
        {
            tetris_game_reset();
            dirty = RT_TRUE;
        }
        key2_last = key2.stable;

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

            if (prev_both && !mode_is_display_only(image_mode))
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

            if (mode_is_display_only(image_mode))
            {
                /* Audio and game pages ignore one-finger drags. */
                single_x = x;
                single_y = y;
                single_down = RT_TRUE;
                drag_mode = 0;
                mod_acc_x = 0.0f;
                mod_acc_y = 0.0f;
            }
            else if (image_mode == 1)
            {
                /* Horizontal drag: horizontal 3D rotation.
                   Vertical drag: move the 3D viewpoint up/down. */
                if (single_down)
                {
                    float dx = (float)x - (float)single_x;
                    float dy = (float)y - (float)single_y;

                    dancer_angle -= dx * ROTATE_3D_DEG_PER_PX;
                    while (dancer_angle > 180.0f)
                    {
                        dancer_angle -= 360.0f;
                    }
                    while (dancer_angle <= -180.0f)
                    {
                        dancer_angle += 360.0f;
                    }

                    dancer_view_y += dy * VIEW_Y_PER_PX;
                    if (dancer_view_y < 0.0f)
                    {
                        dancer_view_y = 0.0f;
                    }
                    else if (dancer_view_y > (float)SCREEN_H)
                    {
                        dancer_view_y = (float)SCREEN_H;
                    }
                }

                single_x = x;
                single_y = y;
                single_down = RT_TRUE;
                drag_mode = 0;
                mod_acc_x = 0.0f;
                mod_acc_y = 0.0f;
            }
            else
            {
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
                || angle_delta_deg(img_angle, rendered_angle) > 0.1f
                || angle_delta_deg(dancer_angle, rendered_dancer_angle) > 0.1f
                || fabsf(dancer_view_y - rendered_dancer_view_y) > 0.05f)
        {
            dirty = RT_TRUE;
        }

        if (mode_has_audio(image_mode)
                && (rt_tick_get_millisecond() - last_tuner_analysis_ms)
                >= TUNER_ANALYSIS_INTERVAL_MS)
        {
            last_tuner_analysis_ms = rt_tick_get_millisecond();
            audio_tuner_update();
            tuner_text_dirty = RT_TRUE;
            dirty = RT_TRUE;
        }

        if (image_mode == GAME_PAGE_MODE)
        {
            flappy_game_update();
        }
        else if (image_mode == TETRIS_PAGE_MODE)
        {
            tetris_game_update();
        }

        if (mode_has_audio(image_mode)
                && (rt_tick_get_millisecond() - last_render_ms) >= AUDIO_RENDER_INTERVAL_MS)
        {
            dirty = RT_TRUE;
        }

        if (dirty)
        {
            rt_tick_t now = rt_tick_get_millisecond();

            if ((now - last_render_ms) >= RENDER_MIN_INTERVAL_MS)
            {
                /* Throttle from frame start, not frame end; otherwise the
                   render time is added to the 20 ms interval. */
                last_render_ms = now;
                render_image();
                rendered_center_x = img_center_x;
                rendered_center_y = img_center_y;
                rendered_zoom = img_zoom;
                rendered_angle = img_angle;
                rendered_dancer_angle = dancer_angle;
                rendered_dancer_view_y = dancer_view_y;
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
    rt_kprintf("KEY1: slide doge -> dancer -> audio -> pitch game -> tetris -> doge; states reset\n");
    rt_kprintf("doge: drag=move, KEY2 left/right=rotate, KEY2 up/down=zoom\n");
    rt_kprintf("dancer: 6-card ring, left/right = rotate, up/down = viewpoint\n");
    rt_kprintf("audio: live waveform, RMS and A4=440Hz tuner (65-1000Hz)\n");
    rt_kprintf("game: pitch 110-880Hz controls height, silence falls, KEY2 retry\n");
    rt_kprintf("tetris: C#3 rotate, E3 left, G#3 right, B3 down, KEY2 retry\n");

    lcd_dev = open_lcd(&pixel_align, RENDER_BUF_CF);
    if (lcd_dev == RT_NULL)
    {
        rt_kprintf("lcd open failed\n");
        return -1;
    }

    drv_gpu_open();
    /* The render-list manager still needs init; strip buffers are no longer
       used because both modes render to the full-frame PSRAM buffer. */
    drv_epic_setup_render_buffer((uint8_t *)carousel_fb,
                                 (uint8_t *)carousel_fb + CAROUSEL_FB_BYTES / 2,
                                 CAROUSEL_FB_BYTES / 2);
    rt_sem_init(&render_done_sema, "rl_done", 0, RT_IPC_FLAG_FIFO);

    /* Copy the pictures from flash to SRAM once, then never read them from
       flash again while rotating/zooming. */
    rt_memcpy(doge_sram, doge_rgb565, IMAGE_BYTES);
    rt_memcpy(carousel_sram, dancer_carousel_rgb565, CAROUSEL_SRC_BYTES);
    rt_kprintf("images copied to SRAM, %d + %d bytes\n",
               IMAGE_BYTES, CAROUSEL_SRC_BYTES);

    /* Show the picture once before touch is enabled. */
    render_image();
    rendered_center_x = img_center_x;
    rendered_center_y = img_center_y;
    rendered_zoom = img_zoom;
    rendered_angle = img_angle;
    rendered_dancer_angle = dancer_angle;
    rendered_dancer_view_y = dancer_view_y;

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
