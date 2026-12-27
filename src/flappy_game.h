#ifndef __FLAPPY_GAME_H__
#define __FLAPPY_GAME_H__

#include "drv_epic.h"
#include "page.h"

extern const page_ops_t flappy_page;

void flappy_game_reset(void);
void flappy_game_update(void);
void flappy_game_render(drv_epic_render_buf *render_buf);

#endif /* __FLAPPY_GAME_H__ */
