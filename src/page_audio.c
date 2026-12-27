#include <rtthread.h>
#include <math.h>
#include "bf0_hal.h"
#include "audio_wave.h"
#include "audio_tuner.h"
#include "tuner_gfx.h"
#include "gfx_common.h"
#include "page_audio.h"

#define AUDIO_WAVE_COLUMNS       96
#define AUDIO_WAVE_WINDOW_SAMPLES 512
#define AUDIO_WAVE_CENTER_Y      220
#define AUDIO_WAVE_AMPLITUDE     125
#define AUDIO_WAVE_NOISE_GATE    180
#define AUDIO_LEVEL_X0           24
#define AUDIO_LEVEL_X1           (SCREEN_W - 25)
#define AUDIO_LEVEL_Y0           406
#define AUDIO_LEVEL_Y1           419
#define TUNER_ANALYSIS_INTERVAL_MS 100
#define TUNER_GFX_Y              0
#define TUNER_METER_X0           40
#define TUNER_METER_X1           350
#define TUNER_METER_CENTER_X     195
#define TUNER_METER_Y            360

static int16_t audio_pcm[AUDIO_WAVE_WINDOW_SAMPLES];
static float audio_gain = 1.0f;
static float audio_level;
static float audio_peak_level;
static rt_bool_t tuner_text_dirty = RT_TRUE;
static rt_tick_t last_tuner_analysis_ms;

static void page_audio_reset(void)
{
    audio_gain = 1.0f;
    audio_level = 0.0f;
    audio_peak_level = 0.0f;
    tuner_text_dirty = RT_TRUE;
    last_tuner_analysis_ms = 0;
}

static rt_bool_t page_audio_update(const input_state_t *input, rt_tick_t now)
{
    (void)input;
    if (now - last_tuner_analysis_ms >= TUNER_ANALYSIS_INTERVAL_MS)
    {
        last_tuner_analysis_ms = now;
        tuner_text_dirty = RT_TRUE;
    }
    return RT_FALSE;
}

static void draw_waveform(drv_epic_render_buf *render_buf,
                          rt_bool_t have_samples, int32_t mean, int32_t peak)
{
    int col;
    int i;

    gfx_fill_rect(render_buf, 8, AUDIO_WAVE_CENTER_Y,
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
        gfx_fill_rect(render_buf, x0, top, x0 + 2, bottom, 0, 220, 180);
    }
}

static void draw_tuner_meter(drv_epic_render_buf *render_buf)
{
    const audio_tuner_result_t *tuner = audio_tuner_get();

    gfx_fill_rect(render_buf, TUNER_METER_X0, TUNER_METER_Y,
                  TUNER_METER_X1, TUNER_METER_Y + 2, 0, 45, 45);
    gfx_fill_rect(render_buf, TUNER_METER_CENTER_X - 15, TUNER_METER_Y - 2,
                  TUNER_METER_CENTER_X + 15, TUNER_METER_Y + 4, 0, 70, 40);
    gfx_fill_rect(render_buf, TUNER_METER_X0, TUNER_METER_Y - 5,
                  TUNER_METER_X0 + 1, TUNER_METER_Y + 7, 0, 100, 100);
    gfx_fill_rect(render_buf, TUNER_METER_CENTER_X - 77, TUNER_METER_Y - 3,
                  TUNER_METER_CENTER_X - 76, TUNER_METER_Y + 5, 0, 80, 80);
    gfx_fill_rect(render_buf, TUNER_METER_CENTER_X, TUNER_METER_Y - 7,
                  TUNER_METER_CENTER_X + 1, TUNER_METER_Y + 9, 0, 180, 100);
    gfx_fill_rect(render_buf, TUNER_METER_CENTER_X + 76, TUNER_METER_Y - 3,
                  TUNER_METER_CENTER_X + 77, TUNER_METER_Y + 5, 0, 80, 80);
    gfx_fill_rect(render_buf, TUNER_METER_X1 - 1, TUNER_METER_Y - 5,
                  TUNER_METER_X1, TUNER_METER_Y + 7, 0, 100, 100);

    if (tuner->valid)
    {
        float cents = tuner->cents;
        int marker_x;

        if (cents > 50.0f) cents = 50.0f;
        if (cents < -50.0f) cents = -50.0f;
        marker_x = TUNER_METER_CENTER_X
                   + (int)(cents * (TUNER_METER_X1 - TUNER_METER_CENTER_X) / 50.0f);
        if (fabsf(cents) <= AUDIO_TUNER_IN_TUNE_CENTS)
        {
            gfx_fill_rect(render_buf, marker_x - 2, TUNER_METER_Y - 12,
                          marker_x + 2, TUNER_METER_Y + 14, 0, 255, 120);
        }
        else if (cents > 0.0f)
        {
            gfx_fill_rect(render_buf, marker_x - 2, TUNER_METER_Y - 12,
                          marker_x + 2, TUNER_METER_Y + 14, 255, 130, 20);
        }
        else
        {
            gfx_fill_rect(render_buf, marker_x - 2, TUNER_METER_Y - 12,
                          marker_x + 2, TUNER_METER_Y + 14, 20, 170, 255);
        }
    }
}

