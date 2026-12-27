/* Pitch-controlled Flappy-style game. All graphics are EPIC GPU operations. */
#include <rtthread.h>
#include <math.h>
#include "bf0_hal.h"
#include "drv_epic.h"
#include "audio_wave.h"
#include "audio_tuner.h"
#include "flappy_game.h"

#define GAME_SCREEN_W             390
#define GAME_SCREEN_H             450
#define GAME_GROUND_Y             420
#define GAME_BIRD_X               72
#define GAME_BIRD_W               40
#define GAME_BIRD_H               28
#define GAME_BIRD_HALF_HIT_W      14
#define GAME_BIRD_HALF_HIT_H      10
#define GAME_BIRD_READY_Y         190.0f
#define GAME_MIN_FREQUENCY        110.0f
#define GAME_MAX_FREQUENCY        880.0f
#define GAME_GRAVITY              820.0f
#define GAME_SOUND_SAMPLES        256
#define GAME_SILENCE_HOLD_MS      120
#define GAME_PIPE_COUNT           3
#define GAME_PIPE_WIDTH           58
#define GAME_PIPE_CAP_H           26
#define GAME_PIPE_SPACING         195.0f
#define GAME_PIPE_START_X         420.0f
#define GAME_INITIAL_GAP          150

enum game_state
{
    GAME_READY = 0,
    GAME_RUNNING,
    GAME_OVER,
};

struct game_pipe
{
    float x;
    int gap_center;
    int gap_height;
    rt_bool_t scored;
};

static enum game_state game_state;
static struct game_pipe pipes[GAME_PIPE_COUNT];
static float bird_y;
static float bird_velocity;
static float pipe_speed;
static uint32_t game_score;
static uint32_t random_state;
static uint32_t game_restart_count;
static rt_tick_t last_update_ms;
static float noise_rms;
static int silence_ms;
static rt_bool_t sound_active;
static int16_t sound_pcm[GAME_SOUND_SAMPLES];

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
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* space */
};

static const char *const bird_sprite[GAME_BIRD_H / 2] =
{
    ".......KKKKKK.......",
    ".....KKyyyyyyKK.....",
    "...KKyyyyyyyyyyKK...",
    "..KyyyyyyyyyyKKKKK..",
    ".KyyyyyyyyyyyKWWWWK.",
    ".KyyyyyyyyyyKWWWWBWK",
    "KyyyyyyyyyyyKWWWWBWK",
    "KyyyyyyyyyyyKWWWWWWK",
    "KYyyyyyyyyyyyKKKKKOO",
    "KYyyyyyyyyyyyKOOOOOO",
    ".KYyyyyyyyyyyKRRRRR.",
    "..KYyyyyyyyyKRRRRK..",
    "...KKyyyyyyKKKKKK...",
    ".....KKKKKKKK.......",
};

/* Large white wing with a dark outline, drawn over the left side of the body. */
static const char *const wing_sprite[6] =
{
    "...KKKK.",
    "..KCCCCK",
    ".KCCCCCK",
    "KCCCCCK.",
    "KCCCCK..",
    ".KKKK...",
};

static void game_fill_rect(drv_epic_render_buf *render_buf,
                           int x0, int y0, int x1, int y1,
                           uint8_t r, uint8_t g, uint8_t b)
{
    drv_epic_operation *o;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= GAME_SCREEN_W) x1 = GAME_SCREEN_W - 1;
    if (y1 >= GAME_SCREEN_H) y1 = GAME_SCREEN_H - 1;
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
    return font5x7[37];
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
                game_fill_rect(render_buf,
                               x + col * scale, y + row * scale,
                               x + end * scale - 1, y + (row + 1) * scale - 1,
                               r, g, b);
                col = end;
            }
        }
        x += 6 * scale;
    }
}

static int score_text(uint32_t value, char *out)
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
    return count;
}

static int random_gap_center(void)
{
    random_state = random_state * 1664525u + 1013904223u;
    return 135 + (int)((random_state >> 16) % 145u);
}

