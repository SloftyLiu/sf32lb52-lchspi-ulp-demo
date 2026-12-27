/* Fundamental-frequency detection and equal-temperament tuner (A4 = 440 Hz). */
#include <rtthread.h>
#include <math.h>
#include "audio_wave.h"
#include "audio_tuner.h"

#define TUNER_WINDOW_SAMPLES       1024
#define TUNER_CORR_SAMPLES         512
#define TUNER_MIN_LAG              16
#define TUNER_MAX_LAG              246
#define TUNER_MIN_CORRELATION      0.55f
#define TUNER_MIN_RMS              250.0f
#define TUNER_RESULT_HOLD_MS       300
#define TUNER_LN2                  0.69314718056f
#define TUNER_LN2_OVER_12          0.05776226505f

static int16_t tuner_samples[TUNER_WINDOW_SAMPLES];
static float correlation[TUNER_MAX_LAG + 1];
static audio_tuner_result_t tuner_result;
static rt_tick_t last_valid_ms;

void audio_tuner_reset(void)
{
    rt_memset(&tuner_result, 0, sizeof(tuner_result));
    last_valid_ms = 0;
}

const audio_tuner_result_t *audio_tuner_get(void)
{
    return &tuner_result;
}

static rt_bool_t keep_recent_result(rt_tick_t now)
{
    if (tuner_result.valid
            && (now - last_valid_ms) <= TUNER_RESULT_HOLD_MS)
    {
        return RT_TRUE;
    }

    tuner_result.valid = RT_FALSE;
    tuner_result.confidence = 0.0f;
    return RT_FALSE;
}

static int detect_period(float *period, float *confidence)
{
    int lag;
    int best_lag = 0;
    int selected;
    float best_score = 0.0f;
    float threshold;
    uint64_t energy0 = 0;
    int i;

    for (i = 0; i < TUNER_CORR_SAMPLES; i++)
    {
        int32_t value = tuner_samples[i];
        energy0 += (uint64_t)(value * value);
    }
    if (energy0 == 0)
    {
        return 0;
    }

    for (lag = TUNER_MIN_LAG; lag <= TUNER_MAX_LAG; lag++)
    {
        int64_t cross = 0;
        uint64_t energy1 = 0;
        float denominator;

        for (i = 0; i < TUNER_CORR_SAMPLES; i++)
        {
            int32_t a = tuner_samples[i];
            int32_t b = tuner_samples[i + lag];

            cross += (int64_t)a * b;
            energy1 += (uint64_t)(b * b);
        }

        denominator = sqrtf((float)energy0 * (float)energy1);
        correlation[lag] = (cross > 0 && denominator > 0.0f)
                           ? (float)cross / denominator : 0.0f;
    }

    for (lag = TUNER_MIN_LAG + 1; lag < TUNER_MAX_LAG; lag++)
    {
        float score = correlation[lag];

        if (score >= correlation[lag - 1]
                && score > correlation[lag + 1]
                && score > best_score)
        {
            best_score = score;
            best_lag = lag;
        }
    }
    if (best_lag == 0 || best_score < TUNER_MIN_CORRELATION)
    {
        return 0;
    }

    /* Prefer the earliest strong peak to reduce octave-too-low errors. */
    threshold = best_score * 0.80f;
    if (threshold < TUNER_MIN_CORRELATION)
    {
        threshold = TUNER_MIN_CORRELATION;
    }
    selected = best_lag;
    for (lag = TUNER_MIN_LAG + 1; lag < TUNER_MAX_LAG; lag++)
    {
        float score = correlation[lag];

        if (score >= correlation[lag - 1]
                && score > correlation[lag + 1]
                && score >= threshold)
        {
            selected = lag;
            break;
        }
    }

    {
        float left = correlation[selected - 1];
        float center = correlation[selected];
        float right = correlation[selected + 1];
        float denominator = left - 2.0f * center + right;
        float delta = 0.0f;

        if (fabsf(denominator) > 0.000001f)
        {
            delta = 0.5f * (left - right) / denominator;
            if (delta > 0.5f) delta = 0.5f;
            if (delta < -0.5f) delta = -0.5f;
        }
        *period = (float)selected + delta;
        *confidence = correlation[selected];
    }

    return selected;
}

void audio_tuner_update(void)
{
    static const char *const note_names[12] =
    {
        "C", "C#", "D", "D#", "E", "F",
        "F#", "G", "G#", "A", "A#", "B"
    };
    rt_tick_t now = rt_tick_get_millisecond();
    int32_t sum = 0;
    uint64_t sum_sq = 0;
    float rms;
    float period;
    float confidence;
    float frequency;
    float note_position;
    int midi;
    int i;

    if (!audio_wave_get_recent(tuner_samples, TUNER_WINDOW_SAMPLES))
    {
        keep_recent_result(now);
        return;
    }

    for (i = 0; i < TUNER_WINDOW_SAMPLES; i++)
    {
        sum += tuner_samples[i];
    }
    sum /= TUNER_WINDOW_SAMPLES;

    for (i = 0; i < TUNER_WINDOW_SAMPLES; i++)
    {
        int32_t centered = (int32_t)tuner_samples[i] - sum;

        if (centered > 32767) centered = 32767;
        if (centered < -32768) centered = -32768;
        tuner_samples[i] = (int16_t)centered;
        sum_sq += (uint64_t)(centered * centered);
    }
    rms = sqrtf((float)sum_sq / TUNER_WINDOW_SAMPLES);
    if (rms < TUNER_MIN_RMS)
    {
        keep_recent_result(now);
        return;
    }

    if (!detect_period(&period, &confidence) || period <= 0.0f)
    {
        keep_recent_result(now);
        return;
    }

    frequency = AUDIO_WAVE_SAMPLE_RATE / period;
    if (frequency < 65.0f || frequency > 1000.0f)
    {
        keep_recent_result(now);
        return;
    }

    note_position = 69.0f + 12.0f * logf(frequency / 440.0f) / TUNER_LN2;
    midi = (int)lroundf(note_position);
    tuner_result.valid = RT_TRUE;
    tuner_result.frequency = frequency;
    tuner_result.midi_note = midi;
    tuner_result.octave = midi / 12 - 1;
    tuner_result.cents = (note_position - (float)midi) * 100.0f;
    tuner_result.target_frequency = 440.0f
                                    * expf((float)(midi - 69) * TUNER_LN2_OVER_12);
    tuner_result.confidence = confidence;
    for (i = 0; i < 3; i++)
    {
        char c = note_names[midi % 12][i];
        tuner_result.note[i] = c;
        if (c == '\0') break;
    }
    tuner_result.note[3] = '\0';
    last_valid_ms = now;
}
