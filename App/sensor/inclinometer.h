#ifndef __INCLINOMETER_H
#define __INCLINOMETER_H

#include "main.h"
#include "modbus_rtu.h"

/* ============================================================================
 * SD123-DA01-R4 RS485 双轴倾角变送器（Modbus-RTU 从站）
 * 依据：《RS485 倾角传感器产品使用说明书 V1.0》
 * ----------------------------------------------------------------------------
 * 一次读取 2 个连续保持寄存器（地址及量纲均经 USB-RS485 动态倾斜验证）：
 *   0x0203 : X 轴倾角 int16，有符号，1 LSB = 0.01°
 *   0x0204 : Y 轴倾角 int16，有符号，1 LSB = 0.01°
 *
 * 手册 3.3 配置寄存器：
 *   0x0100 : 设备地址 1~254（出厂 1）
 *   0x0101 : 波特率 0=1200 1=2400 2=4800 3=9600(默认) 4=57600 5=115200
 *   0x0102 : 校验 0=None 1=Even 3=Odd
 *   0x0207 : 安装方式 05H=水平(默认) 06H=垂直
 *   0x0208 : 倾角模块校准，写 07H = 零点校准
 *
 * 解析返回值：0=成功；-1=设备离线/事务失败；-2=应答长度不足
 * ==========================================================================*/

#define INC_SLAVE_ADDR      3U       /* 目标站号（手册 0x0100 可写，出厂 1；3 未被占用） */
#define INC_BAUD_RATE       9600U

#define INC_REG_X           0x0203U
#define INC_REG_Y           0x0204U
#define INC_REG_COUNT       2U

#define INC_REG_ADDR        0x0100U  /* 设备地址 1~254 */
#define INC_REG_BAUD        0x0101U  /* 默认 3 = 9600 */
#define INC_REG_PARITY      0x0102U  /* 默认 0 = None */
#define INC_REG_MOUNT       0x0207U  /* 05=水平(默认) 06=垂直 */
#define INC_REG_ZERO        0x0208U  /* 写 07H 零点校准 */

#define INC_FACTORY_ADDR    1U       /* 出厂默认站号 */

/* 1=上电自动把站号从 1 迁到 INC_SLAVE_ADDR（写 0x0100）。
 * 改址时总线上**只能接倾角**：温湿度出厂也是站号 1，会抢答导致误判/误写。
 * 成功一次后改成 0，避免每次上电都去碰地址寄存器。 */
#define INC_PROVISION_EN    1U

#define INC_RAW_LSB_DIV     100      /* 倾角 1 LSB = 1/100 度 (0.01°) */

#define INC_PERIOD_MS       500U
#define INC_TIMEOUT_MS      300U

/* 把原始值换算成"0.01 度"单位：raw * (100 / INC_RAW_LSB_DIV) */
#define INC_X100_PER_RAW    (100 / INC_RAW_LSB_DIV)

typedef struct
{
    uint8_t  online;     /* 1=最近一次 Modbus 通讯正常 */
    int16_t  raw_x;      /* X 轴原始值 */
    int16_t  raw_y;      /* Y 轴原始值 */
    int16_t  x100;       /* X 轴倾角, 单位 0.01° */
    int16_t  y100;       /* Y 轴倾角, 单位 0.01° */
    uint32_t seq;        /* 对应事务序号 */
} IncData_t;

int  Inc_Parse(const MbSlot_t *slot, IncData_t *out);

/* 站号迁移：1 -> INC_SLAVE_ADDR（调用前 RS485 已初始化） */
void Inc_ProvisionAddr(void);

#endif