static void draw_level(drv_epic_render_buf *render_buf, float level)
{
    if (level > audio_level)
        audio_level += (level - audio_level) * 0.45f;
    else
        audio_level += (level - audio_level) * 0.08f;
    if (level > audio_peak_level)
        audio_peak_level = level;
    else
    {
        audio_peak_level -= 0.004f;
        if (audio_peak_level < 0.0f) audio_peak_level = 0.0f;
    }

    gfx_fill_rect(render_buf, AUDIO_LEVEL_X0, AUDIO_LEVEL_Y0,
                  AUDIO_LEVEL_X1, AUDIO_LEVEL_Y1, 0, 35, 35);
    if (audio_level > 0.001f)
    {
        int width = (int)((AUDIO_LEVEL_X1 - AUDIO_LEVEL_X0 + 1) * audio_level);
        gfx_fill_rect(render_buf, AUDIO_LEVEL_X0, AUDIO_LEVEL_Y0,
                      AUDIO_LEVEL_X0 + width - 1, AUDIO_LEVEL_Y1, 0, 200, 120);
    }
    if (audio_peak_level > 0.001f)
    {
        int range = AUDIO_LEVEL_X1 - AUDIO_LEVEL_X0 - 2;
        int x = AUDIO_LEVEL_X0 + (int)(range * audio_peak_level);
        gfx_fill_rect(render_buf, x, AUDIO_LEVEL_Y0 - 2,
                      x + 2, AUDIO_LEVEL_Y1 + 2, 180, 255, 220);
    }
}

static void page_audio_render(drv_epic_render_buf *render_buf)
{
    int32_t sum = 0;
    int32_t mean = 0;
    int32_t peak = 0;
    uint64_t sum_sq = 0;
    rt_bool_t have_samples;
    float level;
    int i;

    if (tuner_text_dirty)
    {
        tuner_gfx_update(audio_tuner_get());
        SCB_CleanDCache();
        tuner_text_dirty = RT_FALSE;
    }
    gfx_add_image(render_buf, tuner_gfx_frame(), EPIC_COLOR_RGB888,
                  TUNER_GFX_WIDTH, TUNER_GFX_HEIGHT, TUNER_GFX_WIDTH,
                  0, TUNER_GFX_Y, TUNER_GFX_BYTES, RT_NULL);

    have_samples = audio_wave_get_recent(audio_pcm, AUDIO_WAVE_WINDOW_SAMPLES);
    if (have_samples)
    {
        for (i = 0; i < AUDIO_WAVE_WINDOW_SAMPLES; i++) sum += audio_pcm[i];
        mean = sum / AUDIO_WAVE_WINDOW_SAMPLES;
    }
    for (i = 0; i < AUDIO_WAVE_WINDOW_SAMPLES; i++)
    {
        int32_t centered = have_samples ? (int32_t)audio_pcm[i] - mean : 0;
        int32_t magnitude = centered >= 0 ? centered : -centered;

        if (magnitude > peak) peak = magnitude;
        sum_sq += (uint64_t)((int64_t)centered * (int64_t)centered);
    }

    if (have_samples)
    {
        float target_gain = 12000.0f / (float)(peak > 0 ? peak : 1);
        if (target_gain < 0.5f) target_gain = 0.5f;
        if (target_gain > 16.0f) target_gain = 16.0f;
        audio_gain += (target_gain - audio_gain)
                      * (target_gain < audio_gain ? 0.35f : 0.03f);
    }
    else
    {
        audio_gain = 1.0f;
    }

    draw_waveform(render_buf, have_samples, mean, peak);
    draw_tuner_meter(render_buf);
    level = sqrtf((float)sum_sq / AUDIO_WAVE_WINDOW_SAMPLES)
            * audio_gain / 12000.0f;
    if (!have_samples || peak < AUDIO_WAVE_NOISE_GATE || level < 0.0f) level = 0.0f;
    if (level > 1.0f) level = 1.0f;
    draw_level(render_buf, level);

    /* Green = capturing, red = microphone open failed. */
    if (audio_wave_is_running())
        gfx_fill_rect(render_buf, SCREEN_W - 17, 16,
                      SCREEN_W - 10, 23, 0, 220, 100);
    else
        gfx_fill_rect(render_buf, SCREEN_W - 17, 16,
                      SCREEN_W - 10, 23, 220, 40, 40);
}

const page_ops_t audio_page =
{
    .name = "audio waveform",
    .reset = page_audio_reset,
    .update = page_audio_update,
    .render = page_audio_render,
    .flags = PAGE_FLAG_USES_MIC | PAGE_FLAG_USES_PITCH,
    .render_interval_ms = 33,
};
