#include "weather.h"
#include "uart/app_uart.h"

/* 取第 idx 个寄存器的无符号 16 位值（应答帧前 3 字节是 addr/func/bytecount） */
static uint16_t Wth_Reg(const uint8_t *resp, uint16_t idx)
{
    return (uint16_t)(((uint16_t)resp[3U + 2U * idx] << 8) |
                       (uint16_t)resp[4U + 2U * idx]);
}

int Wth_Parse(const MbSlot_t *slot, WeatherData_t *out)
{
    uint16_t expect;

    if (slot == 0 || out == 0)
    {
        return -1;
    }

    out->seq = slot->seq;

    if ((slot->result != MB_RES_OK) || (slot->online == 0U))
    {
        out->online = 0U;
        return -1;
    }

    expect = (uint16_t)(5U + 2U * WTH_REG_COUNT);
    if (slot->rx_len != expect)
    {
        out->online = 0U;
        return -2;
    }

    /* 寄存器映射：
     *   idx0  (0x0000) = 湿度，LSB=0.1%RH
     *   idx1  (0x0001) = 温度(有符号)，LSB=0.1°C
     *   idx16 (0x0010) = 大气压，LSB=0.1 hPa
     * 温湿度直接存入 x10 字段；气压原值即 0.1 hPa，直接存入 press_x10。 */
    out->hum_x10   = Wth_Reg(slot->resp, 0U);
    out->temp_x10  = (int16_t)Wth_Reg(slot->resp, 1U);
    out->press_x10 = Wth_Reg(slot->resp, WTH_REG_PRESS - WTH_REG_START);

    AppUart_Printf("[wth] t=%d h=%u p=%u (0.1 unit)\r\n",
                   (int)out->temp_x10, (unsigned)out->hum_x10,
                   (unsigned)out->press_x10);

    out->online = 1U;

    return 0;
}
