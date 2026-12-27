/* Voice-controlled Tetris: C#3 rotate, E3 left, G#3 right, B3 soft drop. */
#include <rtthread.h>
#include <math.h>
#include "bf0_hal.h"
#include "drv_epic.h"
#include "audio_wave.h"
#include "audio_tuner.h"
#include "mem_section.h"
#include "tetris_game.h"

#define TETRIS_SCREEN_W          390
#define TETRIS_SCREEN_H          450
#define TETRIS_COLS              10
#define TETRIS_ROWS              20
#define TETRIS_CELL              18
#define TETRIS_BOARD_X           105
#define TETRIS_BOARD_Y           32
#define TETRIS_BOARD_W           (TETRIS_COLS * TETRIS_CELL)
#define TETRIS_BOARD_H           (TETRIS_ROWS * TETRIS_CELL)
#define TETRIS_NOTE_ROTATE       49  /* C#3: 138.59 Hz */
#define TETRIS_NOTE_LEFT         52  /* E3: 164.81 Hz */
#define TETRIS_NOTE_RIGHT        56  /* G#3: 207.65 Hz */
#define TETRIS_NOTE_DOWN         59  /* B3: 246.94 Hz */
#define TETRIS_VOICE_POLL_MS     80
#define TETRIS_VOICE_MIN_CENTS   45.0f
#define TETRIS_VOICE_MIN_RMS     260.0f
#define TETRIS_MOVE_REPEAT_MS    260
#define TETRIS_ROTATE_REPEAT_MS  300
#define TETRIS_DROP_REPEAT_MS    170
#define TETRIS_SOUND_SAMPLES     256
#define TETRIS_BOARD_PIXELS      (TETRIS_BOARD_W * TETRIS_BOARD_H)

L2_NON_RET_BSS_SECT_BEGIN(tetris_board_sect)
L2_NON_RET_BSS_SECT(tetris_board_sect,
                    ALIGN(64) static uint16_t board_fb[TETRIS_BOARD_PIXELS]);
L2_NON_RET_BSS_SECT_END

static rt_bool_t board_dirty = RT_TRUE;

static uint8_t board[TETRIS_ROWS][TETRIS_COLS];
static int current_type;
static int next_type;
static int current_x;
static int current_y;
static int current_rotation;
static uint32_t score;
static uint32_t lines_cleared;
static uint32_t random_state;
static uint32_t restart_count;
static rt_bool_t game_over;
static rt_tick_t last_update_ms;
static rt_tick_t last_gravity_ms;
static rt_tick_t last_voice_poll_ms;
static rt_tick_t last_voice_command_ms;
static int last_voice_note;
static int16_t voice_pcm[TETRIS_SOUND_SAMPLES];

/* Four rows per mask, four columns per row; the top row is the high nibble. */
static const uint16_t tetromino_masks[7] =
{
    0x0F00, /* I */
    0x6600, /* O */
    0x7200, /* T */
    0x7100, /* L */
    0x7400, /* J */
    0x6300, /* S */
    0x3600, /* Z */
};

static const uint8_t piece_colors[7][3] =
{
    {30, 210, 220}, /* I: cyan */
    {240, 205, 45}, /* O: yellow */
    {166, 75, 210}, /* T: purple */
    {240, 135, 35}, /* L: orange */
    {55, 105, 220}, /* J: blue */
    {65, 195, 85},  /* S: green */
    {225, 65, 70},  /* Z: red */
};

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
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, /* I */
    {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}, /* J */
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, /* K */
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* L */
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, /* M */
    {0x11,0x19,0x15,0x13,0x11,0x11,0x11}, /* N */
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, /* O */
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* P */
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, /* Q */
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* R */
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, /* S */
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* T */
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, /* U */
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* V */
    {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, /* W */
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* X */
    {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, /* Y */
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* Z */
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, /* - */
    {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}, /* # */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* space */
};

static void fill_rect(drv_epic_render_buf *render_buf,
                      int x0, int y0, int x1, int y1,
                      uint8_t r, uint8_t g, uint8_t b)
{
    drv_epic_operation *o;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= TETRIS_SCREEN_W) x1 = TETRIS_SCREEN_W - 1;
    if (y1 >= TETRIS_SCREEN_H) y1 = TETRIS_SCREEN_H - 1;
    if (x1 < x0 || y1 < y0) return;

    o = drv_epic_alloc_op(render_buf);
    RT_ASSERT(o != RT_NULL);
    o->op = DRV_EPIC_DRAW_FILL;
    o->clip_area.x0 = x0;
    o->clip_area.y0 = y0;
    o->clip_area.x1 = x1;
    o->clip_area.y1 = y1;
    HAL_EPIC_LayerConfigInit(&o->mask);
    o->desc.fill.r = r;
    o->desc.fill.g = g;
    o->desc.fill.b = b;
    o->desc.fill.opa = 255;
    drv_epic_commit_op(o);
}

