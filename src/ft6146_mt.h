#ifndef __FT6146_MT_H__
#define __FT6146_MT_H__

#include <rtthread.h>
#include <stdint.h>

#define FT6146_MT_MAX_POINTS 2

struct ft6146_point
{
    uint16_t x;
    uint16_t y;
    uint8_t id;
    uint8_t active;
};

/*
 * Bring up the FT6146 in multi-touch polling mode.
 *
 * This bypasses the SDK "touch" rt_device because drv_touch.c only exposes a
 * single point without a finger id. The FT6146 itself reports up to two points.
 */
rt_err_t ft6146_mt_init(void);

/*
 * Take (and clear) the pending falling-edge interrupt flag from the
 * FT6146 INT pin.
 */
int ft6146_mt_irq_take(void);

/*
 * Poll the controller and fill points[FT6146_MT_MAX_POINTS].
 * Slots are indexed by finger id (0/1); inactive fingers have active == 0.
 *
 * Returns the number of active points, or a negative error code.
 */
int ft6146_mt_read(struct ft6146_point points[FT6146_MT_MAX_POINTS]);

#endif /* __FT6146_MT_H__ */
