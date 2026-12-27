/*
 * Mono microphone capture for the audio waveform page.
 * The audio callback only copies PCM into a small lock-free ring buffer.
 */
#include <rtthread.h>
#include "bf0_hal.h"
#include "audio_server.h"
#include "audio_wave.h"

#define AUDIO_WAVE_BITS_PER_SAMPLE   16
#define AUDIO_WAVE_CHANNELS          1
#define AUDIO_WAVE_WRITE_CACHE_SIZE  4096
#define AUDIO_WAVE_READ_CACHE_SIZE   2048
#define AUDIO_WAVE_SNAPSHOT_RETRIES  4

static int16_t pcm_ring[AUDIO_WAVE_RING_SAMPLES];
static volatile uint32_t ring_write_pos;
static volatile uint32_t ring_total_samples;
/* Even = stable, odd = the callback is modifying the ring. */
static volatile uint32_t ring_sequence;
static audio_client_t record_client;
static volatile rt_bool_t capturing;

void audio_wave_reset(void)
{
    __DMB();
    ring_sequence++;
    ring_write_pos = 0;
    ring_total_samples = 0;
    __DMB();
    ring_sequence++;
}

static int audio_record_callback(audio_server_callback_cmt_t cmd,
                                 void *callback_userdata, uint32_t reserved)
{
    audio_server_coming_data_t *coming;
    const uint8_t *src;
    uint32_t samples;
    uint32_t pos;
    uint32_t first;

    (void)callback_userdata;

    if (cmd != as_callback_cmd_data_coming || !capturing)
    {
        return 0;
    }

    coming = (audio_server_coming_data_t *)reserved;
    if (coming == RT_NULL || coming->data == RT_NULL || coming->data_len < 2)
    {
        return 0;
    }

    src = (const uint8_t *)coming->data;
    samples = coming->data_len / sizeof(int16_t);

    __DMB();
    ring_sequence++;
    pos = ring_write_pos;
    while (samples > 0)
    {
        uint32_t chunk = AUDIO_WAVE_RING_SAMPLES - pos;

        if (chunk > samples)
        {
            chunk = samples;
        }
        rt_memcpy(&pcm_ring[pos], src, chunk * sizeof(int16_t));
        pos = (pos + chunk) % AUDIO_WAVE_RING_SAMPLES;
        src += chunk * sizeof(int16_t);
        samples -= chunk;
        if (ring_total_samples <= UINT32_MAX - chunk)
        {
            ring_total_samples += chunk;
        }
        else
        {
            ring_total_samples = UINT32_MAX;
        }
    }
    ring_write_pos = pos;
    __DMB();
    ring_sequence++;

    return 0;
}

rt_err_t audio_wave_start(void)
{
    audio_parameter_t param;

    if (capturing)
    {
        return RT_EOK;
    }

    audio_wave_reset();
    rt_memset(&param, 0, sizeof(param));
    param.write_bits_per_sample = AUDIO_WAVE_BITS_PER_SAMPLE;
    param.write_channnel_num = AUDIO_WAVE_CHANNELS;
    param.write_samplerate = AUDIO_WAVE_SAMPLE_RATE;
    param.write_cache_size = AUDIO_WAVE_WRITE_CACHE_SIZE;
    param.read_bits_per_sample = AUDIO_WAVE_BITS_PER_SAMPLE;
    param.read_channnel_num = AUDIO_WAVE_CHANNELS;
    param.read_samplerate = AUDIO_WAVE_SAMPLE_RATE;
    param.read_cache_size = AUDIO_WAVE_READ_CACHE_SIZE;

    record_client = audio_open(AUDIO_TYPE_LOCAL_RECORD, AUDIO_RX, &param,
                               audio_record_callback, RT_NULL);
    if (!record_client)
    {
        rt_kprintf("audio: microphone open failed\n");
        return -RT_ERROR;
    }

    capturing = RT_TRUE;
    rt_kprintf("audio: microphone ready, 16 kHz mono PCM16\n");
    return RT_EOK;
}

void audio_wave_stop(void)
{
    audio_client_t client = record_client;

    capturing = RT_FALSE;
    record_client = 0;
    if (client)
    {
        audio_close(client);
    }
    audio_wave_reset();
}

rt_bool_t audio_wave_is_running(void)
{
    return capturing;
}

rt_bool_t audio_wave_get_recent(int16_t *out, uint32_t count)
{
    int retry;

    if (out == RT_NULL || count == 0 || count > AUDIO_WAVE_RING_SAMPLES)
    {
        return RT_FALSE;
    }

    rt_memset(out, 0, count * sizeof(int16_t));
    for (retry = 0; retry < AUDIO_WAVE_SNAPSHOT_RETRIES; retry++)
    {
        uint32_t sequence = ring_sequence;
        uint32_t pos;
        uint32_t first;

        if (sequence & 1u)
        {
            continue;
        }
        if (ring_total_samples < count)
        {
            return RT_FALSE;
        }

        __DMB();
        pos = (ring_write_pos + AUDIO_WAVE_RING_SAMPLES - count)
              % AUDIO_WAVE_RING_SAMPLES;
        first = AUDIO_WAVE_RING_SAMPLES - pos;
        if (first > count)
        {
            first = count;
        }
        rt_memcpy(out, &pcm_ring[pos], first * sizeof(int16_t));
        if (first < count)
        {
            rt_memcpy(out + first, pcm_ring,
                      (count - first) * sizeof(int16_t));
        }
        __DMB();

        if (sequence == ring_sequence && !(ring_sequence & 1u))
        {
            return RT_TRUE;
        }
    }

    rt_memset(out, 0, count * sizeof(int16_t));
    return RT_FALSE;
}