static const uint8_t *glyph_for(char c)
{
    if (c >= '0' && c <= '9') return font5x7[c - '0'];
    if (c >= 'A' && c <= 'Z') return font5x7[10 + c - 'A'];
    if (c == '-') return font5x7[36];
    if (c == '#') return font5x7[37];
    return font5x7[38];
}

static void draw_text(drv_epic_render_buf *render_buf, const char *text,
                      int center_x, int y, int scale,
                      uint8_t r, uint8_t g, uint8_t b)
{
    int count = 0;
    int x;
    int index;

    while (text[count]) count++;
    x = center_x - (count * 6 - 1) * scale / 2;
    for (index = 0; index < count; index++)
    {
        const uint8_t *glyph = glyph_for(text[index]);
        int row;

        for (row = 0; row < 7; row++)
        {
            int col = 0;

            while (col < 5)
            {
                int end;

                if (!(glyph[row] & (1u << (4 - col))))
                {
                    col++;
                    continue;
                }
                end = col + 1;
                while (end < 5 && (glyph[row] & (1u << (4 - end)))) end++;
                fill_rect(render_buf, x + col * scale, y + row * scale,
                          x + end * scale - 1, y + (row + 1) * scale - 1,
                          r, g, b);
                col = end;
            }
        }
        x += 6 * scale;
    }
}

static void uint_to_text(uint32_t value, char *out)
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
    for (i = 0; i < count; i++) out[i] = reverse[count - 1 - i];
    out[count] = '\0';
}

static int random_piece(void)
{
    random_state = random_state * 1664525u + 1013904223u;
    return (int)((random_state >> 16) % 7u);
}

static uint16_t piece_mask(int type, int rotation)
{
    uint16_t mask = tetromino_masks[type];
    int turn;

    if (type == 1) return mask; /* O does not change under rotation. */
    for (turn = 0; turn < rotation; turn++)
    {
        uint16_t rotated = 0;
        int row;
        int col;

        for (row = 0; row < 4; row++)
        {
            for (col = 0; col < 4; col++)
            {
                if (mask & (1u << ((3 - row) * 4 + col)))
                {
                    int dst_row = col;
                    int dst_col = 3 - row;
                    rotated |= 1u << ((3 - dst_row) * 4 + dst_col);
                }
            }
        }
        mask = rotated;
    }
    return mask;
}

static rt_bool_t piece_collides(int type, int rotation, int x, int y)
{
    uint16_t mask = piece_mask(type, rotation);
    int row;
    int col;

    for (row = 0; row < 4; row++)
    {
        uint8_t bits = (mask >> ((3 - row) * 4)) & 0x0F;

        for (col = 0; col < 4; col++)
        {
            int bx;
            int by;

            if (!(bits & (1u << col))) continue;
            bx = x + col;
            by = y + row;
            if (bx < 0 || bx >= TETRIS_COLS || by >= TETRIS_ROWS)
                return RT_TRUE;
            if (by >= 0 && board[by][bx]) return RT_TRUE;
        }
    }
    return RT_FALSE;
}

static rt_bool_t try_move(int dx, int dy)
{
    if (game_over || piece_collides(current_type, current_rotation,
                                    current_x + dx, current_y + dy))
        return RT_FALSE;
    current_x += dx;
    current_y += dy;
    board_dirty = RT_TRUE;
    return RT_TRUE;
}

