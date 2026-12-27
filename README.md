# 五页演示：2D 变换 + 六卡 3D 圆环 + 调音器 + 两个声控游戏

源码路径：`gpu/touch_transform`

## 1. 黄山派硬件结论

这块板子是立创·黄山派（LCKFB Huangshan Pi），硬件与思澈 `SF32LB52-LCHSPI-ULP` 参考设计一致：

- 模组：SF32LB52-MOD-1-N16R8（SF32LB525UC6，8 MB PSRAM，16 MB NOR）
- 屏幕：1.85" 390×450 AMOLED，CO5300，QSPI
- 触摸：FT6146-M00，I2C1（SDA PA33 / SCL PA37），INT PA41，RST PA09
- 音频：板载 MEMS MIC，模拟输入到 SF32LB52 音频 ADC；本工程使用 16 kHz、单声道、16-bit PCM
- 充电：AW32001
- SDK 板级名：`sf32lb52-lchspi-ulp`（官方文档里“黄山派(LCHSPI-ULP)”就对应这个板级）

**触摸屏实际是单点屏**：

- FT6146 芯片规格是“单点+手势 或 两点触摸”，但黄山派这块 1.85" 屏的固件只上报一个触点；
- 实测用手指双指操作时，寄存器 `TD_STATUS` 始终是 `1`，只有一个 `id=0` 的点；
- 官方 openvela / PebbleOS 对这块屏也标注为 one contact。

所以**无法用两个坐标点做连续的双指缩放/旋转**。当前工程包含五个页面：

- **KEY1 短按**：以约 300 ms 的左滑动画按 `doge → dancer → audio → game → tetris → doge` 顺序循环切页，切页后各页状态恢复默认值
- **doge 图**：
  - 不按按键，单指拖动：移动图片
  - 按住 KEY2，左右拖动：旋转图片（右拖顺时针，左拖逆时针）
  - 按住 KEY2，上下拖动：缩放图片（上拖放大，下拖缩小）
- **dancer 图**：
  - 显示 6 张相同图片，绕竖直轴等间隔（60°）排成 3D 圆环；
  - 单指左右拖动：整个圆环横向 3D 旋转（不需要按住 KEY2）；
  - 单指上下拖动：上下调整所有卡片共享的 3D 视点（`vp_y_offset`）；
- **audio 音频页**：
  - 进入页面后自动打开板载麦克风，离开时关闭；
  - 以 96 列青色竖线显示最近 32 ms 的 PCM 最小/最大包络，底部显示平滑 RMS 音量条和峰值保持标记；
  - 包含直流去除、自动增益、噪声门限和峰值衰减；右上角绿点表示正在采集，红点表示麦克风打开失败；
  - 保留实时波形，同时提供以 A4=440 Hz 为基准的调音器：检测范围约 65～1000 Hz，每 100 ms 更新音名、八度、实测频率和音分偏差；
  - 音分表范围为 ±50 cents，±5 cents 内显示绿色勾并视为准音；偏高显示橙色上箭头，偏低显示蓝色下箭头，无稳定音高时显示 `--`；
  - 页面只显示音频，不响应单指或双指变换。
- **game 音高飞行页**：
  - 类似 Flappy Bird 的黄色像素小鸟（带循环扇翅动画）和绿色高光水管，蓝天、云朵与经典地面均由 GPU 图元绘制；
  - 发声并检测到稳定音高后开始游戏，约 110～880 Hz（A2～A5）按对数映射飞行高度，440 Hz 附近位于中上区域；
  - 小鸟平滑跟随目标音高，无声或无法识别音高时受重力掉落；音量阈值随环境底噪自适应，保留 120 ms 声音保持以避免抖动；
  - 水管持续向左移动，间隙位置按系统计时与重开计数生成不同的伪随机序列；穿过水管得分，碰到水管或地面则结束；分数越高，水管速度越快、间隙逐渐缩小；
  - KEY2 重新开始，离开页面后自动关闭麦克风，再次进入时游戏状态复位。
- **tetris 声控俄罗斯方块页**：
  - 10×20 棋盘、七种彩色方块、下一块预览、消行计分和每 10 行升级加速；
  - C#3（约 138.6 Hz）顺时针旋转，E3（约 164.8 Hz）左移，G#3（约 207.7 Hz）右移，B3（约 246.9 Hz）软降；
  - 音分偏差限制在 ±45 cents，持续唱旋转/左移/右移音时每 300/260/260 ms 重复，持续唱 B3 时每 170 ms 软降；
  - 旋转包含简单墙踢修正；KEY2 重开并生成新的随机方块序列；
  - 棋盘使用 180×360 RGB565 PSRAM 图层，只在移动、旋转或锁定后由 CPU 重绘，再以一次 GPU 图片操作合成，避免方块冲顶时数百个矩形操作耗尽 render-list 内存。

