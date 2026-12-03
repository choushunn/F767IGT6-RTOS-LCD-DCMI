#ifndef __TTS_CX815S_H
#define __TTS_CX815S_H

#include "main.h"

/* ============================================================================
 * CORX CX-815S 语音合成播报器（RS485，9600-8-N-1）
 * 依据：产品手册 V1.0.2 + 485 语音产品 Modbus RTU 对接协议 V1.0.1
 * ----------------------------------------------------------------------------
 * 1. 出厂默认是“字符串（私有）协议”，没有站号。此时收到以 0x04 开头的
 *    Modbus 帧，会被当成“读取继电器状态”指令，只回 2 字节 04 00，
 *    从而干扰同一总线上的其它从站，所以上电必须先切到 Modbus RTU。
 * 2. 切协议：字符串协议下发 CC DD BB 01，模块回 4F 4B 21(OK!)；
 *    切换后 Modbus 站号默认 01。
 * 3. 站号：字符串协议下发 CC DD 55 N，或 Modbus 06 功能码写寄存器 0x0037。
 *    本工程总线已占用 1(GPS/倾角/温湿度) 与 4(风速)，故 TTS 用 5。
 * 4. 参数寄存器（06 写单个寄存器，应答为请求原帧回显）：
 *      0x0032 音量 1~10(默认 5)     0x0033 语速 1~10(默认 5)
 *      0x0034 语调 1~10(默认 5)     0x0035 发音人 1~6
 *      0x0036 数字播报方式 0/1/2    0x0037 站号 1~255
 *      0x0038 波特率码 01=1200 04=9600 09=115200
 * 5. 语音输出：10 功能码从 0x9C41 起连续写寄存器，一次至少 2 个寄存器；
 *    内容为 GB2312 字节流（手册上限 500 字节，本驱动限 128 字节）。
 * 6. 读播报状态：01 功能码从线圈 0x0000 起读 3 个，
 *    返回数据 bit3=正在播报（0x08），bit1/bit2=两路继电器状态。
 *    注意 03 功能码读参数仅 CX-830S-485 支持，CX-815S 不能用 03 去读。
 *
 * 所有函数返回 0=成功，<0=失败。
 * ==========================================================================*/

#define TTS_SLAVE_ADDR      5U          /* Modbus 站号，避开 1 与 4 */
#define TTS_BAUD_RATE       9600U

#define TTS_REG_STATUS      0x0000U     /* 01 功能码从继电器0起读 */
#define TTS_STATUS_COUNT    3U          /* 手册固定读取 3 个线圈 */
#define TTS_STATUS_BUSY     0x08U       /* 返回数据 bit3=正在播报 */
#define TTS_REG_STATUS_DIRECT  0x0002U  /* 部分固件支持直接读播报状态 */
#define TTS_STATUS_DIRECT_COUNT 1U
#define TTS_STATUS_DIRECT_BUSY  0x01U
#define TTS_REG_VOLUME      0x0032U     /* 音量 1~10 */
#define TTS_REG_SPEED       0x0033U     /* 语速 1~10 */
#define TTS_REG_PITCH       0x0034U     /* 语调 1~10 */
#define TTS_REG_SPEAKER     0x0035U     /* 发音人 1~6 */
#define TTS_REG_NUM_MODE    0x0036U     /* 数字播报方式 */
#define TTS_REG_ADDR        0x0037U     /* 站号 */
#define TTS_REG_BAUD        0x0038U     /* 波特率码 */
#define TTS_REG_TEXT        0x9C41U     /* 语音输出（10 功能码写入） */

#define TTS_MAX_BYTES       128U        /* 单条播报内容上限（GB2312 字节数） */
#define TTS_MAX_REG         (TTS_MAX_BYTES / 2U)

#define TTS_VOLUME_MIN      1U
#define TTS_VOLUME_MAX      10U

#define TTS_SPEED_MIN       1U
#define TTS_SPEED_MAX       10U

#define TTS_PITCH_MIN       1U
#define TTS_PITCH_MAX       10U

/* 启动时探测模块并按需切换协议/站号。保留模块已保存的音量、语速和语调。 */
int  Tts_Init(void);

/* 离线只读探测站号 5/1，不写配置、不做全地址扫描。 */
int  Tts_TryReconnect(void);

/* 以下接口写模块配置寄存器，可能消耗模块内部 Flash 寿命；仅在用户明确调整时调用。 */
int  Tts_SetVolume(uint8_t vol);    /* 1~10 */
int  Tts_SetSpeed(uint8_t speed);   /* 1~10 */
int  Tts_SetPitch(uint8_t pitch);   /* 1~10 */

/* 读播报状态（01 功能码读线圈 0x0000~0x0002）：*busy 1=正在播报。
 * 返回 0=读成功，<0=无应答/帧错；这是判断模块在线的权威依据。 */
int  Tts_ReadStatus(uint8_t *busy);

/* 在线巡检：读一次播报状态线圈，不打印状态行。
 * 返回 0=在线，<0=无应答。主循环周期调用，用于发现模块断电/掉线。 */
int  Tts_Ping(void);

/* 读取播报忙状态且不打印日志。返回 0=查询成功，<0=无应答。 */
int  Tts_IsBusy(uint8_t *busy);

/* 播报 GB2312 文本：len 为字节数，内部按大端打包成寄存器后连续写入。
 * 内容过长会截断到 TTS_MAX_BYTES；不足 2 个寄存器时补零。 */
int  Tts_PlayText(const uint8_t *gb2312_text, uint16_t len);

#endif