static void reset_pipe(int index, float x)
{
    pipes[index].x = x;
    pipes[index].gap_center = random_gap_center();
    pipes[index].gap_height = GAME_INITIAL_GAP;
    pipes[index].scored = RT_FALSE;
}

void flappy_game_reset(void)
{
    int i;

    game_state = GAME_READY;
    bird_y = GAME_BIRD_READY_Y;
    bird_velocity = 0.0f;
    pipe_speed = 105.0f;
    game_score = 0;
    game_restart_count++;
    random_state = rt_tick_get_millisecond()
                   ^ (game_restart_count * 0x9E3779B9u) ^ 0x35A17B29u;
    noise_rms = 120.0f;
    silence_ms = GAME_SILENCE_HOLD_MS;
    sound_active = RT_FALSE;
    last_update_ms = rt_tick_get_millisecond();
    for (i = 0; i < GAME_PIPE_COUNT; i++)
    {
        reset_pipe(i, GAME_PIPE_START_X + i * GAME_PIPE_SPACING);
    }
}

static float pitch_to_bird_y(float frequency)
{
    float position;
    float top = 48.0f;
    float bottom = GAME_GROUND_Y - 25.0f;

    if (frequency < GAME_MIN_FREQUENCY) frequency = GAME_MIN_FREQUENCY;
    if (frequency > GAME_MAX_FREQUENCY) frequency = GAME_MAX_FREQUENCY;
    position = logf(frequency / GAME_MIN_FREQUENCY) / logf(8.0f);
    return bottom - position * (bottom - top);
}

static void update_sound(int elapsed_ms)
{
    const audio_tuner_result_t *tuner = audio_tuner_get();
    int32_t sum = 0;
    uint64_t sum_sq = 0;
    float rms = 0.0f;
    float threshold;
    rt_bool_t loud_enough = RT_FALSE;
    int i;

    if (audio_wave_get_recent(sound_pcm, GAME_SOUND_SAMPLES))
    {
        for (i = 0; i < GAME_SOUND_SAMPLES; i++) sum += sound_pcm[i];
        sum /= GAME_SOUND_SAMPLES;
        for (i = 0; i < GAME_SOUND_SAMPLES; i++)
        {
            int32_t centered = (int32_t)sound_pcm[i] - sum;
            sum_sq += (uint64_t)(centered * centered);
        }
        rms = sqrtf((float)sum_sq / GAME_SOUND_SAMPLES);
    }

    threshold = noise_rms * 2.0f + 80.0f;
    if (threshold < 260.0f) threshold = 260.0f;
    if (threshold > 1000.0f) threshold = 1000.0f;
    if (rms >= threshold)
    {
        loud_enough = RT_TRUE;
        silence_ms = 0;
    }
    else
    {
        silence_ms += elapsed_ms;
        noise_rms += (rms - noise_rms) * 0.025f;
    }
    sound_active = (loud_enough || silence_ms < GAME_SILENCE_HOLD_MS)
                   && tuner->valid && tuner->frequency >= 65.0f;
}

static void recycle_pipe(int index)
{
    int i;
    float rightmost = pipes[0].x;
    int gap = GAME_INITIAL_GAP - (int)game_score * 2;

    for (i = 1; i < GAME_PIPE_COUNT; i++)
    {
        if (pipes[i].x > rightmost) rightmost = pipes[i].x;
    }
    if (gap < 120) gap = 120;
    reset_pipe(index, rightmost + GAME_PIPE_SPACING);
    pipes[index].gap_height = gap;
}

static void set_game_over(void)
{
    if (game_state != GAME_OVER)
    {
        game_state = GAME_OVER;
        rt_kprintf("game: over, score=%u\n", (unsigned int)game_score);
    }
}

