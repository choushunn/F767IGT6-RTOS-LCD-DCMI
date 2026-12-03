#include "inclinometer.h"
#include "uart/app_uart.h"

/* 取第 idx 个寄存器的值（应答帧前 3 字节是 addr/func/bytecount） */
static uint16_t Inc_Reg(const uint8_t *resp, uint16_t idx)
{
    return (uint16_t)(((uint16_t)resp[3U + 2U * idx] << 8) |
                       (uint16_t)resp[4U + 2U * idx]);
}

int Inc_Parse(const MbSlot_t *slot, IncData_t *out)
{
    uint16_t expect;
    int16_t  rx, ry;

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

    expect = (uint16_t)(5U + 2U * INC_REG_COUNT);
    if (slot->rx_len != expect)
    {
        out->online = 0U;
        return -2;
    }

    rx = (int16_t)Inc_Reg(slot->resp, 0U);
    ry = (int16_t)Inc_Reg(slot->resp, 1U);

    out->raw_x  = rx;
    out->raw_y  = ry;
    out->x100   = (int16_t)(rx * INC_X100_PER_RAW);
    out->y100   = (int16_t)(ry * INC_X100_PER_RAW);
    out->online = 1U;

    return 0;
}

/* ============================================================================
 * 站号迁移：出厂 1 -> INC_SLAVE_ADDR（手册 3.6：写地址寄存器 0x0100）
 * ----------------------------------------------------------------------------
 * 前提：总线上只能接倾角。温湿度出厂同样是站号 1，会同时应答，
 *       导致读 0x0203 失败或把地址写到错误设备上。
 * 流程：
 *   1) 已在目标站号 -> 跳过；
 *   2) 旧站号 1 能读到 0x0203 -> 写 0x0100 = 新站号；
 *   3) 用新站号读 0x0203 验证；不通则提示断电重启。
 * 调用时机：RS485_Init 之后、Mb_Init 之前。
 * ==========================================================================*/
void Inc_ProvisionAddr(void)
{
#if (INC_PROVISION_EN != 0U)
    uint16_t v = 0U;

    /* 1) 已经在目标站号？ */
    if (Mb_ReadRegs(INC_SLAVE_ADDR, INC_REG_X, 1U, &v) == 0)
    {
        AppUart_Printf("[inc] provision skip: already addr=%u\r\n",
                       (unsigned)INC_SLAVE_ADDR);
        return;
    }

    /* 2) 身份确认：手册 0x0100 在站号 1 上应读出 1。
     *    温湿度没有这个寄存器（返回异常帧），可避免误把地址写到温湿度上。 */
    if (Mb_ReadRegs(INC_FACTORY_ADDR, INC_REG_ADDR, 1U, &v) != 0)
    {
        AppUart_Printf("[inc] provision fail: addr1 no reply to 0x0100 (not inclinometer?)\r\n");
        return;
    }
    if (v != (uint16_t)INC_FACTORY_ADDR)
    {
        AppUart_Printf("[inc] provision skip: 0x0100=%u, not inclinometer (expect 1)\r\n",
                       (unsigned)v);
        return;
    }

    /* 3) 读一次角度仅用于日志 */
    (void)Mb_ReadRegs(INC_FACTORY_ADDR, INC_REG_X, 1U, &v);
    AppUart_Printf("[inc] found at addr1 x_raw=%u, move to %u\r\n",
                   (unsigned)v, (unsigned)INC_SLAVE_ADDR);

    /* 4) 写地址寄存器 0x0100 */
    if (Mb_WriteSingle(INC_FACTORY_ADDR, INC_REG_ADDR, INC_SLAVE_ADDR) != 0)
    {
        AppUart_Printf("[inc] provision fail: write 0x0100 failed\r\n");
        return;
    }
    HAL_Delay(100U);

    /* 5) 新站号验证 */
    if (Mb_ReadRegs(INC_SLAVE_ADDR, INC_REG_X, 1U, &v) == 0)
    {
        AppUart_Printf("[inc] provision ok: addr %u -> %u (x_raw=%u)\r\n",
                       (unsigned)INC_FACTORY_ADDR, (unsigned)INC_SLAVE_ADDR,
                       (unsigned)v);
        return;
    }

    /* 6) 兜底：地址已写但新站号不通，可能需断电重启 */
    if (Mb_ReadRegs(INC_FACTORY_ADDR, INC_REG_X, 1U, &v) == 0)
    {
        AppUart_Printf("[inc] addr written, still on 1: power-cycle the sensor\r\n");
    }
    else
    {
        AppUart_Printf("[inc] provision fail: no reply on new addr, power-cycle\r\n");
    }
#endif
}