代码里仍保留“检测到 2 个触点就用双指相似变换”的分支，以后换用能同时上报两点的触摸屏时无需改渲染部分。

## 2. 操作说明

| 操作 | 功能 |
| --- | --- |
| KEY1（PA34）短按 | 左滑循环切换 doge → dancer → audio → game → tetris → doge，切页后复位各页状态 |
| doge：不按按键，单指在屏幕上拖动 | 移动图片 |
| doge：按住 KEY2（PA43），左右拖动 | 旋转：右拖顺时针，左拖逆时针 |
| doge：按住 KEY2（PA43），上下拖动 | 缩放：上拖放大，下拖缩小 |
| dancer：单指左右拖动 | 整个六卡圆环横向 3D 旋转 |
| dancer：单指上下拖动 | 上下调整所有卡片共享的 3D 视点 |
| audio：自动采集 | 96 列实时麦克风波形、RMS 音量条和峰值标记，以及音名、频率和偏高/偏低指示；触摸不改变页面状态 |
| game：唱出稳定音高 | 音高控制小鸟高度，无声时下落，穿过水管得分 |
| game：KEY2（PA43）短按 | 复位小鸟、水管和分数，重新开始 |
| tetris：C#3 | 顺时针旋转当前方块，带简单墙踢 |
| tetris：E3 / G#3 | 左移 / 右移当前方块 |
| tetris：B3 | 软降，持续发声时连续下落 |
| tetris：KEY2（PA43）短按 | 清空棋盘、分数和方块序列，重新开始 |

- doge 图按住 KEY2 开始拖动后，先移动约 3 个像素确定方向轴，本次拖动会锁定在该轴（左右旋转或上下缩放）；松手或松开 KEY2 后可重新选择。
- dancer 图的左右拖动改变整个圆环的基准角度，上下拖动改共享竖直视点 `vp_y_offset`；两个方向可以同时叠加，KEY2 对 dancer 图不起作用。
- dancer 图松手后保持当前角度，不做吸附；拖动过程中卡片经过约 90° 时会短暂侧对屏幕，这是圆环透视的正常现象。
- dancer 图的竖直视点限制在 `0`～`SCREEN_H` 之间，默认在圆环上方的 `80`（方便看到六张卡片的六边形轮廓）；可以上下拖动调整。
- 缩放范围限制在 0.5×～3.0×，图片中心限制在屏幕范围内。
- 旋转速度 / 缩放灵敏度由 `main.c` 中的 `ROTATE_DEG_PER_PX`（默认 0.3°/像素）、`ZOOM_PER_PX`（默认 0.004）、`ROTATE_3D_DEG_PER_PX`（默认 0.5°/像素）和 `VIEW_Y_PER_PX`（默认 1.0 像素/像素）控制。
- 每次通过 KEY1 滑动切页后，各页的移动、缩放、旋转、视点和音频显示状态都会恢复默认值，不会保留上一次的状态。
- 拖动过程中松开 KEY2 后自动回到移动模式。

> KEY1（PA34）是芯片的硬件 PWRKEY：短按可以切换图片，但长按 10 秒仍会强制复位，这是硬件设计。KEY2（PA43）是独立的用户按键，不会触发复位。

## 3. 触摸读取

SDK 的通用 `"touch"` 设备只向上层给一个 `struct touch_message`（`x/y/event`，没有触点 ID），不满足多触点需求。因此本工程**不打开 `"touch"` 设备**，自行通过 I2C1 读取 FT6146：

- 器件地址：`0x38`
- 从 `0x01` 读 14 字节：`GEST_ID(0x01)`、`TD_STATUS(0x02)`、最多两个 6 字节触点记录
- `TD_STATUS[3:0]` 是触点数；每个触点的 `event` 在 `XH[7:6]`，`id` 在 `YH[7:4]`
- 支持按 ID 跟踪两个触点（当前黄山派屏只会返回 `n=1`）

**只有触摸时才读 I2C**：

- PA41（INT）配置为输入上拉，并挂下降沿中断；
- 空闲时不做 I2C 访问；手指按下触发中断后，主循环才开始每 10 ms 读一次 FT6146，直到松手（读到 `n=0`）停止；
- 之前无论是否触摸都每 8 ms 轮询，FT6146 在内部扫描/更新时偶尔不 ACK，SDK 的 I2C 驱动就会打印 `i2c_errcode=4`（`HAL_I2C_ERROR_AF`，ACK failure）并执行 `reset and send 9 clks`；改成 INT 门控后空闲阶段不再有这类报错。