static void update_running(int elapsed_ms)
{
    float dt = elapsed_ms * 0.001f;
    const audio_tuner_result_t *tuner = audio_tuner_get();
    int bird_left = GAME_BIRD_X + GAME_BIRD_W / 2 - GAME_BIRD_HALF_HIT_W;
    int bird_right = GAME_BIRD_X + GAME_BIRD_W / 2 + GAME_BIRD_HALF_HIT_W;
    int i;

    if (sound_active && tuner->valid)
    {
        float target_y = pitch_to_bird_y(tuner->frequency);
        float blend = elapsed_ms * 0.010f;

        if (blend > 0.35f) blend = 0.35f;
        bird_y += (target_y - bird_y) * blend;
        bird_velocity = 0.0f;
    }
    else
    {
        bird_velocity += GAME_GRAVITY * dt;
        bird_y += bird_velocity * dt;
    }
    if (bird_y < 20.0f)
    {
        bird_y = 20.0f;
        bird_velocity = 0.0f;
    }

    pipe_speed = 105.0f + game_score * 3.0f;
    if (pipe_speed > 180.0f) pipe_speed = 180.0f;
    for (i = 0; i < GAME_PIPE_COUNT; i++)
    {
        int pipe_x;
        int gap_top;
        int gap_bottom;
        int bird_top;
        int bird_bottom;

        pipes[i].x -= pipe_speed * dt;
        if (pipes[i].x + GAME_PIPE_WIDTH < 0.0f)
        {
            recycle_pipe(i);
        }
        if (!pipes[i].scored && pipes[i].x + GAME_PIPE_WIDTH < GAME_BIRD_X)
        {
            pipes[i].scored = RT_TRUE;
            game_score++;
            rt_kprintf("game: score=%u\n", (unsigned int)game_score);
        }

        pipe_x = (int)pipes[i].x;
        gap_top = pipes[i].gap_center - pipes[i].gap_height / 2;
        gap_bottom = pipes[i].gap_center + pipes[i].gap_height / 2;
        bird_top = (int)bird_y - GAME_BIRD_HALF_HIT_H;
        bird_bottom = (int)bird_y + GAME_BIRD_HALF_HIT_H;
        if (bird_right >= pipe_x && bird_left <= pipe_x + GAME_PIPE_WIDTH
                && (bird_top <= gap_top || bird_bottom >= gap_bottom))
        {
            set_game_over();
        }
    }

    if ((int)bird_y + GAME_BIRD_HALF_HIT_H >= GAME_GROUND_Y)
    {
        bird_y = GAME_GROUND_Y - GAME_BIRD_HALF_HIT_H;
        set_game_over();
    }
}

void flappy_game_update(void)
{
    rt_tick_t now = rt_tick_get_millisecond();
    int elapsed = (int)(now - last_update_ms);

    if (elapsed <= 0) return;
    if (elapsed > 50) elapsed = 50;
    last_update_ms = now;
    update_sound(elapsed);

    if (game_state == GAME_READY)
    {
        bird_y = GAME_BIRD_READY_Y + sinf(now * 0.005f) * 4.0f;
        if (sound_active)
        {
            game_state = GAME_RUNNING;
            bird_velocity = 0.0f;
            rt_kprintf("game: started, pitch controls height\n");
        }
    }
    else if (game_state == GAME_RUNNING)
    {
        update_running(elapsed);
    }
}

static void draw_cloud(drv_epic_render_buf *render_buf, int x, int y)
{
    game_fill_rect(render_buf, x + 12, y, x + 42, y + 10, 215, 242, 245);
    game_fill_rect(render_buf, x + 24, y - 10, x + 34, y + 5, 215, 242, 245);
    game_fill_rect(render_buf, x, y + 10, x + 58, y + 20, 215, 242, 245);
}

static void draw_pipe_body(drv_epic_render_buf *render_buf,
                           int x, int y0, int y1)
{
    game_fill_rect(render_buf, x + 3, y0, x + GAME_PIPE_WIDTH - 4, y1,
                   35, 105, 37);
    game_fill_rect(render_buf, x + 6, y0, x + GAME_PIPE_WIDTH - 8, y1,
                   83, 185, 55);
    game_fill_rect(render_buf, x + 9, y0, x + 14, y1, 174, 237, 105);
    game_fill_rect(render_buf, x + 15, y0, x + 21, y1, 127, 218, 77);
    game_fill_rect(render_buf, x + GAME_PIPE_WIDTH - 16, y0,
                   x + GAME_PIPE_WIDTH - 11, y1, 48, 139, 43);
}

