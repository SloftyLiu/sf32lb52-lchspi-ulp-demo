# 图片缩放 / 移动 / 旋转（EPIC GPU render list mode）

源码路径：`gpu/touch_transform`

## 1. 黄山派硬件结论

这块板子是立创·黄山派（LCKFB Huangshan Pi），硬件与思澈 `SF32LB52-LCHSPI-ULP` 参考设计一致：

- 模组：SF32LB52-MOD-1-N16R8（SF32LB525UC6，8 MB PSRAM，16 MB NOR）
- 屏幕：1.85" 390×450 AMOLED，CO5300，QSPI
- 触摸：FT6146-M00，I2C1（SDA PA33 / SCL PA37），INT PA41，RST PA09
- 充电：AW32001
- SDK 板级名：`sf32lb52-lchspi-ulp`（官方文档里“黄山派(LCHSPI-ULP)”就对应这个板级）

**触摸屏实际是单点屏**：

- FT6146 芯片规格是“单点+手势 或 两点触摸”，但黄山派这块 1.85" 屏的固件只上报一个触点；
- 实测用手指双指操作时，寄存器 `TD_STATUS` 始终是 `1`，只有一个 `id=0` 的点；
- 官方 openvela / PebbleOS 对这块屏也标注为 one contact。

所以**无法用两个坐标点做连续的双指缩放/旋转**。本工程采用 KEY2 作为单指拖动的修饰键：

- **不按按键，单指拖动**：移动图片
- **按住 KEY2，左右拖动**：旋转图片（右拖顺时针，左拖逆时针）
- **按住 KEY2，上下拖动**：缩放图片（上拖放大，下拖缩小）

代码里仍保留“检测到 2 个触点就用双指相似变换”的分支，以后换用能同时上报两点的触摸屏时无需改渲染部分。

## 2. 操作说明

| 操作 | 功能 |
| --- | --- |
| 不按按键，单指在屏幕上拖动 | 移动图片 |
| 按住 KEY2（PA43），左右拖动 | 旋转：右拖顺时针，左拖逆时针 |
| 按住 KEY2（PA43），上下拖动 | 缩放：上拖放大，下拖缩小 |

- 按住 KEY2 开始拖动后，先移动约 3 个像素确定方向轴，本次拖动会锁定在该轴（左右旋转或上下缩放）；松手或松开 KEY2 后可重新选择。
- 缩放范围限制在 0.5×～3.0×，图片中心限制在屏幕范围内。
- 旋转速度 / 缩放灵敏度由 `main.c` 中的 `ROTATE_DEG_PER_PX`（默认 0.3°/像素）和 `ZOOM_PER_PX`（默认 0.004）控制。
- 按键只作为拖动修饰键，没有单独的短按/长按动作；拖动过程中松开 KEY2 后自动回到移动模式。

> 本工程不再使用 KEY1（PA34）。KEY1 是芯片的硬件 PWRKEY，长按 10 秒仍会强制复位，这是硬件设计；KEY2（PA43）是独立的用户按键，不会触发复位。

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

- 原图：`assets/doge.png`
- 运行时图片：300×264 RGB565，位于 `src/doge_image.h`，由 `tools/gen_image.py` 生成
- EPIC 变换参数：
  - `angle`：0.1° 为单位
  - `scale_x/scale_y`：1024 = 1×；小于 1024 放大，大于 1024 缩小
  - `x_offset/y_offset`：图片左上角位置
  - `pivot_x/pivot_y`：图片中心，缩放/旋转绕它进行
- GPU 使用 **render list mode**（`CONFIG_DRV_EPIC_NEW_API=y`，single core）：
  - `drv_epic_setup_render_buffer()` 注册两个 390×56 的 RGB888 分块缓冲区；
  - 每次刷新用 `drv_epic_alloc_render_list()` 建一帧列表，依次提交 `DRV_EPIC_DRAW_FILL`（黑底）和 `DRV_EPIC_DRAW_IMAGE`（带 `transform_cfg` 的 RGB565 图片）；
  - `EPIC_MSG_RENDER_DRAW` 提交后，EPIC 分条渲染，`partial_done_cb` 每完成一条就调用 `lcd_flush()` 刷到屏幕，最后通过信号量等待整帧完成；
  - LCD 分块回刷由 `src/lcd.c` 完成，需要 `CONFIG_BSP_USING_LCD_FRAMEBUFFER=y`。
- 不再使用整屏 framebuffer；图片数据仍为 RGB565，输出分块为 RGB888。
- 图片存放：整张 300×264 RGB565 图片（158,400 字节）在启动时从 Flash 拷贝一次到内部 SRAM（64 字节对齐），图片图层的 `data` 指向 SRAM 缓冲；`CONFIG_ROTATE_BUF_IN_SRAM` 保持关闭，因为源图已在 SRAM 中，不需要条带旋转缓冲。
  - 之前试过把图片放 PSRAM：直接旋转明显变卡；PSRAM + 32KB 旋转缓冲接近 SRAM 版，但每帧多一次 CPU 拷贝。当前按需求改回整图常驻 SRAM。
  - 当前静态 RAM：`390,156 / 523,264` 字节；
  - 运行堆：`free` 显示 `total 133016, used 11480`。
- 刷新最小间隔 20 ms
- 串口每秒打印一行性能统计：

  ```
  perf: fps=28.5 cpu=4.8%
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

板级默认配置已经打开：

```
CONFIG_DRV_EPIC_NEW_API=y          # render list mode
CONFIG_BSP_USING_LCD_FRAMEBUFFER=y # lcd.c 分块回刷
CONFIG_USING_CPU_USAGE_PROFILER=y  # cpu_get_usage() 的 CPU 统计
# CONFIG_ROTATE_BUF_IN_SRAM is not set  # 整图已常驻 SRAM，不需要条带旋转缓冲
CONFIG_BSP_USING_LCD=y
CONFIG_LCD_USING_TFT_CO5300=y
CONFIG_BSP_USING_TOUCHD=y          # 会自动 select TSC_USING_FT6146
CONFIG_BSP_USING_KEY1=y
CONFIG_BSP_USING_KEY2=y
```

这几项中 `CONFIG_DRV_EPIC_NEW_API`、`CONFIG_BSP_USING_LCD_FRAMEBUFFER`、`CONFIG_USING_CPU_USAGE_PROFILER` 写在 `project/proj.conf` 里；`CONFIG_ROTATE_BUF_IN_SRAM` 保持关闭。

## 6. 文件说明

| 文件 | 说明 |
| --- | --- |
| `src/main.c` | render list 构建/提交、EPIC 图层变换、单指拖动、按键处理（保留双指分支） |
| `src/lcd.c` | LCD 分块回刷（`open_lcd` / `lcd_flush` / `wait_lcd_flush_done`） |
| `src/ft6146_mt.c/.h` | FT6146 INT 门控读取、上拉配置（最多两点，按 ID 跟踪） |
| `src/doge_image.h` | 300×264 RGB565 图片数据 |
| `assets/doge.png` | 原始图片 |
| `tools/gen_image.py` | PNG → RGB565 C 数组 |
| `project/` | SCons 工程配置 |

重新生成图片数据：

```powershell
python tools/gen_image.py assets/doge.png src/doge_image.h --width 300 --height 264
```

## 7. 如果以后要真正的双指连续手势

需要换用能同时上报两个触点坐标的触摸屏/触摸 IC 固件。换好后，本工程的 `count == 2` 分支会自动用两指中点、距离、角度计算相似变换，实现连续的双指缩放、移动、旋转。
