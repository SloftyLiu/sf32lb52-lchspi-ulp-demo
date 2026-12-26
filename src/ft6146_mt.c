/*
 * Minimal FT6146 two-point polling reader for sf32lb52-lchspi-ulp.
 *
 * The panel is on I2C1 (SDA=PA33, SCL=PA37), INT=PA41, RESET=PA09, addr=0x38.
 * The SDK ft6146 driver reads the same 14-byte report (0x01..0x0E) but throws
 * away all points except the last one and has no finger id in touch_message.
 *
 * Keep these macros in sync with the screen/panel orientation:
 *   TOUCH_MT_SWAP_XY, TOUCH_MT_FLIP_X, TOUCH_MT_FLIP_Y
 * If the picture follows the finger in the wrong direction, flip the matching
 * axis here.
 */
#include <rtthread.h>
#include <rtdevice.h>
#include "board.h"
#include "drv_io.h"
#include "ft6146_mt.h"

#define FT6146_I2C_ADDR         (0x38)
#define FT6146_REG_TOUCH_DATA   (0x01)
#define FT6146_REPORT_LEN       (2 + 6 * FT6146_MT_MAX_POINTS)

#ifndef TOUCH_DEVICE_NAME
#define TOUCH_DEVICE_NAME       "i2c1"
#endif

#ifndef TOUCH_MT_SWAP_XY
#define TOUCH_MT_SWAP_XY        0
#endif
#ifndef TOUCH_MT_FLIP_X
#define TOUCH_MT_FLIP_X         0
#endif
#ifndef TOUCH_MT_FLIP_Y
#define TOUCH_MT_FLIP_Y         0
#endif
#ifndef TOUCH_MT_X_MAX
#define TOUCH_MT_X_MAX          390
#endif
#ifndef TOUCH_MT_Y_MAX
#define TOUCH_MT_Y_MAX          450
#endif

/* Print raw touch reports while debugging the panel. */
#ifndef FT6146_MT_DEBUG
#define FT6146_MT_DEBUG         0
#endif

#ifndef TOUCH_IRQ_PIN
#define TOUCH_IRQ_PIN           41
#endif

static struct rt_i2c_bus_device *mt_bus = RT_NULL;
/* Finger id currently assigned to each output slot (-1 = unused). */
static int8_t mt_slot_id[FT6146_MT_MAX_POINTS] = { -1, -1 };
static volatile int mt_irq_flag;

static void mt_irq_handler(void *arg)
{
    (void)arg;
    mt_irq_flag = 1;
}

int ft6146_mt_irq_take(void)
{
    int pending = mt_irq_flag;

    mt_irq_flag = 0;
    return pending;
}

static rt_err_t mt_read_regs(rt_uint8_t reg, rt_uint8_t *buf, rt_uint16_t len)
{
    struct rt_i2c_msg msgs[2];

    msgs[0].addr  = FT6146_I2C_ADDR;
    msgs[0].flags = RT_I2C_WR;
    msgs[0].buf   = &reg;
    msgs[0].len   = 1;

    msgs[1].addr  = FT6146_I2C_ADDR;
    msgs[1].flags = RT_I2C_RD;
    msgs[1].buf   = buf;
    msgs[1].len   = len;

    if (rt_i2c_transfer(mt_bus, msgs, 2) == 2)
    {
        return RT_EOK;
    }

    return -RT_ERROR;
}

static void mt_map_coords(rt_uint16_t *x, rt_uint16_t *y)
{
    rt_uint16_t max_x = TOUCH_MT_X_MAX;
    rt_uint16_t max_y = TOUCH_MT_Y_MAX;
    rt_uint16_t px = *x;
    rt_uint16_t py = *y;

#if TOUCH_MT_SWAP_XY
    {
        rt_uint16_t t = px;
        px = py;
        py = t;
        t = max_x;
        max_x = max_y;
        max_y = t;
    }
#endif

#if TOUCH_MT_FLIP_X
    px = (px < max_x) ? (rt_uint16_t)(max_x - 1 - px) : 0;
#endif

#if TOUCH_MT_FLIP_Y
    py = (py < max_y) ? (rt_uint16_t)(max_y - 1 - py) : 0;
#endif

    if (px >= max_x)
    {
        px = max_x - 1;
    }
    if (py >= max_y)
    {
        py = max_y - 1;
    }

    *x = px;
    *y = py;
}

