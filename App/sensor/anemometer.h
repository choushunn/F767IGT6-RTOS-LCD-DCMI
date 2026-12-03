#ifndef __ANEMOMETER_H
#define __ANEMOMETER_H

#include "main.h"
#include "modbus_rtu.h"

/* ============================================================================
 * 聚碳 SN-3000-FSJT-N01 风速变送器（RS485 Modbus-RTU 从站）
 * ----------------------------------------------------------------------------
 * 手册要点：
 *   出厂默认：站号 1、4800-8-N-1（与总线 9600 不符，上电自动整改）
 *   支持功能码 0x03/0x04（读取用 0x03 保持寄存器）；
 *   16 位数据高字节在前，CRC 低字节在前
 * 寄存器映射：
 *   WIND_REG_SPEED : 0x0000, 瞬时风速，上传值 = 真实值 x10（1 LSB = 0.1 m/s），
 *                    量程 0~70 m/s，分辨率 0.1 m/s
 *   WIND_REG_ADDR  : 0x07D0, 设备地址 1~254（0x06/0x10 可写）
 *   WIND_REG_BAUD  : 0x07D1, 波特率码 0=2400 1=4800 2=9600 3=19200
 *                    4=38400 5=57600 6=115200 7=1200（0x06/0x10 可写）
 * 整改策略：上电先切 4800，用出厂站号 1 写 0x07D0=WIND_SLAVE_ADDR、
 *           0x07D1=2(9600)，再切回 9600，此后并入现有总线轮询槽位 3。
 *           整改成功一次后，把 WIND_PROVISION_EN 改 0 跳过整改。
 * 解析返回值：0=成功；-1=设备离线/事务失败；-2=应答长度不符
 * ==========================================================================*/

#define WIND_SLAVE_ADDR     4U          /* 整改后站号（1/2 已被现有设备占用，取 4） */
#define WIND_BAUD_RATE      9600U       /* 整改后波特率，并入现有 485 总线 */

#define WIND_REG_SPEED      0x0000U
#define WIND_REG_ADDR       0x07D0U
#define WIND_REG_BAUD       0x07D1U
#define WIND_REG_START      WIND_REG_SPEED
#define WIND_REG_COUNT      1U

#define WIND_PERIOD_MS      1000U
#define WIND_TIMEOUT_MS     300U

/* 1=上电自动整改站号/波特率（出厂态首次接入时用）；
 * 整改成功一次后改 0，可省去每次上电的 4800 写帧（整改失败也不影响正常轮询） */
#define WIND_PROVISION_EN   1U

typedef struct
{
    uint8_t  online;     /* 1=最近一次 Modbus 通讯正常 */
    uint16_t speed_x10;  /* 风速，单位 0.1 m/s */
    uint32_t seq;        /* 对应事务序号 */
} WindData_t;

int  Wind_Parse(const MbSlot_t *slot, WindData_t *out);
void Wind_ProvisionBaud(void);

#endif
