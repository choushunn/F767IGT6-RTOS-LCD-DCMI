# STM32F767IGT6-RTOS-LVGL-LCD-DCMI

STM32F767IGT6 上基于 **FreeRTOS + LVGL v9** 的人脸授权终端：ATK-7016 面板原生为 1024x600 / RGB565，物理竖放后由 LVGL 输出 600x1024 逻辑界面，包含 512x512 预览位、环形验证进度和底部顺序操作；已接入 GT9xxx 电容触摸。

当前是开发与联调版本。人脸流程使用 `FACE_UI_DEMO_FLOW=1`，仅演示界面和交互，尚未接入真实身份识别或现场控制输出；界面的验证和解锁状态不代表真实授权。下述硬件参数为当前源码配置，当前版本的显示、相机、传感器和升级流程尚需实机验证。

## 1. 硬件与工具链

| 项目 | 说明 |
|------|------|
| 主控 | STM32F767IGT6（Cortex-M7，216MHz，HSE 25MHz） |
| 显示 | ATK-7016 7 寸 RGB 屏，1024x600，RGB565，LTDC 像素时钟 51.17MHz（PLLSAI 307/3/2，场频 ≈60Hz） |
| 帧缓冲 | 外部 SDRAM（FMC Bank1，基址 `0xC0000000`，32MB）：LVGL 全屏预留 1024x600x2 = 1.2MB + 相机 3 x 524288B |
| 摄像头 | OV2640，DCMI 8 位并口 + DMA2_Stream1 NORMAL 逐块续排，每 128 行一块写入相机帧缓冲；UXGA 中心裁切后以 512x512 RGB565 1:1 输出，LTDC 第二图层直接扫描原始帧 |
| RTOS | FreeRTOS Kernel V11.3.1，`portable/GCC/ARM_CM7/r0p1`，heap_4 |
| GUI | LVGL v9.6.0（lite），`LV_OS_NONE` 单任务内联渲染；竖屏 270° flush 使用 CPU 旋转写显存，非旋转路径保留 DMA2D |
| 工具链 | GNU Arm Embedded GCC、CMake、Ninja、OpenOCD |
| 应用程序 | `CMakeLists.txt`，链接到 `0x08020000` |
| 常驻引导程序 | `Bootloader/`，占用内部 Flash 前 128 KiB |
| 调试日志 | SEGGER RTT 上行通道 0，通过 SWD 读取 |
| 串口升级 | USART1（PA9/PA10，115200 8N1），QSPI W25Q256 暂存 |

## 2. 时钟与时基

| 层 | 时钟源 | 频率 | 说明 |
|----|--------|------|------|
| 系统 | HSE 25MHz → PLL(M=25,N=432,P=2) + OverDrive | 216MHz | AHB 216MHz，APB1 54MHz，APB2 108MHz |
| HAL | TIM7 | 1kHz | `TIM7_IRQHandler → HAL_TIM_PeriodElapsedCallback → HAL_IncTick()`，`HAL_Delay/HAL_GetTick` 唯一来源 |
| FreeRTOS | SysTick | 1kHz | `SysTick_Handler → xPortSysTickHandler()`，**不得**再调用 `HAL_IncTick()` |
| LVGL | SysTick（`xTaskGetTickCount()`） | 1kHz | `lv_tick_set_cb()` 绑定，不再使用 `lv_tick_inc()` |

## 3. 目录结构

```
Core/                      CubeMX 生成的 HAL 初始化代码（main/ltdc/fmc/dma2d/...）
FreeRTOS/
  Source/                  内核源码（tasks/queue/list/timers/event_groups/stream_buffer）
  Source/portable/GCC/ARM_CM7/r0p1   Cortex-M7 移植层
  Source/portable/MemMang/heap_4.c
  Config/FreeRTOSConfig.h  应用配置（216MHz、1kHz tick、4 位优先级、64KB 堆）
LVGL/
  lvgl/                    LVGL v9.6.0 源码（src/ + include/）
  lv_conf.h                RGB565 / 64KB 内存池 / LV_OS_NONE / DMA2D 暂关闭
  lv_port_disp.c/.h        LTDC + SDRAM 显示移植层（PARTIAL，内部 SRAM 渲染）
  lv_port_indev.c/.h       指针型输入设备（GT9xxx 触摸）
App/
  display_config.h         1024x600 面板、LTDC 时序、LVGL/相机窗口与帧缓冲地址集中配置
  app_config.h             任务优先级/栈/周期集中配置
  app_tasks.c/.h           统一任务创建入口 AppTasks_Init()
  led/app_led.c/.h         LED0（PB1）500ms 翻转任务
  log/app_log.c/.h         固定 RTT 环形缓冲；无堆分配、无阻塞串口输出
  ota/app_ota.c/.h         USART1 帧接收、CRC 检查和升级状态管理
  ota/qspi_nor.c/.h        W25Q256 间接读写、页编程和 4 KiB 扇区擦除
  ota/ota_storage.c/.h     双份元数据、升级镜像与旧镜像备份
  touch/touch_detect.c/.h  GT9xxx 电容触摸（软件 I2C）+ LVGL 指针设备接入
  lvgl/app_lvgl.c/.h       LVGL 任务、竖屏启动动画与六态授权界面（600x1024）
  lvgl/app_font_cn_14.c    子集中文字库（黑体 14px / 4bpp，lv_font_conv 生成）
  lvgl/app_font_cn_24.c    子集标题字库（黑体 24px / 4bpp，lv_font_conv 生成）
  camera/app_camera.c/.h   OV2640 采集、LTDC 第二图层换帧与帧率统计
  camera/ov2640.c/.h       OV2640 SCCB、RGB565、裁切与缩放驱动（含 ov2640cfg.h 寄存器表）
  camera/sccb.c/.h         软件 SCCB（PB4=SCL / PB3=SDA）
  camera/pcf8574.c/.h      软件 I2C（PH4/PH5）+ PCF8574，摄像头 PWDN 由 P2 控制
  sensor/                   RS485/Modbus 温湿度、倾角、风速、TTS 与传感器任务
  camera/camera_util.c/.h  DWT 微秒延时与 HAL 毫秒延时
Bootloader/                 内部 Flash 常驻更新程序，处理备份、安装、校验和回滚
OpenOCD/                    STM32F767IGT6 + ST-Link SWD 配置
scripts/ota_serial.py       USART1 固件上传工具（依赖 pyserial）
Docs/                      移植方案与硬件参考资料
```

