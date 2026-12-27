#ifndef __TETRIS_GAME_H__
#define __TETRIS_GAME_H__

#include "drv_epic.h"
#include "page.h"

extern const page_ops_t tetris_page;

void tetris_game_reset(void);
void tetris_game_update(void);
void tetris_game_render(drv_epic_render_buf *render_buf);

#endif /* __TETRIS_GAME_H__ */