static void try_rotate(void)
{
    static const int8_t kicks[][2] =
    {
        {0, 0}, {-1, 0}, {1, 0}, {-2, 0}, {2, 0}, {0, -1},
    };
    int new_rotation = (current_rotation + 1) & 3;
    int i;

    if (game_over) return;
    for (i = 0; i < (int)(sizeof(kicks) / sizeof(kicks[0])); i++)
    {
        int new_x = current_x + kicks[i][0];
        int new_y = current_y + kicks[i][1];

        if (!piece_collides(current_type, new_rotation, new_x, new_y))
        {
            current_rotation = new_rotation;
            current_x = new_x;
            current_y = new_y;
            board_dirty = RT_TRUE;
            return;
        }
    }
}

static uint32_t gravity_interval(void)
{
    uint32_t level = lines_cleared / 10u;
    uint32_t interval = 700u - (level > 10u ? 600u : level * 60u);

    return interval;
}

static void clear_full_lines(void)
{
    int cleared = 0;
    int row;

    for (row = TETRIS_ROWS - 1; row >= 0; row--)
    {
        int col;
        rt_bool_t full = RT_TRUE;

        for (col = 0; col < TETRIS_COLS; col++)
        {
            if (!board[row][col])
            {
                full = RT_FALSE;
                break;
            }
        }
        if (full)
        {
            int move;

            for (move = row; move > 0; move--)
            {
                rt_memcpy(board[move], board[move - 1], TETRIS_COLS);
            }
            rt_memset(board[0], 0, TETRIS_COLS);
            cleared++;
            row++;
        }
    }

    if (cleared)
    {
        static const uint16_t points[5] = {0, 100, 300, 500, 800};
        uint32_t level = lines_cleared / 10u + 1u;

        score += points[cleared] * level;
        lines_cleared += cleared;
        rt_kprintf("tetris: cleared=%d lines=%u score=%u\n", cleared,
                   (unsigned int)lines_cleared, (unsigned int)score);
    }
}

static void spawn_piece(void)
{
    current_type = next_type;
    next_type = random_piece();
    current_x = 3;
    current_y = 0;
    current_rotation = 0;
    board_dirty = RT_TRUE;
    last_gravity_ms = rt_tick_get_millisecond();
    if (piece_collides(current_type, current_rotation, current_x, current_y))
    {
        game_over = RT_TRUE;
        rt_kprintf("tetris: game over, score=%u\n", (unsigned int)score);
    }
}

static void lock_piece(void)
{
    uint16_t mask = piece_mask(current_type, current_rotation);
    int row;
    int col;

    for (row = 0; row < 4; row++)
    {
        uint8_t bits = (mask >> ((3 - row) * 4)) & 0x0F;

        for (col = 0; col < 4; col++)
        {
            int bx = current_x + col;
            int by = current_y + row;

            if ((bits & (1u << col)) && by >= 0 && by < TETRIS_ROWS
                    && bx >= 0 && bx < TETRIS_COLS)
            {
                board[by][bx] = (uint8_t)(current_type + 1);
            }
        }
    }
    clear_full_lines();
    spawn_piece();
}

void tetris_game_reset(void)
{
    restart_count++;
    random_state = rt_tick_get_millisecond()
                   ^ (restart_count * 0x9E3779B9u) ^ 0xA51372C9u;
    rt_memset(board, 0, sizeof(board));
    score = 0;
    lines_cleared = 0;
    game_over = RT_FALSE;
    last_voice_note = -1;
    last_voice_poll_ms = 0;
    last_voice_command_ms = 0;
    next_type = random_piece();
    spawn_piece();
    last_update_ms = rt_tick_get_millisecond();
}

