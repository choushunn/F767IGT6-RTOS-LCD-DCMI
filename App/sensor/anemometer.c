#include "anemometer.h"
#include "FreeRTOS.h"
#include "task.h"
#include "rs485_port.h"
#include "uart/app_uart.h"

/* 取第 idx 个寄存器的无符号 16 位值（应答帧前 3 字节是 addr/func/bytecount） */
static uint16_t Wind_Reg(const uint8_t *resp, uint16_t idx)
{
    return (uint16_t)(((uint16_t)resp[3U + 2U * idx] << 8) |
                       (uint16_t)resp[4U + 2U * idx]);
}

int Wind_Parse(const MbSlot_t *slot, WindData_t *out)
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

    expect = (uint16_t)(5U + 2U * WIND_REG_COUNT);
    if (slot->rx_len != expect)
    {
        out->online = 0U;
        return -2;
    }

    out->speed_x10 = Wind_Reg(slot->resp, 0U);

    AppUart_Printf("[wind] %u.%u m/s\r\n",
                   (unsigned)(out->speed_x10 / 10U),
                   (unsigned)(out->speed_x10 % 10U));

    out->online = 1U;

    return 0;
}

/* ============================================================================
 * 上电扫描：用 0x03 读 0x0000 逐波特率、逐站号试探，命中即返回实际参数。
 * 目的：区分"帧/寄存器写错"与"设备参数不是出厂值"。
 *   - 打印的请求帧必须与手册示例一致：01 03 00 00 00 01 84 0A
 *   - 9600 只认风速专用站号 4（1=温湿度 2=GPS 3=倾角 5=TTS 均已占用）
 * 命中后立即返回，未命中则扫完 2400~115200 × 站号 1~8（约 1.6s）。
 * ==========================================================================*/
#define WIND_SWEEP_ADDR_MAX   8U
#define WIND_SWEEP_SKIP_TTS   5U    /* CX-815S TTS 占用站号 5：它会应答 03 读寄存器，必须跳过 */

static const uint32_t s_wind_baud_tab[] =
{
    2400U, 4800U, 9600U, 19200U, 38400U, 57600U, 115200U
};

static uint16_t Wind_CRC16(const uint8_t *buf, uint16_t len)
{
    uint16_t crc = 0xFFFFU;
    uint16_t i;
    uint8_t  b;

    for (i = 0U; i < len; i++)
    {
        crc ^= buf[i];
        for (b = 0U; b < 8U; b++)
        {
            crc = ((crc & 0x0001U) != 0U) ? (uint16_t)((crc >> 1) ^ 0xA001U)
                                          : (uint16_t)(crc >> 1);
        }
    }
    return crc;
}

static uint16_t Wind_ProbeOnce(uint32_t baud, uint8_t addr)
{
    uint8_t  req[8];
    uint8_t  resp[16];
    uint16_t crc;
    uint16_t len = 0U;
    uint16_t n;
    uint32_t wait;
    uint32_t t0;

    RS485_SetBaud(baud);

    req[0] = addr;
    req[1] = 0x03U;
    req[2] = 0U;
    req[3] = 0U;
    req[4] = 0U;
    req[5] = 1U;
    crc    = Wind_CRC16(req, 6U);
    req[6] = (uint8_t)(crc & 0xFFU);
    req[7] = (uint8_t)(crc >> 8);

    RS485_ClearRx();
    if (RS485_Send(req, sizeof(req)) != 0)
    {
        return 0U;
    }

    /* 等够 15 字节(8 请求 + 7 应答)在线上传输的时间 */
    wait = ((15U * 11U * 1000U) / baud) + 10U;
    if (wait < 20U) { wait = 20U; }

    t0 = HAL_GetTick();
    while ((HAL_GetTick() - t0) < wait)
    {
        n = RS485_ReadRx(&resp[len], (uint16_t)(sizeof(resp) - len));
        if (n > 0U) { len = (uint16_t)(len + n); }
        vTaskDelay(pdMS_TO_TICKS(1U));
    }

    /* Accept only a valid read reply: addr+03+02+data(2B)+CRC(lo first).
     * Other devices on the bus may reply with 2 bytes (CX-815S string mode)
     * or an exception frame; anything else must not count as a hit. */
    if (len != 7U) { return 0U; }
    if ((resp[0] != addr) || (resp[1] != 0x03U) || (resp[2] != 0x02U)) { return 0U; }
    crc = Wind_CRC16(resp, 5U);
    if ((resp[5] != (uint8_t)(crc & 0xFFU)) || (resp[6] != (uint8_t)(crc >> 8))) { return 0U; }

    return len;
}

