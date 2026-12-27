/* Small RGB888 text/indicator layer for the tuner, rasterized only on updates. */
#include <rtthread.h>
#include <math.h>
#include "mem_section.h"
#include "tuner_gfx.h"

L2_NON_RET_BSS_SECT_BEGIN(tuner_gfx_sect)
L2_NON_RET_BSS_SECT(tuner_gfx_sect, ALIGN(64) static uint8_t tuner_fb[TUNER_GFX_BYTES]);
L2_NON_RET_BSS_SECT_END

static const uint8_t font5x7[][7] =
{
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0 */
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1 */
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, /* 2 */
    {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, /* 3 */
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4 */
    {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 5 */
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, /* 6 */
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7 */
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8 */
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 9 */
    {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, /* A */
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* B */
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, /* C */
    {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, /* D */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, /* E */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* F */
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, /* G */
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* H */
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* Z */
    {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}, /* # */
    {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, /* + */
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, /* - */
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}, /* . */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* space */
};

static const uint8_t *glyph_for(char c)
{
    if (c >= '0' && c <= '9') return font5x7[c - '0'];
    if (c >= 'A' && c <= 'H') return font5x7[10 + c - 'A'];
    switch (c)
    {
    case 'Z': return font5x7[18];
    case '#': return font5x7[19];
    case '+': return font5x7[20];
    case '-': return font5x7[21];
    case '.': return font5x7[22];
    default:  return font5x7[23];
    }
}

static void fill_rect(int x0, int y0, int x1, int y1,
                      uint8_t r, uint8_t g, uint8_t b)
{
    int x;
    int y;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= TUNER_GFX_WIDTH) x1 = TUNER_GFX_WIDTH - 1;
    if (y1 >= TUNER_GFX_HEIGHT) y1 = TUNER_GFX_HEIGHT - 1;
    for (y = y0; y <= y1; y++)
    {
        for (x = x0; x <= x1; x++)
        {
            uint8_t *pixel = tuner_fb + (y * TUNER_GFX_WIDTH + x) * 3;
            pixel[0] = r;
            pixel[1] = g;
            pixel[2] = b;
        }
    }
}

static void draw_char(char c, int x, int y, int scale,
                      uint8_t r, uint8_t g, uint8_t b)
{
    const uint8_t *glyph = glyph_for(c);
    int row;
    int col;

    for (row = 0; row < 7; row++)
    {
        for (col = 0; col < 5; col++)
        {
            if (glyph[row] & (1u << (4 - col)))
            {
                fill_rect(x + col * scale, y + row * scale,
                          x + (col + 1) * scale - 1,
                          y + (row + 1) * scale - 1, r, g, b);
            }
        }
    }
}

static int draw_string(const char *text, int x, int y, int scale,
                       uint8_t r, uint8_t g, uint8_t b)
{
    while (*text)
    {
        draw_char(*text++, x, y, scale, r, g, b);
        x += 6 * scale;
    }
    return x;
}

static int text_width(const char *text, int scale)
{
    int count = 0;

    while (text[count]) count++;
    return count > 0 ? (count * 6 - 1) * scale : 0;
}

static int draw_centered_string(const char *text, int y, int scale,
                                uint8_t r, uint8_t g, uint8_t b)
{
    int x = (TUNER_GFX_WIDTH - text_width(text, scale)) / 2;

    return draw_string(text, x, y, scale, r, g, b);
}

static int uint_to_text(uint32_t value, char *out)
{
    char reverse[10];
    int count = 0;
    int i;

    do
    {
        reverse[count++] = (char)('0' + value % 10u);
        value /= 10u;
    }
    while (value && count < (int)sizeof(reverse));
    for (i = 0; i < count; i++)
    {
        out[i] = reverse[count - 1 - i];
    }
    out[count] = '\0';
    return count;
}

static void draw_direction(float cents, int x, int y,
                           uint8_t r, uint8_t g, uint8_t b)
{
    int row;

    if (cents > AUDIO_TUNER_IN_TUNE_CENTS)
    {
        /* Sharp: compact upward arrow for the first row. */
        for (row = 0; row < 5; row++)
        {
            fill_rect(x - row * 2, y + row * 2,
                      x + row * 2, y + 1 + row * 2, r, g, b);
        }
        fill_rect(x - 2, y + 9, x + 2, y + 19, r, g, b);
    }
    else if (cents < -AUDIO_TUNER_IN_TUNE_CENTS)
    {
        /* Flat: compact downward arrow for the first row. */
        for (row = 0; row < 5; row++)
        {
            fill_rect(x - (4 - row) * 2, y + 10 + row * 2,
                      x + (4 - row) * 2, y + 11 + row * 2, r, g, b);
        }
        fill_rect(x - 2, y, x + 2, y + 10, r, g, b);
    }
    else
    {
        /* In tune: compact green check mark. */
        fill_rect(x - 8, y + 12, x - 5, y + 15, r, g, b);
        fill_rect(x - 5, y + 15, x - 2, y + 18, r, g, b);
        fill_rect(x - 2, y + 12, x + 1, y + 15, r, g, b);
        fill_rect(x + 1, y + 9, x + 4, y + 12, r, g, b);
        fill_rect(x + 4, y + 6, x + 7, y + 9, r, g, b);
    }
}

void tuner_gfx_update(const audio_tuner_result_t *result)
{
    char cents_text[8];
    char frequency_text[8];
    char note_text[4];
    uint8_t r = 100;
    uint8_t g = 130;
    uint8_t b = 130;
    int length;
    int cents_width;
    int group_width;
    int x;

    rt_memset(tuner_fb, 0, TUNER_GFX_BYTES);
    if (result == RT_NULL || !result->valid)
    {
        draw_centered_string("--", 2, 3, r, g, b);
        draw_centered_string("--", 34, 5, r, g, b);
        draw_centered_string("---HZ", 74, 3, r, g, b);
        return;
    }

    if (fabsf(result->cents) <= AUDIO_TUNER_IN_TUNE_CENTS)
    {
        r = 0; g = 240; b = 130;
    }
    else if (result->cents > 0.0f)
    {
        r = 255; g = 130; b = 20;
    }
    else
    {
        r = 20; g = 170; b = 255;
    }

    /* Row 1: signed cents and direction arrow, centered as one group. */
    cents_text[0] = result->cents >= 0.0f ? '+' : '-';
    length = uint_to_text((uint32_t)lroundf(fabsf(result->cents)), cents_text + 1);
    cents_text[length + 1] = '\0';
    cents_width = text_width(cents_text, 3);
    group_width = cents_width + 10 + 17;
    x = (TUNER_GFX_WIDTH - group_width) / 2;
    draw_string(cents_text, x, 2, 3, r, g, b);
    draw_direction(result->cents, x + cents_width + 10 + 8, 2, r, g, b);

    /* Row 2: large note name and octave. */
    length = 0;
    while (result->note[length] && length < 2)
    {
        note_text[length] = result->note[length];
        length++;
    }
    if (result->octave >= 0 && result->octave <= 9)
    {
        note_text[length++] = (char)('0' + result->octave);
    }
    note_text[length] = '\0';

    draw_centered_string(note_text, 34, 5, r, g, b);

    /* Row 3: measured frequency in Hz. */
    length = uint_to_text((uint32_t)lroundf(result->frequency), frequency_text);
    frequency_text[length++] = 'H';
    frequency_text[length++] = 'Z';
    frequency_text[length] = '\0';
    draw_centered_string(frequency_text, 74, 3, 160, 200, 200);
}

const uint8_t *tuner_gfx_frame(void)
{
    return tuner_fb;
}
