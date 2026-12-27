#ifndef __PAGE_H__
#define __PAGE_H__

#include <rtthread.h>
#include "drv_epic.h"
#include "input.h"

#define PAGE_FLAG_USES_MIC      (1u << 0)
#define PAGE_FLAG_USES_PITCH    (1u << 1)

typedef struct
{
    const char *name;
    void (*reset)(void);
    rt_bool_t (*update)(const input_state_t *input, rt_tick_t now);
    void (*render)(drv_epic_render_buf *render_buf);
    uint16_t flags;
    uint16_t render_interval_ms;
} page_ops_t;

#endif /* __PAGE_H__ */