## 4. 编译与运行

安装 CMake 3.22 以上、Ninja、`arm-none-eabi-gcc`、`arm-none-eabi-objcopy` 和 OpenOCD，并将它们加入 `PATH`。从仓库根目录运行：

```powershell
cmake --preset Release
cmake --build --preset Release --parallel
```

构建会生成应用 ELF/BIN 和 bootloader ELF。首次迁移需要通过 ST-Link/SWD 一次性写入 bootloader 与应用：

```powershell
cmake --build build/Release --target flash-all
```

仅更新应用或 bootloader 时分别运行 `flash-app`、`flash-bootloader`。烧录目标使用 `OpenOCD/stm32f767igt6.cfg`。

运行现象：

- 上电先显示**竖屏安全自检动画**（逻辑 600x1024，约 0.65s）。
- LCD 背光点亮（PB5 高电平），物理竖放后的界面从上到下为：
  - 等待页顶部 `600x44` 为系统状态栏，预留 4G、GPS、风速、倾角、吊篮电源五组图标；
  - 状态栏下方为 `600x512` 彩条滚动占位区，后续可替换为动态图片广告；
  - 进入验证后隐藏状态栏和广告，以左右 44px 留白显示 `512x512` 预览/冻结照片；
  - 当前状态和 160x160 环形验证进度；
  - “开始上机 → 开始拍照 → 开始验证”三步位置提示；
  - 底部单一主按钮；确认抓拍时显示两个等宽同字号的“重拍 / 开始验证”按钮，验证中禁用主按钮，设备异常时才显示故障文字。
- 验证成功后显示开锁图标、“控制已解锁”和 30 秒倒计时；倒计时结束或点击“结束控制”后恢复锁定。
- 验证页显示紧凑联锁徽标；当前配置在必要传感器数据缺失时阻止流程启动。
- RS485 传感器任务按倾角 500ms、温湿度/气压与风速 1000ms 周期采集；CX-815S 在数据首次上线或变化时按类别播报，普通消息至少间隔 15 秒，倾角超限优先。
- 待机时不采集、不显示相机。点击“开始上机”才启动 OV2640 512x512 预览；点击“开始拍照”冻结最后完整帧并停止 DCMI/DMA；结束或重新验证时关闭相机图层。
- LED0（DS0 / PB1）以 500ms 周期闪烁（LED 低电平点亮）。
- 触摸屏（GT9xxx，软件 I2C，SCL=PH6 / SDA=PI3 / RST=PI8 / INT=PH7）探测成功后可操作底部顺序按钮。
- 调试日志写入 RTT 通道 0。J-Link RTT Viewer、J-Link RTT Client 或 RTT Logger 需要相应 J-Link 探针；使用 ST-Link/OpenOCD 读取 RTT 的操作尚待验证。
- USART1 保留为 OTA 数据接口，不输出调试日志；USART2 继续承载 RS485/Modbus。

## 5. 关键配置

