# RTT 调试日志与串口 OTA

## 当前实现

日志统一经 `AppLog_Printf` 写入 SEGGER RTT 上行通道 0。RTT 环形缓冲固定为 8 KiB，单条格式化缓冲为 192 字节。缓冲满时整条丢弃并累计计数；写入不等待调试器、不调用堆分配，也不占用 USART1。

`printf` 的底层 `_write` 同样转入 RTT。USART1（PA9/PA10，115200 8N1）仅接收 OTA 数据帧并返回协议 ACK/NACK。USART2 继续承载 RS485/Modbus。

通过 J-Link RTT Viewer、J-Link RTT Client 或 J-Link RTT Logger 读取通道 0 需要 J-Link 探针。工程使用 GCC/CMake 构建，OpenOCD + ST-Link 负责烧录与 GDB 调试；ST-Link 下的 RTT 读取步骤尚待实机验证。

## 启动交接

Bootloader 停止 QSPI，恢复 RCC 默认时钟，屏蔽并清除中断，设置应用向量表和栈后跳转。应用入口安装向量表后重新开启全局中断，再初始化 TIM7 时基和系统时钟。该安排避免保留中断屏蔽状态，并使应用启动时的软件时钟值与硬件初始状态一致；尚需实机核对上电和复位后 TIM7、任务调度与 OTA 回滚。

## Flash 分区

| 区域 | 地址/偏移 | 大小 | 用途 |
|------|-----------|------|------|
| Bootloader | 内部 Flash `0x08000000` | 128 KiB（sector 0–3，每个 32 KiB） | 固定启动入口；只改写应用区 |
| Application | 内部 Flash `0x08020000` | 896 KiB（sector 4 为 128 KiB，sector 5–7 各 256 KiB） | GCC 应用镜像与向量表 |
| 元数据 A/B | QSPI `0x00000000` / `0x00001000` | 各 4 KiB | 双份序号、状态和 CRC，掉电时保留上一有效副本 |
| OTA staging | QSPI `0x00010000` | 最多 896 KiB | 串口接收的完整候选镜像 |
| Application backup | QSPI `0x00100000` | 896 KiB | 更新前的应用区备份 |

当前布局依据工程硬件资料中的 W25Q256 和 `Core/Src/quadspi.c`。Bootloader 在复位后通过 JEDEC ID 检查 QSPI 容量，至少需要 2 MiB。所有 QSPI 分区均使用低于 16 MiB 的地址，使用 24 位地址命令。

## 升级状态机

```mermaid
stateDiagram-v2
    [*] --> CONFIRMED: 正常启动
    CONFIRMED --> RECEIVING: 收到 BEGIN 并擦除 staging
    RECEIVING --> READY: 收齐 DATA，CRC32 匹配并收到 END
    READY --> BACKING_UP: 校验候选镜像和向量表
    BACKING_UP --> BACKUP_READY: 备份完整应用并回读校验
    BACKUP_READY --> INSTALLING: 写入安装状态后擦除应用扇区
    INSTALLING --> TRIAL: 新应用写入并回读 CRC32 成功
    TRIAL --> CONFIRMED: 应用启动后 8 秒确认
    INSTALLING --> ROLLBACK: 安装失败或安装期间复位
    TRIAL --> ROLLBACK: 确认前复位
    ROLLBACK --> FAILED: 旧应用恢复并通过 CRC32 校验
    FAILED --> RECEIVING: 开始下一次升级
    RECEIVING --> CONFIRMED: 收到 CANCEL
```

元数据采用 A/B 扇区交替写入：先擦除非活动副本，写入新序号和 CRC，再读回验证。写入失败时旧副本仍可用。

引导程序只在候选镜像、应用向量和备份数据都通过检查后才擦除应用扇区。复位发生在备份阶段时，原应用区仍完整，可以重做备份；复位发生在内部应用区安装或试运行阶段时，引导程序从 QSPI 恢复旧镜像。新应用运行 8 秒后，OTA 任务写入 `CONFIRMED` 状态。

## USART1 帧格式

所有整数使用 little-endian。每个请求帧由以下字段组成：

| 字段 | 长度 | 说明 |
|------|------|------|
| Sync | 2 字节 | `A5 5A` |
| Version | 1 字节 | 当前为 1 |
| Type | 1 字节 | BEGIN=1、DATA=2、END=3、CANCEL=4 |
| Sequence | 4 字节 | DATA 从 0 开始递增 |
| Length | 2 字节 | payload 长度，最大 256 |
| Payload | 0–256 字节 | 命令数据 |
| CRC16 | 2 字节 | CRC-16/CCITT，覆盖 Version 到 Payload，不覆盖 Sync |

BEGIN 的 payload 是 `image_size:uint32, image_crc32:uint32`。DATA 每帧最多承载 256 字节，末帧按剩余长度发送。END 的 sequence 等于 DATA 帧数。CANCEL 放弃当前 staging。

设备响应使用相同帧结构，Type 为 `0x80`、payload 长度为 1。状态码 0 表示成功；其他状态表示帧格式、状态、序号、Flash 或镜像错误。数据帧按页写入并回读比对；END 再校验整幅镜像 CRC32。

CRC 检查可发现传输损坏，不能鉴别固件发布者。当前升级流程没有数字签名验证；量产发布应增加离线签名和 bootloader 公钥验签。

## 构建、烧录和上传

依赖：CMake 3.22+、Ninja、GNU Arm Embedded Toolchain、OpenOCD、ST-Link 驱动和 Python 3。

```powershell
cmake --preset Release
cmake --build --preset Release --parallel
cmake --build build/Release --target flash-all
```

`flash-all` 先写入 128 KiB 常驻 bootloader，再写入链接在 `0x08020000` 的应用。已安装 bootloader 后，调试下载可使用 `flash-app`。

```powershell
python -m pip install pyserial
python scripts/ota_serial.py COM9 build/Release/F767IGT6-RTOS-LVGL-LCD-DCMI.bin
```

上传期间 USART1 只承载升级帧和确认响应。升级失败时保留当前应用；完整镜像进入 staging 并通过验证后，设备复位并由 bootloader 安装。

## 实机验收项

1. J-Link RTT Viewer 能识别 `SEGGER RTT` 控制块，并连续读取通道 0 的启动、相机、传感器和错误日志。
2. USART1 终端不再出现调试文本；USART2 的 RS485/Modbus 和 TTS 通信保持正常。
3. 用 ST-Link/OpenOCD 首次写入 bootloader 与应用，复位后应用从 `0x08020000` 启动。
4. 使用串口脚本上传有效镜像，观察进度、设备复位、应用启动确认和版本运行。
5. 分别在 staging 擦除、数据写入、bootloader 备份和应用安装阶段断电；重启后确认原应用可启动或由 bootloader 完成回滚。
6. 注入错误 CRC、错误 sequence、截断包、超出 896 KiB 的镜像和 QSPI 无响应，确认设备拒绝升级且不擦除当前应用。

以上硬件行为尚未在目标板上验证。应用链接地址和首次安装流程变更后，必须在目标板完成验收再投入现场升级。
