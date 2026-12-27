#include <rtthread.h>
#include "audio_wave.h"
#include "audio_tuner.h"
#include "cpu_usage_profiler.h"
#include "gfx_common.h"
#include "gpu_screen.h"
#include "input.h"
#include "page_manager.h"
#include "page_doge.h"
#include "page_dancer.h"
#include "page_audio.h"
#include "flappy_game.h"
#include "tetris_game.h"

#define TOUCH_POLL_MS            10
#define RENDER_MIN_INTERVAL_MS   20
#define TUNER_ANALYSIS_INTERVAL_MS 100
#define PERF_PRINT_PERIOD_MS     1000

static const page_ops_t *const pages[] =
{
    &doge_page,
    &dancer_page,
    &audio_page,
    &flappy_page,
    &tetris_page,
};

#define PAGE_COUNT              (sizeof(pages) / sizeof(pages[0]))

static unsigned int current_page_index;
static const page_ops_t *current_page;
static rt_bool_t render_dirty;
static rt_tick_t last_render_ms;
static rt_tick_t last_tuner_analysis_ms;
static rt_tick_t perf_last_ms;
static uint32_t perf_frames;

static void switch_page(unsigned int new_index)
{
    const page_ops_t *old_page = current_page;

    if (new_index == current_page_index) return;

    /* Preserve the outgoing page, then render the incoming page at defaults. */
    gpu_screen_render_to(GPU_SCREEN_CURRENT, old_page);
    if (old_page->flags & PAGE_FLAG_USES_MIC) audio_wave_stop();

    current_page_index = new_index;
    current_page = pages[current_page_index];
    audio_wave_reset();
    audio_tuner_reset();
    current_page->reset();
    gpu_screen_render_to(GPU_SCREEN_NEXT, current_page);
    gpu_screen_slide();

    last_render_ms = rt_tick_get_millisecond();
    last_tuner_analysis_ms = 0;
    render_dirty = RT_FALSE;
    if (current_page->flags & PAGE_FLAG_USES_MIC) audio_wave_start();
    rt_kprintf("image: %s (slide done, state reset)\n", current_page->name);
}

void page_manager_init(void)
{
    current_page_index = 0;
    current_page = pages[0];
    current_page->reset();
    gpu_screen_show(current_page);
    last_render_ms = rt_tick_get_millisecond();
    last_tuner_analysis_ms = 0;
    perf_last_ms = last_render_ms;
    perf_frames = 0;
    render_dirty = RT_FALSE;
}

static void print_performance(rt_tick_t now)
{
    uint32_t elapsed;
    uint32_t fps_x10;
    float cpu;

    if (now - perf_last_ms < PERF_PRINT_PERIOD_MS) return;
    elapsed = now - perf_last_ms;
    fps_x10 = (perf_frames * 10000u + elapsed / 2u) / elapsed;
    cpu = cpu_get_usage();
    if (cpu < 0.0f)
    {
        rt_kprintf("perf: fps=%u.%u cpu=--\n",
                   (unsigned int)(fps_x10 / 10u), (unsigned int)(fps_x10 % 10u));
    }
    else
    {
        uint32_t cpu_x10 = (uint32_t)(cpu * 10.0f + 0.5f);
        rt_kprintf("perf: fps=%u.%u cpu=%u.%u%%\n",
                   (unsigned int)(fps_x10 / 10u), (unsigned int)(fps_x10 % 10u),
                   (unsigned int)(cpu_x10 / 10u), (unsigned int)(cpu_x10 % 10u));
    }
    perf_frames = 0;
    perf_last_ms = now;
}

void page_manager_run(void)
{
    while (1)
    {
        const input_state_t *input = input_poll();
        rt_tick_t now = rt_tick_get_millisecond();

        if (input->key1_pressed)
        {
            switch_page((current_page_index + 1u) % PAGE_COUNT);
            rt_thread_mdelay(TOUCH_POLL_MS);
            continue;
        }

        if ((current_page->flags & PAGE_FLAG_USES_PITCH)
                && now - last_tuner_analysis_ms >= TUNER_ANALYSIS_INTERVAL_MS)
        {
            last_tuner_analysis_ms = now;
            audio_tuner_update();
            render_dirty = RT_TRUE;
        }

        if (current_page->update(input, now)) render_dirty = RT_TRUE;
        if (current_page->render_interval_ms > 0
                && now - last_render_ms >= current_page->render_interval_ms)
        {
            render_dirty = RT_TRUE;
        }

        if (render_dirty && now - last_render_ms >= RENDER_MIN_INTERVAL_MS)
        {
            /* Throttle from frame start so render time is not added to interval. */
            last_render_ms = now;
            gpu_screen_show(current_page);
            perf_frames++;
            render_dirty = RT_FALSE;
        }

        print_performance(rt_tick_get_millisecond());
        rt_thread_mdelay(TOUCH_POLL_MS);
    }
}