static void draw_pipe_cap(drv_epic_render_buf *render_buf,
                          int x, int y0, int y1)
{
    game_fill_rect(render_buf, x, y0, x + GAME_PIPE_WIDTH - 1, y1,
                   35, 105, 37);
    game_fill_rect(render_buf, x + 3, y0 + 3,
                   x + GAME_PIPE_WIDTH - 4, y1 - 3, 83, 185, 55);
    game_fill_rect(render_buf, x + 7, y0 + 4, x + 14, y1 - 4,
                   174, 237, 105);
    game_fill_rect(render_buf, x + 15, y0 + 4, x + 22, y1 - 4,
                   127, 218, 77);
    game_fill_rect(render_buf, x + GAME_PIPE_WIDTH - 13, y0 + 4,
                   x + GAME_PIPE_WIDTH - 8, y1 - 4, 48, 139, 43);
    game_fill_rect(render_buf, x + 3, y0 + 2,
                   x + GAME_PIPE_WIDTH - 4, y0 + 4, 144, 220, 86);
}

static void draw_pipe(drv_epic_render_buf *render_buf, const struct game_pipe *pipe)
{
    int x = (int)pipe->x;
    int gap_top = pipe->gap_center - pipe->gap_height / 2;
    int gap_bottom = pipe->gap_center + pipe->gap_height / 2;

    if (x >= GAME_SCREEN_W || x + GAME_PIPE_WIDTH < 0) return;
    draw_pipe_body(render_buf, x, 0, gap_top - GAME_PIPE_CAP_H);
    draw_pipe_cap(render_buf, x, gap_top - GAME_PIPE_CAP_H, gap_top);
    draw_pipe_cap(render_buf, x, gap_bottom, gap_bottom + GAME_PIPE_CAP_H);
    draw_pipe_body(render_buf, x, gap_bottom + GAME_PIPE_CAP_H, GAME_GROUND_Y);
}

static void bird_color(char code, uint8_t *r, uint8_t *g, uint8_t *b)
{
    switch (code)
    {
    case 'K': *r = 62; *g = 61; *b = 38; break;
    case 'y': *r = 255; *g = 222; *b = 60; break;
    case 'Y': *r = 237; *g = 177; *b = 30; break;
    case 'C': *r = 250; *g = 250; *b = 235; break;
    case 'W': *r = 255; *g = 255; *b = 245; break;
    case 'B': *r = 20; *g = 25; *b = 25; break;
    case 'O': *r = 246; *g = 133; *b = 32; break;
    case 'R': *r = 211; *g = 61; *b = 43; break;
    default: *r = 0; *g = 0; *b = 0; break;
    }
}

static void draw_pixel_sprite(drv_epic_render_buf *render_buf,
                              const char *const *sprite, int rows, int max_cols,
                              int x, int y)
{
    int row;

    for (row = 0; row < rows; row++)
    {
        const char *line = sprite[row];
        int col = 0;

        while (col < max_cols && line[col])
        {
            char code = line[col];
            int end = col + 1;
            uint8_t r;
            uint8_t g;
            uint8_t b;

            if (code == '.')
            {
                col++;
                continue;
            }
            while (end < max_cols && line[end] == code) end++;
            bird_color(code, &r, &g, &b);
            game_fill_rect(render_buf,
                           x + col * 2, y + row * 2,
                           x + end * 2 - 1, y + row * 2 + 1, r, g, b);
            col = end;
        }
    }
}

