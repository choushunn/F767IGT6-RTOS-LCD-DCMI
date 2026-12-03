#ifndef __WEATHER_H
#define __WEATHER_H

#include "main.h"
#include "modbus_rtu.h"

/* ============================================================================
 * TAS-WSQY-R00020 大气压力温湿度传感器（RS485 Modbus-RTU 从站）
 * ----------------------------------------------------------------------------
 * 寄存器映射（实测确认，与 ZTS 手册不同）：
 *   站号出厂默认 1，功能码 0x03；
 *   一次 0x03 读取 17 个寄存器（0x0000~0x0010）：
 *     WTH_REG_HUM   : 0x0000, uint16, 1 LSB = 0.1 %RH
 *     WTH_REG_TEMP  : 0x0001, int16,  1 LSB = 0.1 °C（负温用补码）
 *     WTH_REG_PRESS : 0x0010, uint16, 1 LSB = 0.1 hPa（实测 9829 → 982.9 hPa）
 *   0x0002~0x000F 大部分为 0（0x000D 有未知变化值，非气压）
 *
 * 解析返回值：0=成功；-1=设备离线/事务失败；-2=应答长度不符
 * ==========================================================================*/

#define WTH_SLAVE_ADDR      1U          /* 出厂默认站号 1 */
#define WTH_BAUD_RATE       9600U

#define WTH_REG_HUM         0x0000U
#define WTH_REG_TEMP        0x0001U
#define WTH_REG_PRESS       0x0010U     /* 气压实际在 0x0010，单位 0.1 hPa */
#define WTH_REG_COUNT       17U         /* 0x0000~0x0010 连续读，覆盖温湿度+气压 */
#define WTH_REG_START       WTH_REG_HUM

#define WTH_PERIOD_MS       1000U
#define WTH_TIMEOUT_MS      300U

typedef struct
{
    uint8_t  online;      /* 1=最近一次 Modbus 通讯正常 */
    int16_t  temp_x10;    /* 温度，单位 0.1 °C */
    uint16_t hum_x10;     /* 湿度，单位 0.1 %RH */
    uint16_t press_x10;   /* 大气压，单位 0.1 hPa */
    uint32_t seq;         /* 对应事务序号 */
} WeatherData_t;

int Wth_Parse(const MbSlot_t *slot, WeatherData_t *out);

#endif
