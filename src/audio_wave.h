#ifndef __AUDIO_WAVE_H__
#define __AUDIO_WAVE_H__

#include <rtthread.h>
#include <stdint.h>

#define AUDIO_WAVE_SAMPLE_RATE       16000
#define AUDIO_WAVE_RING_SAMPLES      2048

rt_err_t audio_wave_start(void);
void audio_wave_stop(void);
void audio_wave_reset(void);
rt_bool_t audio_wave_is_running(void);

/* Copy the latest PCM samples without racing the audio callback. */
rt_bool_t audio_wave_get_recent(int16_t *out, uint32_t count);

#endif /* __AUDIO_WAVE_H__ */