static rt_bool_t voice_has_sound(void)
{
    int32_t sum = 0;
    uint64_t sum_sq = 0;
    int i;

    if (!audio_wave_get_recent(voice_pcm, TETRIS_SOUND_SAMPLES)) return RT_FALSE;
    for (i = 0; i < TETRIS_SOUND_SAMPLES; i++) sum += voice_pcm[i];
    sum /= TETRIS_SOUND_SAMPLES;
    for (i = 0; i < TETRIS_SOUND_SAMPLES; i++)
    {
        int32_t centered = (int32_t)voice_pcm[i] - sum;
        sum_sq += (uint64_t)(centered * centered);
    }
    return sqrtf((float)sum_sq / TETRIS_SOUND_SAMPLES) >= TETRIS_VOICE_MIN_RMS;
}

static void run_voice_command(int note)
{
    if (game_over) return;
    if (note == TETRIS_NOTE_ROTATE)
    {
        try_rotate();
    }
    else if (note == TETRIS_NOTE_LEFT)
    {
        try_move(-1, 0);
    }
    else if (note == TETRIS_NOTE_RIGHT)
    {
        try_move(1, 0);
    }
    else if (note == TETRIS_NOTE_DOWN)
    {
        if (try_move(0, 1)) score++;
        else lock_piece();
    }
}

static void process_voice(rt_tick_t now)
{
    const audio_tuner_result_t *tuner;
    int note;
    int repeat;

    if (now - last_voice_poll_ms < TETRIS_VOICE_POLL_MS) return;
    last_voice_poll_ms = now;
    tuner = audio_tuner_get();
    if (!tuner->valid || fabsf(tuner->cents) > TETRIS_VOICE_MIN_CENTS
            || !voice_has_sound())
    {
        last_voice_note = -1;
        return;
    }

    note = tuner->midi_note;
    if (note != TETRIS_NOTE_ROTATE && note != TETRIS_NOTE_LEFT
            && note != TETRIS_NOTE_RIGHT && note != TETRIS_NOTE_DOWN)
    {
        last_voice_note = note;
        return;
    }

    if (note == TETRIS_NOTE_DOWN) repeat = TETRIS_DROP_REPEAT_MS;
    else if (note == TETRIS_NOTE_ROTATE) repeat = TETRIS_ROTATE_REPEAT_MS;
    else repeat = TETRIS_MOVE_REPEAT_MS;
    if (note != last_voice_note || now - last_voice_command_ms >= repeat)
    {
        run_voice_command(note);
        last_voice_command_ms = now;
    }
    last_voice_note = note;
}

void tetris_game_update(void)
{
    rt_tick_t now = rt_tick_get_millisecond();

    if (now == last_update_ms) return;
    last_update_ms = now;
    process_voice(now);
    if (!game_over && now - last_gravity_ms >= gravity_interval())
    {
        last_gravity_ms = now;
        if (!try_move(0, 1)) lock_piece();
    }
}

static void draw_block(drv_epic_render_buf *render_buf, int x, int y,
                       int size, int type)
{
    uint8_t r = piece_colors[type][0];
    uint8_t g = piece_colors[type][1];
    uint8_t b = piece_colors[type][2];
    uint8_t hr = r + 35 < 255 ? r + 35 : 255;
    uint8_t hg = g + 35 < 255 ? g + 35 : 255;
    uint8_t hb = b + 35 < 255 ? b + 35 : 255;

    fill_rect(render_buf, x + 1, y + 1, x + size - 2, y + size - 2, r, g, b);
    fill_rect(render_buf, x + 2, y + 2, x + size - 3, y + 3, hr, hg, hb);
}

static void draw_piece(drv_epic_render_buf *render_buf, int type, int rotation,
                       int origin_x, int origin_y, int cell)
{
    uint16_t mask = piece_mask(type, rotation);
    int row;
    int col;

    for (row = 0; row < 4; row++)
    {
        uint8_t bits = (mask >> ((3 - row) * 4)) & 0x0F;

        for (col = 0; col < 4; col++)
        {
            if (bits & (1u << col))
            {
                draw_block(render_buf, origin_x + col * cell,
                           origin_y + row * cell, cell, type);
            }
        }
    }
}

static uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((uint16_t)(r & 0xF8) << 8)
                      | ((uint16_t)(g & 0xFC) << 3) | (b >> 3));
}

