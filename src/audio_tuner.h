#ifndef __AUDIO_TUNER_H__
#define __AUDIO_TUNER_H__

#include <rtthread.h>
#include <stdint.h>

#define AUDIO_TUNER_IN_TUNE_CENTS   5.0f

typedef struct
{
    rt_bool_t valid;
    float frequency;
    float target_frequency;
    float cents;
    float confidence;
    int midi_note;
    int octave;
    char note[4];
} audio_tuner_result_t;

void audio_tuner_reset(void);
void audio_tuner_update(void);
const audio_tuner_result_t *audio_tuner_get(void);

#endif /* __AUDIO_TUNER_H__ */
