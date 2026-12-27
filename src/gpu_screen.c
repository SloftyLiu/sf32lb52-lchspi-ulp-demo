#include <rtthread.h>
#include "board.h"
#include "bf0_hal.h"
#include "drv_epic.h"
#include "drv_lcd.h"
#include "mem_section.h"
#include "gfx_common.h"
#include "gpu_screen.h"

#define PAGE_SLIDE_DURATION_MS  300
#define RENDER_BUF_CF           RTGRAPHIC_PIXEL_FORMAT_RGB888

/* Full RGB888 frames live in PSRAM; EPIC composites them without CPU copies. */
L2_NON_RET_BSS_SECT_BEGIN(screen_fb_sect)
L2_NON_RET_BSS_SECT(screen_fb_sect, ALIGN(64) static uint8_t current_fb[SCREEN_FB_BYTES]);
L2_NON_RET_BSS_SECT(screen_fb_sect, ALIGN(64) static uint8_t next_fb[SCREEN_FB_BYTES]);
L2_NON_RET_BSS_SECT(screen_fb_sect, ALIGN(64) static uint8_t slide_fb[SCREEN_FB_BYTES]);
L2_NON_RET_BSS_SECT_END

extern rt_device_t open_lcd(uint8_t *pixel_align, uint16_t framebuffer_color_format);
extern void lcd_flush(rt_device_t dev, const EPIC_LayerConfigTypeDef *dst, uint32_t last);
extern void wait_lcd_flush_done(void);

static rt_device_t lcd_dev;
static struct rt_semaphore render_done_sema;
static const EPIC_AreaTypeDef screen_area =
{
    .x0 = 0, .y0 = 0, .x1 = SCREEN_W - 1, .y1 = SCREEN_H - 1,
};

static void render_buf_done_cb(drv_epic_render_list_t rl,
                               EPIC_LayerConfigTypeDef *p_dst,
                               void *usr_data, uint32_t last)
{
    (void)rl;
    (void)p_dst;
    (void)usr_data;
    (void)last;
    rt_sem_release(&render_done_sema);
}

static void submit_and_wait(drv_epic_render_list_t rl)
{
    EPIC_MsgTypeDef msg;
    rt_err_t err;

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
    fb_layer.data_size = SCREEN_FB_BYTES;
    lcd_flush(lcd_dev, &fb_layer, 1);
    wait_lcd_flush_done();
}

rt_err_t gpu_screen_init(void)
{
    uint8_t pixel_align = 1;

    lcd_dev = open_lcd(&pixel_align, RENDER_BUF_CF);
    if (lcd_dev == RT_NULL)
    {
        rt_kprintf("lcd open failed\n");
        return -RT_ERROR;
    }

    drv_gpu_open();
    /* Strip buffers are unused, but the render-list manager still needs init. */
    drv_epic_setup_render_buffer(current_fb, current_fb + SCREEN_FB_BYTES / 2,
                                 SCREEN_FB_BYTES / 2);
    rt_sem_init(&render_done_sema, "rl_done", 0, RT_IPC_FLAG_FIFO);
    return RT_EOK;
}

void gpu_screen_render_to(gpu_screen_frame_t frame, const page_ops_t *page)
{
    drv_epic_render_buf render_buf;
    drv_epic_render_list_t rl;
    EPIC_AreaTypeDef ow_area;

    render_buf.cf = EPIC_COLOR_RGB888;
    render_buf.data = frame == GPU_SCREEN_NEXT ? next_fb : current_fb;
    render_buf.area = screen_area;
    rl = drv_epic_alloc_render_list(&render_buf, &ow_area);
    RT_ASSERT(rl != RT_NULL);
    (void)ow_area;

    gfx_fill_rect(&render_buf, 0, 0, SCREEN_W - 1, SCREEN_H - 1, 0, 0, 0);
    page->render(&render_buf);
    submit_and_wait(rl);
}

void gpu_screen_show(const page_ops_t *page)
{
    gpu_screen_render_to(GPU_SCREEN_CURRENT, page);
    display_frame(current_fb);
}

static void render_slide_frame(int offset)
{
    drv_epic_render_buf render_buf;
    drv_epic_render_list_t rl;
    EPIC_AreaTypeDef ow_area;

    render_buf.cf = EPIC_COLOR_RGB888;
    render_buf.data = slide_fb;
    render_buf.area = screen_area;
    rl = drv_epic_alloc_render_list(&render_buf, &ow_area);
    RT_ASSERT(rl != RT_NULL);
    (void)ow_area;

    if (offset < SCREEN_W)
    {
        gfx_add_image(&render_buf, current_fb, EPIC_COLOR_RGB888,
                      SCREEN_W, SCREEN_H, SCREEN_W, -offset, 0,
                      SCREEN_FB_BYTES, &screen_area);
    }
    if (offset > 0)
    {
        gfx_add_image(&render_buf, next_fb, EPIC_COLOR_RGB888,
                      SCREEN_W, SCREEN_H, SCREEN_W, SCREEN_W - offset, 0,
                      SCREEN_FB_BYTES, &screen_area);
    }
    submit_and_wait(rl);
}

void gpu_screen_slide(void)
{
    int last_offset = -1;
    rt_tick_t start_ms = rt_tick_get_millisecond();

    while (last_offset < SCREEN_W)
    {
        rt_tick_t elapsed = rt_tick_get_millisecond() - start_ms;
        int offset;

        if (elapsed >= PAGE_SLIDE_DURATION_MS)
            offset = SCREEN_W;
        else
            offset = (int)(elapsed * SCREEN_W / PAGE_SLIDE_DURATION_MS);

        if (offset != last_offset)
        {
            render_slide_frame(offset);
            display_frame(slide_fb);
            last_offset = offset;
        }
        else
        {
            rt_thread_mdelay(2);
        }
    }

    /* Keep the normal renderer's framebuffer synchronized with the LCD. */
    rt_memcpy(current_fb, next_fb, SCREEN_FB_BYTES);
}