- **MPU**：CubeMX 背景区禁止访问时，必须用更高编号区域恢复 FMC/QSPI 寄存器 `0xA0000000`（1MB）全访问，以及 SDRAM `0xC0000000`（32MB）全访问、非缓存、可共享。否则 `MX_FMC_Init()` 第一次访问 `FMC_SDCR1=0xA0000140` 就会触发 MemManage。
- **SDRAM 上电序列**：`HAL_SDRAM_Init()` 只配置控制器，`Core/Src/fmc.c` 的 `USER CODE 2` 区补齐 CLK_ENABLE → PALL → 8 次 AUTOREFRESH → LOAD_MODE(`0x230`) → 刷新计数 824（SDCLK 108MHz）。SDRAM 写恢复时间使用与正点原子同板参考一致的 `WriteRecoveryTime=2`；该序列必须先于 `MX_LTDC_Init()`。
- **LTDC**：时序 1024x600（HSW=20/HBP=140/HFP=160，VSW=3/VBP=20/VFP=12），当前像素时钟 51.17MHz（1344x635 总时序 → ≈60Hz）。图层 0 覆盖整块原生 1024x600 帧缓冲；第二图层仅在预览状态使能，物理窗口 `x=468..980, y=44..556`。
- **竖屏旋转**：LVGL 原生显示仍为 1024x600，配置 `LV_DISPLAY_ROTATION_270` 后逻辑分辨率为 600x1024。flush 使用 `lv_display_rotate_area()` + `lv_draw_rotate()` 写入物理帧缓冲；触摸驱动上报原始 1024x600 坐标，由 LVGL 输入层自动转换。
- **相机采集**：一帧 512×512 拆成 4 块（每块 128 行 = 32768 个 32 位字，NDTR 16 位上限内），DMA 使用 NORMAL 模式、FIFO Full 和内存 INCR4；每个块完成中断只重装 `M0AR/NDTR` 并重新使能 DMA。
- **相机换帧**：三缓冲 + 在 DMA 块完成中断内写 `CFBAR` 并置 `LTDC_SRCR_VBR`；双缓冲或任务轮询都会撕裂。帧结束中断只做帧计数与帧对齐校验（错位/OVR 时带 1s 冷却重排）。
- **FreeRTOS 中断桥接**：`Core/Src/stm32f7xx_it.c` 中 SVC→`vPortSVCHandler`、PendSV→`xPortPendSVHandler`、SysTick→`xPortSysTickHandler`，三者缺一任务即无法切换。
- **DMA2D**：LVGL 的 `LV_USE_DRAW_DMA2D` draw unit 为 0。零旋转显示拷贝路径直接配置 DMA2D RGB565 寄存器；当前 270° 竖屏路径由 CPU 旋转写 SDRAM。
- **RS485**：USART2 使用 PA2/PA3，9600-8-N-1；PCF8574 P6 控制收发方向。温湿度站号 1、倾角站号 3、风速站号 4、TTS 站号 5，由独立 `SENSOR` 任务串行访问。
- **设备配网**：正常启动不自动改写从站配置；并入共享总线前，分别配置设备地址和波特率，TTS 需设为 Modbus RTU 站号 5。首次传感器事务完成后才探测 TTS。
- **TTS 模块访问**：在线状态每 3 秒只读查询；离线时每 30 秒只读探测。启动流程保留模块已保存的音量/语速/音调，不周期性下发配置写操作。

## 6. 后续阶段

- 界面文案新增汉字时，需用 lv_font_conv 重新生成 `App/lvgl/app_font_cn_14.c`（否则缺字显示为空白）：
  `lv_font_conv --font C:/Windows/Fonts/simhei.ttf --size 14 --bpp 4 --format lvgl --no-compress -r 0x20-0x7E --symbols "界面用到的汉字" -o App/lvgl/app_font_cn_14.c`
- LVGL 界面模块化与更复杂的 UI 示例。
- 相机参数在线调节（亮度/对比度/特效）与拍照存储。

## 7. 串口 OTA

将 GCC 生成的应用 BIN 上传到 USART1。BIN 的链接基址为 `0x08020000`：

```powershell
python -m pip install pyserial
python scripts/ota_serial.py COM9 build/Release/F767IGT6-RTOS-LVGL-LCD-DCMI.bin
```

设计流程是先将完整镜像写入 QSPI，复位后由 bootloader 校验、备份并安装；中断安装或试运行未确认时尝试恢复旧镜像。当前确认条件仅是 OTA 任务初始化存储后延时 8 秒并写入确认状态，并非对显示、相机或传感器的健康检查。整套升级、断电恢复和回滚尚未实机验证。

传输使用 CRC16/CRC32 检查帧与镜像完整性。当前固件不验证数字签名，CRC 不提供发布者身份认证。量产前需要配置固件签名和公钥验签流程。

详细分区、协议与人工实机验证步骤见 [Docs/RTT与串口OTA.md](Docs/RTT与串口OTA.md)。

## 8. 参考资料

- `Docs/01.FreeRTOS移植方案.md`（FreeRTOS 移植方案）
- `Docs/02.LVGL移植方案.md`（LVGL 移植与排错）
- `Docs/03.触摸移植方案.md`（GT9xxx 触摸移植）
- `Docs/04.DCMI摄像头模块方案.md`（OV2640 采集与 LTDC 第二图层显示）
- `Docs/05.高空作业人脸授权UI.md`（界面布局、状态机与算法接入边界）
- `Docs/06.RS485传感器与TTS任务.md`（温湿度、倾角、风速、TTS 与联锁）
- `Docs/实验46 照相机实验_引脚配置分析.md`（板级引脚说明）
- FreeRTOS Kernel V11.3.1（MIT）、LVGL v9.6.0（MIT）原始许可证见各自目录。
