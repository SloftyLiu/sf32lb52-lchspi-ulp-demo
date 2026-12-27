/*
 * SPDX-FileCopyrightText: 2019-2022 SiFli Technologies(Nanjing) Co., Ltd
 * SPDX-License-Identifier: Apache-2.0
 *
 * Page-based EPIC GPU demo for sf32lb52-lchspi-ulp (390x450 CO5300 LCD).
 */
#include <rtthread.h>
#include "gpu_screen.h"
#include "input.h"
#include "page_manager.h"

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    rt_kprintf("EPIC page demo (render list mode, single-touch panel)\n");
    rt_kprintf("KEY1: slide doge -> dancer -> audio -> pitch game -> tetris -> doge; states reset\n");
    rt_kprintf("doge: drag=move, KEY2 left/right=rotate, KEY2 up/down=zoom\n");
    rt_kprintf("dancer: 6-card ring, left/right = rotate, up/down = viewpoint\n");
    rt_kprintf("audio: live waveform, RMS and A4=440Hz tuner (65-1000Hz)\n");
    rt_kprintf("game: pitch 110-880Hz controls height, silence falls, KEY2 retry\n");
    rt_kprintf("tetris: C#3 rotate, E3 left, G#3 right, B3 down, KEY2 retry\n");

    if (gpu_screen_init() != RT_EOK) return -1;
    input_init();
    page_manager_init();
    page_manager_run();
    return 0;
}
