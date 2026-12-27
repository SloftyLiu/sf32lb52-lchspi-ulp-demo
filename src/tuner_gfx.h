#ifndef __TUNER_GFX_H__
#define __TUNER_GFX_H__

#include <stdint.h>
#include "audio_tuner.h"

#define TUNER_GFX_WIDTH    390
#define TUNER_GFX_HEIGHT   95
#define TUNER_GFX_BYTES    (TUNER_GFX_WIDTH * TUNER_GFX_HEIGHT * 3)

void tuner_gfx_update(const audio_tuner_result_t *result);
const uint8_t *tuner_gfx_frame(void);

#endif /* __TUNER_GFX_H__ */