static void cpu_fill_rect(int x0, int y0, int x1, int y1, uint16_t color)
{
    int x;
    int y;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= TETRIS_BOARD_W) x1 = TETRIS_BOARD_W - 1;
    if (y1 >= TETRIS_BOARD_H) y1 = TETRIS_BOARD_H - 1;
    for (y = y0; y <= y1; y++)
    {
        for (x = x0; x <= x1; x++) board_fb[y * TETRIS_BOARD_W + x] = color;
    }
}

static void cpu_draw_block(int x, int y, int type)
{
    uint8_t r = piece_colors[type][0];
    uint8_t g = piece_colors[type][1];
    uint8_t b = piece_colors[type][2];
    uint8_t hr = r + 35 < 255 ? r + 35 : 255;
    uint8_t hg = g + 35 < 255 ? g + 35 : 255;
    uint8_t hb = b + 35 < 255 ? b + 35 : 255;

    cpu_fill_rect(x + 1, y + 1, x + TETRIS_CELL - 2, y + TETRIS_CELL - 2,
                  rgb565(r, g, b));
    cpu_fill_rect(x + 2, y + 2, x + TETRIS_CELL - 3, y + 3,
                  rgb565(hr, hg, hb));
}

static void rasterize_board(void)
{
    uint16_t mask = piece_mask(current_type, current_rotation);
    int row;
    int col;

    cpu_fill_rect(0, 0, TETRIS_BOARD_W - 1, TETRIS_BOARD_H - 1,
                  rgb565(15, 27, 39));
    for (col = 0; col <= TETRIS_COLS; col++)
    {
        cpu_fill_rect(col * TETRIS_CELL, 0, col * TETRIS_CELL,
                      TETRIS_BOARD_H - 1, rgb565(31, 47, 61));
    }
    for (row = 0; row <= TETRIS_ROWS; row++)
    {
        cpu_fill_rect(0, row * TETRIS_CELL, TETRIS_BOARD_W - 1,
                      row * TETRIS_CELL, rgb565(31, 47, 61));
    }
    for (row = 0; row < TETRIS_ROWS; row++)
    {
        for (col = 0; col < TETRIS_COLS; col++)
        {
            if (board[row][col])
            {
                cpu_draw_block(col * TETRIS_CELL, row * TETRIS_CELL,
                               board[row][col] - 1);
            }
        }
    }
    if (!game_over)
    {
        for (row = 0; row < 4; row++)
        {
            uint8_t bits = (mask >> ((3 - row) * 4)) & 0x0F;

            for (col = 0; col < 4; col++)
            {
                if (bits & (1u << col))
                {
                    cpu_draw_block((current_x + col) * TETRIS_CELL,
                                   (current_y + row) * TETRIS_CELL, current_type);
                }
            }
        }
    }
}

static void add_board_image(drv_epic_render_buf *render_buf)
{
    drv_epic_operation *o = drv_epic_alloc_op(render_buf);
    EPIC_LayerConfigTypeDef *img;

    RT_ASSERT(o != RT_NULL);
    o->op = DRV_EPIC_DRAW_IMAGE;
    o->clip_area.x0 = TETRIS_BOARD_X;
    o->clip_area.y0 = TETRIS_BOARD_Y;
    o->clip_area.x1 = TETRIS_BOARD_X + TETRIS_BOARD_W - 1;
    o->clip_area.y1 = TETRIS_BOARD_Y + TETRIS_BOARD_H - 1;
    HAL_EPIC_LayerConfigInit(&o->mask);
    o->desc.blend.use_dest_as_bg = EPIC_BLEND_MODE_NORMAL;

    img = &o->desc.blend.layer;
    HAL_EPIC_LayerConfigInit(img);
    img->data = (uint8_t *)board_fb;
    img->color_mode = EPIC_COLOR_RGB565;
    img->width = TETRIS_BOARD_W;
    img->height = TETRIS_BOARD_H;
    img->total_width = TETRIS_BOARD_W;
    img->x_offset = TETRIS_BOARD_X;
    img->y_offset = TETRIS_BOARD_Y;
    img->data_size = sizeof(board_fb);
    img->color_en = false;
    img->alpha = 255;
    img->ax_mode = ALPHA_BLEND_RGBCOLOR;
    img->transform_cfg.scale_x = EPIC_INPUT_SCALE_NONE;
    img->transform_cfg.scale_y = EPIC_INPUT_SCALE_NONE;
    drv_epic_commit_op(o);
}

