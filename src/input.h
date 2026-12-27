#ifndef __INPUT_H__
#define __INPUT_H__

#include <rtthread.h>
#include "ft6146_mt.h"

typedef struct
{
    int touch_count;
    struct ft6146_point touch[FT6146_MT_MAX_POINTS];
    rt_bool_t key1_down;
    rt_bool_t key2_down;
    rt_bool_t key1_pressed;
    rt_bool_t key2_pressed;
} input_state_t;

void input_init(void);
const input_state_t *input_poll(void);

#endif /* __INPUT_H__ */