static void draw_bird(drv_epic_render_buf *render_buf)
{
    int top = (int)bird_y - GAME_BIRD_H / 2;
    int wing_offset = 10;

    if (game_state != GAME_OVER)
    {
        uint32_t frame_ms = game_state == GAME_READY ? 160u : 90u;
        uint32_t phase = (rt_tick_get_millisecond() / frame_ms) & 3u;

        if (phase == 0) wing_offset = 4;
        if (phase == 2) wing_offset = 16;
    }

    draw_pixel_sprite(render_buf, bird_sprite, GAME_BIRD_H / 2,
                      GAME_BIRD_W / 2, GAME_BIRD_X, top);
    /* The wing extends four pixels beyond the body and travels 12 pixels. */
    draw_pixel_sprite(render_buf, wing_sprite, 6, 8,
                      GAME_BIRD_X - 4, top + wing_offset);
}

static void draw_ground(drv_epic_render_buf *render_buf)
{
    int x;

    game_fill_rect(render_buf, 0, GAME_GROUND_Y,
                   GAME_SCREEN_W - 1, GAME_SCREEN_H - 1, 222, 216, 149);
    game_fill_rect(render_buf, 0, GAME_GROUND_Y,
                   GAME_SCREEN_W - 1, GAME_GROUND_Y + 3, 77, 112, 45);
    game_fill_rect(render_buf, 0, GAME_GROUND_Y + 4,
                   GAME_SCREEN_W - 1, GAME_GROUND_Y + 11, 143, 201, 75);
    game_fill_rect(render_buf, 0, GAME_GROUND_Y + 12,
                   GAME_SCREEN_W - 1, GAME_GROUND_Y + 15, 230, 239, 154);
    for (x = 0; x < GAME_SCREEN_W; x += 24)
    {
        game_fill_rect(render_buf, x, GAME_GROUND_Y + 16,
                       x + 11, GAME_GROUND_Y + 19, 202, 194, 124);
    }
}

void flappy_game_render(drv_epic_render_buf *render_buf)
{
    char text[12];
    int i;

    game_fill_rect(render_buf, 0, 0, GAME_SCREEN_W - 1, GAME_SCREEN_H - 1,
                   82, 192, 220);
    draw_cloud(render_buf, 30, 90);
    draw_cloud(render_buf, 280, 150);
    for (i = 0; i < GAME_PIPE_COUNT; i++) draw_pipe(render_buf, &pipes[i]);
    draw_ground(render_buf);
    draw_bird(render_buf);

    if (game_state == GAME_READY)
    {
        draw_text(render_buf, "SING TO FLY", GAME_SCREEN_W / 2 + 2, 10,
                  3, 45, 85, 90);
        draw_text(render_buf, "SING TO FLY", GAME_SCREEN_W / 2, 8,
                  3, 255, 238, 110);
        draw_text(render_buf, "110-880 HZ", GAME_SCREEN_W / 2, 38,
                  2, 255, 255, 255);
    }
    else if (game_state == GAME_RUNNING)
    {
        score_text(game_score, text);
        draw_text(render_buf, text, GAME_SCREEN_W / 2 + 2, 8,
                  5, 55, 80, 75);
        draw_text(render_buf, text, GAME_SCREEN_W / 2, 6,
                  5, 255, 255, 255);
    }
    else
    {
        draw_text(render_buf, "GAME OVER", GAME_SCREEN_W / 2 + 2, 62,
                  4, 70, 75, 65);
        draw_text(render_buf, "GAME OVER", GAME_SCREEN_W / 2, 60,
                  4, 255, 235, 110);
        score_text(game_score, text);
        draw_text(render_buf, text, GAME_SCREEN_W / 2 + 2, 112,
                  5, 55, 80, 75);
        draw_text(render_buf, text, GAME_SCREEN_W / 2, 110,
                  5, 255, 255, 255);
        draw_text(render_buf, "KEY2 RETRY", GAME_SCREEN_W / 2, 160,
                  2, 255, 255, 255);
    }

    /* A small live audio indicator: green while pitch is controlling flight. */
    game_fill_rect(render_buf, GAME_SCREEN_W - 18, 12,
                   GAME_SCREEN_W - 11, 19,
                   sound_active ? 40 : 180, sound_active ? 230 : 180,
                   sound_active ? 90 : 180);
}
