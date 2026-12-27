#ifndef __GPU_SCREEN_H__
#define __GPU_SCREEN_H__

#include "page.h"

typedef enum
{
    GPU_SCREEN_CURRENT = 0,
    GPU_SCREEN_NEXT,
} gpu_screen_frame_t;

rt_err_t gpu_screen_init(void);
void gpu_screen_show(const page_ops_t *page);
void gpu_screen_render_to(gpu_screen_frame_t frame, const page_ops_t *page);
void gpu_screen_slide(void);

#endif /* __GPU_SCREEN_H__ */