引脚/复位时序：

- `BSP_TP_PowerUp()` 后拉低复位 10 ms，再拉高并延时 100 ms
- I2C 400 kHz，触摸期间轮询周期 10 ms
- 黄山派没有外部上拉，SDK 通用 ULP 板级把 PA33/PA37/PA41 配成了 `PIN_NOPULL`；本工程初始化时把它们改为内部上拉（I2C1 SDA/SCL 和 INT）
- 上电后读取芯片 ID 和固件版本并打印

如果触摸方向与屏幕方向不一致，修改 [`ft6146_mt.c`](src/ft6146_mt.c) 顶部的宏：

```c
#define TOUCH_MT_SWAP_XY   0
#define TOUCH_MT_FLIP_X    0
#define TOUCH_MT_FLIP_Y    0
```

需要看原始触摸报文时，把 `FT6146_MT_DEBUG` 改成 `1`，串口会打印 `ft6146_mt: n=... [id... ev... x,y]`。

## 4. 图像与 GPU

- 图片资源：
  - doge：`assets/doge.png` → `src/doge_image.h`，300×264 RGB565，启动时从 Flash 拷贝到内部 SRAM（158,400 字节）
  - dancer 圆环：`assets/dancer.png` → `src/dancer_carousel_image.h`，150×151 RGB565（45,300 字节），启动时也拷贝到内部 SRAM，6 张卡片共用同一份数据
  - 旧的 `src/dancer_image.h`（300×302 RGB565）当前不再被 `main.c` 引用，保留备用
- doge 的 2D EPIC 变换参数：
  - `angle`：0.1° 为单位
  - `scale_x/scale_y`：1024 = 1×；小于 1024 放大，大于 1024 缩小
  - `x_offset/y_offset`：图片左上角位置
  - `pivot_x/pivot_y`：图片中心，缩放/旋转绕它进行
- dancer 六卡 3D 圆环（真正绕圆环中心旋转）：
  - 6 次 `type = 2` 提交使用完全相同的参数：同一源图、同一 `x_offset/y_offset`、同一 `pivot_x/pivot_y`、同一 `z_offset/pivot_z/dst_z_offset`、同一共享视点、同一 `scale = EPIC_INPUT_SCALE_NONE`；只有 `angle_adv` 相差 60°
  - 一张卡片固定在圆环前方；旋转轴放在圆环中心。`z_offset` 与 `pivot_z` 的差就是圆环半径（`CAROUSEL_ORBIT_RADIUS_Z = 160`），所以 type2 绕中心旋转时，六张卡片的**位置、朝向和透视大小全部由同一个 3D 旋转变换产生**，不再手动计算每张卡的 x/y、上下偏移或深度缩放
  - 初始参数：`CAROUSEL_FRONT_Z = -(SCREEN_H * 5 / 4)` 是 0° 时卡片平面的 z，`CAROUSEL_PIVOT_Z = CAROUSEL_FRONT_Z - CAROUSEL_ORBIT_RADIUS_Z`；`pivot_x = SCREEN_W / 2`，`pivot_y = CAROUSEL_RING_Y = 285`
  - 6 张卡片角度间隔 60°，基准角由左右拖动直接修改；松手后保持当前角度、不吸附
  - 按 `cos(angle)` 从后到前排序后逐张绘制
  - SF32LB52X 不支持 EPIC matrix 变换路径（`EPIC_ChooseLayer()` 会返回错误），本工程改用 `HAL_API_TRANSFORM` / `HAL_EPIC_Adv` 的 3D 路径；一次 `HAL_EPIC_Adv` 只处理一个前景 3D 图层，所以 6 张卡片需要 6 次提交
  - 六张卡片使用同一个视点：`vp_x_offset = SCREEN_W / 2`，`vp_y_offset` 为共享的 `dancer_view_y`（默认 80，即视点在圆环上方；上下拖动修改，范围 0～`SCREEN_H`）
  - 因为这是真正的 3D 圆环，卡片转到后方时会被前面的卡片遮挡、转到侧面时会侧对屏幕，这是自然现象；默认视点在圆环上方时可以看到六张卡片的正面或顶部
  - 每张卡片的 `clip_area` 按角度做了估算（横向 110 像素半宽、`y = 100..SCREEN_H-50`）以控制 GPU 工作量；这只是渲染裁剪优化，不改变 type2 的旋转参数
  - 每帧先用 `DRV_EPIC_DRAW_FILL` 清全屏黑底