rt_err_t ft6146_mt_init(void)
{
    rt_device_t dev;
    struct rt_i2c_configuration cfg;
    rt_uint8_t report[FT6146_REPORT_LEN];

    dev = rt_device_find(TOUCH_DEVICE_NAME);
    if (dev == RT_NULL)
    {
        rt_kprintf("ft6146_mt: bus %s not found\n", TOUCH_DEVICE_NAME);
        return -RT_ERROR;
    }

    mt_bus = (struct rt_i2c_bus_device *)dev;
    if (rt_device_open(dev, RT_DEVICE_FLAG_RDWR | RT_DEVICE_FLAG_INT_TX | RT_DEVICE_FLAG_INT_RX) != RT_EOK)
    {
        mt_bus = RT_NULL;
        return -RT_ERROR;
    }

    rt_memset(&cfg, 0, sizeof(cfg));
    cfg.mode = 0;
    cfg.addr = 0;
    cfg.timeout = 500;
    cfg.max_hz = 400000;
    rt_i2c_configure(mt_bus, &cfg);

    /* Power up and reset the controller the same way the SDK driver does. */
    BSP_TP_PowerUp();

    /*
     * The Huangshan board has no external pull-ups on the touch I2C/INT
     * lines. The generic ULP board pinmux leaves them PIN_NOPULL, which
     * makes 400 kHz I2C reads occasionally NACK. Use the internal pull-ups
     * (the open-vela Huangshan bring-up does the same).
     */
    HAL_PIN_Set(PAD_PA33, I2C1_SDA, PIN_PULLUP, 1);
    HAL_PIN_Set(PAD_PA37, I2C1_SCL, PIN_PULLUP, 1);

    BSP_TP_Reset(0);
    rt_thread_mdelay(10);
    BSP_TP_Reset(1);
    rt_thread_mdelay(100);

    /* Make sure the controller answers on I2C before we start polling it. */
    rt_memset(report, 0, sizeof(report));
    if (mt_read_regs(FT6146_REG_TOUCH_DATA, report, sizeof(report)) != RT_EOK)
    {
        rt_kprintf("ft6146_mt: i2c read failed\n");
        return -RT_ERROR;
    }

    {
        rt_uint8_t id_h = 0, id_l = 0, fw = 0, vendor = 0;

        mt_read_regs(0xA3, &id_h, 1);
        mt_read_regs(0x9F, &id_l, 1);
        mt_read_regs(0xA6, &fw, 1);
        mt_read_regs(0xA8, &vendor, 1);
        rt_kprintf("ft6146_mt: id=0x%02x%02x fw=0x%02x vendor=0x%02x\n",
                   id_h, id_l, fw, vendor);
    }

    /*
     * Do not poll the FT6146 continuously while nobody is touching it:
     * the chip does not always ACK I2C during its internal scan/update,
     * which produces "i2c_errcode=4" (ACK failure) and a bus reset.
     * Use the INT pin to start reading only when a touch begins, then poll
     * until all fingers are released.
     */
    mt_irq_flag = 0;
    rt_pin_mode(TOUCH_IRQ_PIN, PIN_MODE_INPUT_PULLUP);
    rt_pin_attach_irq(TOUCH_IRQ_PIN, PIN_IRQ_MODE_FALLING, mt_irq_handler, RT_NULL);
    rt_pin_irq_enable(TOUCH_IRQ_PIN, PIN_IRQ_ENABLE);

    return RT_EOK;
}