static int Wind_Sweep(uint32_t *found_baud, uint8_t *found_addr)
{
    uint8_t  i;
    uint8_t  a;
    uint8_t  req[8];
    uint16_t crc;

    if ((found_baud == 0) || (found_addr == 0))
    {
        return -1;
    }

    /* 打印一帧"标准请求"，用来核对寄存器与 CRC 是否与手册一致 */
    req[0] = 1U; req[1] = 0x03U; req[2] = 0U; req[3] = 0U; req[4] = 0U; req[5] = 1U;
    crc    = Wind_CRC16(req, 6U);
    AppUart_Printf("[wind] probe frame: 01 03 00 00 00 01 %02X %02X\r\n",
                   (unsigned)(crc & 0xFFU), (unsigned)(crc >> 8));

    for (i = 0U; i < (uint8_t)(sizeof(s_wind_baud_tab) / sizeof(s_wind_baud_tab[0])); i++)
    {
        for (a = 1U; a <= WIND_SWEEP_ADDR_MAX; a++)
        {
            /* 9600 总线上 1=温湿度、2=GPS、3=倾角、5=TTS 都已占用，
             * 扫描只认风速专用站号 4。否则这些设备会对 03 读 0x0000 应答，
             * 被误判成风速并遭误写站号/波特率。 */
            if ((s_wind_baud_tab[i] == WIND_BAUD_RATE) && (a != WIND_SLAVE_ADDR))
            {
                continue;
            }

            if (Wind_ProbeOnce(s_wind_baud_tab[i], a) > 0U)
            {
                *found_baud = s_wind_baud_tab[i];
                *found_addr = a;
                AppUart_Printf("[wind] sweep hit: baud=%lu addr=%u\r\n",
                               (unsigned long)(*found_baud), (unsigned)a);
                RS485_SetBaud(WIND_BAUD_RATE);
                return 0;
            }
        }
    }

    RS485_SetBaud(WIND_BAUD_RATE);
    AppUart_Printf("[wind] sweep: no reply on 2400~115200, addr 1~8\r\n");
    return -1;
}

/* ============================================================================
 * 上电整改站号/波特率：出厂 4800-8-N-1/站号1 -> 9600-8-N-1/WIND_SLAVE_ADDR
 * ----------------------------------------------------------------------------
 * 关键点：本设备"写站号立即生效"。因此写完 0x07D0 后必须改用新站号通信，
 * 否则后续帧发给旧站号会静默丢失（曾导致设备停在 4800/新站号 的中间态）。
 * 流程：
 *   1) 扫描出设备当前 波特率/站号
 *   2) 写 0x07D0 = 新站号
 *   3) 用新站号探测；不通则回退旧站号（兼容"重启后生效"的固件）
 *   4) 在能通的站号上写 0x07D1 = 2(9600)，最后切回 9600 并实测一次读
 * 调用时机：RS485_Init 之后、Mb_Init 之前。
 * ==========================================================================*/
void Wind_ProvisionBaud(void)
{
#if WIND_PROVISION_EN
    uint32_t baud = 4800U;
    uint8_t  addr = 1U;
    uint8_t  cur;
    uint16_t len;

    if (Wind_Sweep(&baud, &addr) != 0)
    {
        AppUart_Printf("[wind] provision fail: 总线上无风速变送器应答\r\n");
        return;
    }

    /* 双保险：站号 5 是 CX-815S TTS，绝不能向它写站号/波特率寄存器 */
    if (addr == WIND_SWEEP_SKIP_TTS)
    {
        AppUart_Printf("[wind] provision skip: addr5 is TTS, not anemometer\r\n");
        return;
    }

    if ((baud == WIND_BAUD_RATE) && (addr == WIND_SLAVE_ADDR))
    {
        AppUart_Printf("[wind] provision skip: 已是 addr=%u %lu-8-N-1\r\n",
                       (unsigned)addr, (unsigned long)baud);
        return;
    }

    /* 1) 改站号（本设备立即生效，应答照常回在旧站号上） */
    RS485_SetBaud(baud);
    (void)Mb_WriteSingle(addr, WIND_REG_ADDR, WIND_SLAVE_ADDR);

    /* 2) 跟随新站号；若固件需重启才生效，则回退旧站号继续 */
    cur = (Wind_ProbeOnce(baud, WIND_SLAVE_ADDR) > 0U) ? WIND_SLAVE_ADDR : addr;

    /* 3) 写波特率（部分固件写完立刻切率，应答可能是乱码，忽略返回值） */
    (void)Mb_WriteSingle(cur, WIND_REG_BAUD, 2U);   /* 2 = 9600bit/s */

    /* 4) 切 9600 实测一次读：有字节即视为整改成功 */
    len = Wind_ProbeOnce(WIND_BAUD_RATE, WIND_SLAVE_ADDR);
    if (len > 0U)
    {
        AppUart_Printf("[wind] provision ok: addr=%u 9600-8-N-1 (set WIND_PROVISION_EN to 0 to skip)\r\n",
                       (unsigned)WIND_SLAVE_ADDR);
        return;
    }

    /* 5) 兜底：站号已改但波特率未生效（仍是旧波特率） */
    len = Wind_ProbeOnce(baud, WIND_SLAVE_ADDR);
    if (len > 0U)
    {
        AppUart_Printf("[wind] provision part: addr=%u 仍为 %lu-8-N-1，请给变送器断电重启\r\n",
                       (unsigned)WIND_SLAVE_ADDR, (unsigned long)baud);
    }
    else
    {
        AppUart_Printf("[wind] provision fail: addr=%u 无应答（请断电重启变送器后复位）\r\n",
                       (unsigned)WIND_SLAVE_ADDR);
    }
    RS485_SetBaud(WIND_BAUD_RATE);
#endif
}