- GPU 使用 **render list mode**（`CONFIG_DRV_EPIC_NEW_API=y`，single core）：
  - **doge**、**dancer 六卡**、**audio 波形**、**game 飞行游戏**和 **tetris 俄罗斯方块**都使用 `EPIC_MSG_RENDER_TO_BUF` 一次性把整个 render list 渲染到 PSRAM 中的整屏缓冲 `carousel_fb`（390×450 RGB888，526,500 字节，放在 L2 non-retention 段），完成后 `SCB_InvalidateDCache()`，再整帧 `lcd_flush()`，等待 LCD 完成
  - KEY1 切页时先把当前页渲染到 `carousel_fb`，再把默认状态的目标页渲染到 `page_next_fb`，按约 300 ms 的进度逐帧由 GPU 合成到 `page_slide_fb` 并刷屏；五个页面统一向左循环切换。每个动画帧使用两次带 X 偏移和屏幕裁剪的 `DRV_EPIC_DRAW_IMAGE`，不再由 CPU 逐行复制像素；两个额外整屏缓冲共占用 1,053,000 字节 PSRAM，动画期间暂停触摸处理，结束后恢复正常交互
  - audio 页每次读取最近 512 个 PCM 采样（32 ms），去除窗口直流分量后映射为 96 列最小/最大包络；约 33 ms 刷新一次，每帧约 100 个 `DRV_EPIC_DRAW_FILL` 操作完成波形、中心线、RMS 音量条、峰值和采集状态绘制
  - 调音器每 100 ms 取最近 1024 点 PCM，使用 512 点归一化自相关检测基频，滞后范围 16～246 点，对应约 65～1000 Hz；抛物线插值提高周期分辨率，再按十二平均律和 A4=440 Hz 换算音名及 cents。相关度或 RMS 不足时不输出新结果，短暂失败保留最近结果 300 ms
  - 调音文字和方向符号先由 CPU 光栅化到 390×95 RGB888 PSRAM 图层，三排依次居中显示音分/方向、大号音名/八度和实测频率，排间保留间距；仅分析更新时重绘并清理 DCache，随后作为一次 GPU 图片操作合成，避免为每个文字像素创建 GPU 操作；音分表仍用 GPU 矩形绘制
  - 音频采集使用 `audio_server` 的 `AUDIO_TYPE_LOCAL_RECORD`，16 kHz、单声道、PCM16；回调只写 2048 采样（4 KB）的环形缓冲，显示侧通过序号一致性检查读取快照，不在回调中刷屏或打印日志
  - 五种页面每帧只有一次整帧 GPU 任务和一次整帧 LCD 回刷；不再使用内部 SRAM 的 56 行分条双缓冲，也删除了 `partial_done_cb` 分条刷屏路径
  - doge、dancer、audio、game 和 tetris 共用 `carousel_fb`；切页动画额外使用 `page_next_fb` 和 `page_slide_fb`。doge 源图仍在内部 SRAM，GPU 从 SRAM 读取源图
  - LCD 回刷由 `src/lcd.c` 完成，需要 `CONFIG_BSP_USING_LCD_FRAMEBUFFER=y`
- 图片源数据都在内部 SRAM；`carousel_fb`、`page_next_fb` 和 `page_slide_fb` 三个整屏缓冲位于 PSRAM。`CONFIG_ROTATE_BUF_IN_SRAM` 保持关闭。
  - 当前静态 RAM：`329,924 / 523,264` 字节（含图片、音频服务、PCM 缓冲、调音器和两个游戏）
  - 剩余内部 RAM：约 189 KB
- 渲染节流：`RENDER_MIN_INTERVAL_MS = 20`，从**帧开始**计时（不是帧结束）。如果从帧结束计时，会在每帧渲染时间之外再等 20 ms，六卡模式会被明显拖慢。
- 串口每秒打印一行性能统计：

  ```
  perf: fps=35.5 cpu=4.8%
  ```

  - `fps`：最近 1 秒内实际完成的 `render_image()` 帧数；没有触摸操作时为 `0.0`；
  - `cpu`：`cpu_get_usage()` 返回的整机 CPU 占用率（约 2 秒统计窗口）；
  - GPU 和 LCD DMA 的工作不算在 CPU 时间里，所以旋转时 FPS 上去了、CPU 占比仍可能不高；
  - CPU 统计由 `CONFIG_USING_CPU_USAGE_PROFILER=y` 开启，也可以在串口输入 `cpu` 手动查看。

## 5. 编译与烧录

在 `project` 目录执行：