int ft6146_mt_read(struct ft6146_point points[FT6146_MT_MAX_POINTS])
{
    rt_uint8_t data[FT6146_REPORT_LEN];
    struct
    {
        rt_uint8_t id;
        rt_uint8_t ev;
        rt_uint16_t x;
        rt_uint16_t y;
    } raw[FT6146_MT_MAX_POINTS];
    rt_uint8_t touch_num;
    int raw_count = 0;
    int i;

    if (mt_bus == RT_NULL)
    {
        return -RT_ERROR;
    }

    rt_memset(data, 0, sizeof(data));
    if (mt_read_regs(FT6146_REG_TOUCH_DATA, data, sizeof(data)) != RT_EOK)
    {
#if FT6146_MT_DEBUG
        {
            static rt_tick_t last_err_ms;
            rt_tick_t now = rt_tick_get_millisecond();
            if ((now - last_err_ms) >= 500)
            {
                rt_kprintf("ft6146_mt: i2c read failed\n");
                last_err_ms = now;
            }
        }
#endif
        return -RT_ERROR;
    }

    for (i = 0; i < FT6146_MT_MAX_POINTS; i++)
    {
        points[i].x = 0;
        points[i].y = 0;
        points[i].id = (rt_uint8_t)i;
        points[i].active = 0;
    }

    /* Byte 0: device mode, byte 1: low nibble = number of valid points. */
    touch_num = data[1] & 0x0F;
    if (touch_num > FT6146_MT_MAX_POINTS)
    {
        touch_num = FT6146_MT_MAX_POINTS;
    }

    for (i = 0; i < touch_num; i++)
    {
        const rt_uint8_t *p = &data[2 + i * 6];
        rt_uint8_t event_flag = (p[0] >> 6) & 0x03;
        rt_uint8_t id = (p[2] >> 4) & 0x0F;
        rt_uint16_t x = (rt_uint16_t)(((rt_uint16_t)(p[0] & 0x0F) << 8) | p[1]);
        rt_uint16_t y = (rt_uint16_t)(((rt_uint16_t)(p[2] & 0x0F) << 8) | p[3]);

        /* event_flag: 0 = down, 1 = up, 2 = move */
        mt_map_coords(&x, &y);
        raw[raw_count].id = id;
        raw[raw_count].ev = event_flag;
        raw[raw_count].x = x;
        raw[raw_count].y = y;
        raw_count++;
    }

#if FT6146_MT_DEBUG
    {
        static rt_tick_t last_dbg_ms;
        static int last_raw_count = -1;
        rt_tick_t now = rt_tick_get_millisecond();

        if (raw_count != last_raw_count || (raw_count > 0 && (now - last_dbg_ms) >= 100))
        {
            rt_kprintf("ft6146_mt: n=%d", raw_count);
            for (i = 0; i < raw_count; i++)
            {
                rt_kprintf(" [id%d ev%d %d,%d]", raw[i].id, raw[i].ev, raw[i].x, raw[i].y);
            }
            rt_kprintf("\n");
            last_dbg_ms = now;
            last_raw_count = raw_count;
        }
    }
#endif

    /* Release slots whose finger id is no longer reported. */
    for (i = 0; i < FT6146_MT_MAX_POINTS; i++)
    {
        if (mt_slot_id[i] >= 0)
        {
            int found = 0;
            int j;

            for (j = 0; j < raw_count; j++)
            {
                if (raw[j].ev != 1 && raw[j].id == (rt_uint8_t)mt_slot_id[i])
                {
                    found = 1;
                    break;
                }
            }
            if (!found)
            {
                mt_slot_id[i] = -1;
            }
        }
    }

    /* Assign each reported point to the slot that already holds its id,
       otherwise to a free slot. Finger ids on FT6x36 are not guaranteed to
       be 0/1, so they must not be used directly as an array index. */
    for (i = 0; i < raw_count; i++)
    {
        int slot = -1;
        int j;

        if (raw[i].ev == 1)
        {
            continue;
        }

        for (j = 0; j < FT6146_MT_MAX_POINTS; j++)
        {
            if (mt_slot_id[j] == (int8_t)raw[i].id)
            {
                slot = j;
                break;
            }
        }
        if (slot < 0)
        {
            for (j = 0; j < FT6146_MT_MAX_POINTS; j++)
            {
                if (mt_slot_id[j] < 0)
                {
                    slot = j;
                    break;
                }
            }
        }
        if (slot < 0)
        {
            continue;
        }

        mt_slot_id[slot] = (int8_t)raw[i].id;
        points[slot].id = raw[i].id;
        points[slot].x = raw[i].x;
        points[slot].y = raw[i].y;
        points[slot].active = 1;
    }

    {
        int count = 0;
        for (i = 0; i < FT6146_MT_MAX_POINTS; i++)
        {
            if (points[i].active)
            {
                count++;
            }
        }
        return count;
    }
}