static void draw_board(drv_epic_render_buf *render_buf)
{
    if (board_dirty)
    {
        rasterize_board();
        SCB_CleanDCache();
        board_dirty = RT_FALSE;
    }

    fill_rect(render_buf, TETRIS_BOARD_X - 4, TETRIS_BOARD_Y - 4,
              TETRIS_BOARD_X + TETRIS_BOARD_W + 3,
              TETRIS_BOARD_Y + TETRIS_BOARD_H + 3, 100, 125, 145);
    fill_rect(render_buf, TETRIS_BOARD_X - 2, TETRIS_BOARD_Y - 2,
              TETRIS_BOARD_X + TETRIS_BOARD_W + 1,
              TETRIS_BOARD_Y + TETRIS_BOARD_H + 1, 15, 27, 39);
    add_board_image(render_buf);
}

static void draw_side_panels(drv_epic_render_buf *render_buf)
{
    char text[12];
    rt_bool_t rotate_active = last_voice_note == TETRIS_NOTE_ROTATE;
    rt_bool_t left_active = last_voice_note == TETRIS_NOTE_LEFT;
    rt_bool_t right_active = last_voice_note == TETRIS_NOTE_RIGHT;
    rt_bool_t down_active = last_voice_note == TETRIS_NOTE_DOWN;

    draw_text(render_buf, "SCORE", 52, 45, 2, 160, 195, 215);
    uint_to_text(score, text);
    draw_text(render_buf, text, 52, 67, 2, 255, 255, 255);
    draw_text(render_buf, "LINES", 52, 110, 2, 160, 195, 215);
    uint_to_text(lines_cleared, text);
    draw_text(render_buf, text, 52, 132, 2, 255, 255, 255);

    draw_text(render_buf, "NEXT", 337, 45, 2, 160, 195, 215);
    draw_piece(render_buf, next_type, 0, 313, 70, 12);

    draw_text(render_buf, "E3", 52, 190, 3,
              left_active ? 80 : 200, left_active ? 255 : 200,
              left_active ? 110 : 200);
    draw_text(render_buf, "LEFT", 52, 218, 2, 160, 195, 215);
    draw_text(render_buf, "C#3", 52, 270, 3,
              rotate_active ? 80 : 200, rotate_active ? 255 : 200,
              rotate_active ? 110 : 200);
    draw_text(render_buf, "ROTATE", 52, 298, 2, 160, 195, 215);
    draw_text(render_buf, "G#3", 337, 190, 3,
              right_active ? 80 : 200, right_active ? 255 : 200,
              right_active ? 110 : 200);
    draw_text(render_buf, "RIGHT", 337, 218, 2, 160, 195, 215);
    draw_text(render_buf, "B3 DOWN", 195, 410, 3,
              down_active ? 80 : 200, down_active ? 255 : 200,
              down_active ? 110 : 200);
}

void tetris_game_render(drv_epic_render_buf *render_buf)
{
    char text[12];

    fill_rect(render_buf, 0, 0, TETRIS_SCREEN_W - 1, TETRIS_SCREEN_H - 1,
              10, 18, 29);
    draw_board(render_buf);
    draw_side_panels(render_buf);
    if (game_over)
    {
        fill_rect(render_buf, TETRIS_BOARD_X + 2, TETRIS_BOARD_Y + 115,
                  TETRIS_BOARD_X + TETRIS_BOARD_W - 3,
                  TETRIS_BOARD_Y + 250, 15, 27, 39);
        draw_text(render_buf, "GAME OVER", 195, TETRIS_BOARD_Y + 130,
                  3, 255, 110, 100);
        uint_to_text(score, text);
        draw_text(render_buf, text, 195, TETRIS_BOARD_Y + 170,
                  3, 255, 255, 255);
        draw_text(render_buf, "KEY2 RETRY", 195, TETRIS_BOARD_Y + 215,
                  2, 180, 220, 225);
    }
}