```powershell
scons --board=sf32lb52-lchspi-ulp_hcpu -j8
```

烧录：

```powershell
build_sf32lb52-lchspi-ulp_hcpu\uart_download.bat
```

也可以直接指定 COM 口烧录三个分区（需要先关闭占用串口的工具）：

```powershell
sftool -p COM4 -c SF32LB52 -m nor write_flash "bootloader\bootloader.bin@0x12010000" "main.bin@0x12020000" "ftab\ftab.bin@0x12000000"
```

板级默认配置已经打开：

```
CONFIG_DRV_EPIC_NEW_API=y          # render list mode
CONFIG_BSP_USING_LCD_FRAMEBUFFER=y # lcd.c 整帧回刷
CONFIG_USING_CPU_USAGE_PROFILER=y  # cpu_get_usage() 的 CPU 统计
CONFIG_AUDIO=y                   # audio_server 本地麦克风采集
# CONFIG_ROTATE_BUF_IN_SRAM is not set  # 源图已在 SRAM，不需要条带旋转缓冲
CONFIG_BSP_USING_LCD=y
CONFIG_LCD_USING_TFT_CO5300=y
CONFIG_BSP_USING_TOUCHD=y          # 会自动 select TSC_USING_FT6146
CONFIG_BSP_USING_KEY1=y
CONFIG_BSP_USING_KEY2=y
```

这几项中 `CONFIG_DRV_EPIC_NEW_API`、`CONFIG_BSP_USING_LCD_FRAMEBUFFER`、`CONFIG_USING_CPU_USAGE_PROFILER`、`CONFIG_AUDIO` 写在 `project/proj.conf` 里；`CONFIG_ROTATE_BUF_IN_SRAM` 保持关闭。

## 6. 文件说明

| 文件 | 说明 |
| --- | --- |
| `src/main.c` | 五页 render list 构建/提交、doge 2D 变换、dancer 六卡 3D 圆环、audio 波形与 RMS 绘制、KEY1 GPU 滑动切页、KEY2 交互 |
| `src/flappy_game.c/.h` | 音高飞行物理、自适应声音门限、水管/得分/碰撞状态机，以及蓝天、像素小鸟、绿色水管和文字的 GPU 绘制 |
| `src/tetris_game.c/.h` | 四种音高命令、4×4 旋转与墙踢、消行/计分/升级、随机方块序列、PSRAM 棋盘图层和 GPU 合成 |
| `src/audio_wave.c/.h` | `audio_server` 麦克风打开/关闭、PCM 环形缓冲和一致性快照读取 |
| `src/audio_tuner.c/.h` | 基频自相关检测、十二平均律音名与 A4=440 Hz 音分计算 |
| `src/tuner_gfx.c/.h` | 调音器音名、频率、音分与方向符号的小型 RGB888 文字层 |
| `src/lcd.c` | LCD 整帧回刷（`open_lcd` / `lcd_flush` / `wait_lcd_flush_done`） |
| `src/ft6146_mt.c/.h` | FT6146 INT 门控读取、上拉配置（最多两点，按 ID 跟踪） |
| `src/doge_image.h` | 300×264 RGB565 的 doge 图片数据 |
| `src/dancer_carousel_image.h` | 150×151 RGB565 的 dancer 圆环图片数据，6 张卡片共用 |
| `src/dancer_image.h` | 旧的 300×302 RGB565 dancer 图片数据，当前未使用，保留备用 |
| `assets/doge.png` | doge 原始图片 |
| `assets/dancer.png` | dancer 原始图片 |
| `tools/gen_image.py` | PNG → RGB565 C 数组（`--prefix` / `--symbol` 指定宏前缀和数组名） |
| `project/` | SCons 工程配置 |

重新生成图片数据：

```powershell
python tools/gen_image.py assets/doge.png src/doge_image.h --width 300 --height 264
# 当前 dancer 圆环使用的 150×151 小图
python tools/gen_image.py assets/dancer.png src/dancer_carousel_image.h --width 150 --height 151 --prefix DANCER_CAROUSEL_IMAGE --symbol dancer_carousel_rgb565
# 旧的 300×302 大图（备用）
python tools/gen_image.py assets/dancer.png src/dancer_image.h --width 300 --height 302 --prefix DANCER_IMAGE --symbol dancer_rgb565
```

## 7. 如果以后要真正的双指连续手势

需要换用能同时上报两个触点坐标的触摸屏/触摸 IC 固件。换好后，本工程的 `count == 2` 分支会自动用两指中点、距离、角度计算相似变换，实现连续的双指缩放、移动、旋转。
