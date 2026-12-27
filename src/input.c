#include <rtthread.h>
#include <rtdevice.h>
#include "board.h"
#include "input.h"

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

#define KEY_DEBOUNCE_POLLS      3

struct key_state
{
    rt_base_t pin;
    int active_high;
    int raw;
    int stable;
    int debounce;
    int last_stable;
};

static struct key_state key1;
static struct key_state key2;
static input_state_t input_state;
static rt_bool_t touch_active;

static int key_raw_pressed(const struct key_state *key)
{
    int level = rt_pin_read(key->pin);
    return key->active_high ? (level == PIN_HIGH) : (level == PIN_LOW);
}

static void key_init(struct key_state *key, rt_base_t pin, int active_high)
{
    rt_memset(key, 0, sizeof(*key));
    key->pin = pin;
    key->active_high = active_high;
    key->raw = key_raw_pressed(key);
    key->stable = key->raw;
    key->last_stable = key->stable;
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

void input_init(void)
{
    key_init(&key1, BSP_KEY1_PIN, BSP_KEY1_ACTIVE_HIGH);
    key_init(&key2, BSP_KEY2_PIN, BSP_KEY2_ACTIVE_HIGH);
    rt_memset(&input_state, 0, sizeof(input_state));
    touch_active = RT_FALSE;

    if (ft6146_mt_init() == RT_EOK)
    {
        rt_kprintf("FT6146 touch ready (1 point)\n");
    }
    else
    {
        rt_kprintf("FT6146 init failed, touch disabled\n");
    }
}

const input_state_t *input_poll(void)
{
    int count = 0;

    /* Avoid idle I2C polling: the FT6146 can NACK when no touch is active. */
    if (ft6146_mt_irq_take() || rt_pin_read(TOUCH_IRQ_PIN) == PIN_LOW)
    {
        touch_active = RT_TRUE;
    }
    if (touch_active)
    {
        count = ft6146_mt_read(input_state.touch);
        if (count == 0)
        {
            touch_active = RT_FALSE;
        }
        else if (count < 0)
        {
            /* The SDK I2C driver already resets the bus; retry next poll. */
            count = 0;
        }
    }

    key_update(&key1);
    key_update(&key2);
    input_state.touch_count = count;
    input_state.key1_pressed = key1.stable && !key1.last_stable;
    input_state.key2_pressed = key2.stable && !key2.last_stable;
    input_state.key1_down = key1.stable ? RT_TRUE : RT_FALSE;
    input_state.key2_down = key2.stable ? RT_TRUE : RT_FALSE;
    key1.last_stable = key1.stable;
    key2.last_stable = key2.stable;
    return &input_state;
}
