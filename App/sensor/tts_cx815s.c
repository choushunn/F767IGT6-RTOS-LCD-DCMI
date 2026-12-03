#include "tts_cx815s.h"
#include "FreeRTOS.h"
#include "task.h"
#include "modbus_rtu.h"
#include "rs485_port.h"
#include "uart/app_uart.h"

#define TTS_CMD_TIMEOUT_MS  120U

/* 当前实际生效的站号：出厂是 01，改成 5 后可能需断电重启才生效，
 * 因此运行期用这个变量，而不是写死 TTS_SLAVE_ADDR。 */
static uint8_t s_tts_addr = TTS_SLAVE_ADDR;

/* 0=手册 3 线圈格式，1=直接读取线圈 0x0002 的兼容格式 */
static uint8_t s_status_mode;

/* 字符串（私有）协议指令 */
static const uint8_t k_tts_set_modbus[] = {0xCCU, 0xDDU, 0xBBU, 0x01U};
static const uint8_t k_tts_set_addr[]   = {0xCCU, 0xDDU, 0x55U, TTS_SLAVE_ADDR};

/* 发一条指令并把收到的原始字节打印出来。
 * 用途：现场没有 USB-485 时，靠 MCU 自己判断"模块到底回没回、回了什么"。 */
static uint16_t Tts_RawCmd(const uint8_t *cmd, uint16_t len,
                           uint8_t *rx, uint16_t max)
{
    uint16_t n = 0U;
    uint16_t i;
    uint32_t t0;

    Mb_WaitIdle(150U);          /* 避免与传感器轮询事务抢总线 */
    RS485_ClearRx();
    if (RS485_Send(cmd, len) != 0)
    {
        AppUart_Printf("[tts] raw send FAIL\r\n");
        return 0U;
    }

    t0 = HAL_GetTick();
    while ((HAL_GetTick() - t0) < TTS_CMD_TIMEOUT_MS)
    {
        n = (uint16_t)(n + RS485_ReadRx(&rx[n], (uint16_t)(max - n)));
        if (n >= max)
        {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1U));
    }

    AppUart_Printf("[tts] raw");
    for (i = 0U; (i < len) && (i < 6U); i++)
    {
        AppUart_Printf(" %02X", (unsigned)cmd[i]);
    }
    AppUart_Printf(" ->");
    if (n == 0U)
    {
        AppUart_Printf(" no reply\r\n");
    }
    else
    {
        for (i = 0U; (i < n) && (i < 8U); i++)
        {
            AppUart_Printf(" %02X", (unsigned)rx[i]);
        }
        AppUart_Printf(" (n=%u)\r\n", (unsigned)n);
    }
    return n;
}

/* 读协议模式：CC DD CC -> CC DD CC N（0=字符串，1=Modbus） */
static int Tts_ReadMode(uint8_t *mode)
{
    static const uint8_t k[] = {0xCCU, 0xDDU, 0xCCU};
    uint8_t  rx[8];
    uint16_t n = Tts_RawCmd(k, (uint16_t)sizeof(k), rx, (uint16_t)sizeof(rx));

    if ((n >= 4U) && (rx[0] == 0xCCU) && (rx[1] == 0xDDU) && (rx[2] == 0xCCU))
    {
        *mode = rx[3];
        return 0;
    }
    return -1;
}

/* 读设备地址：CC DD AA -> CC DD AA addr */
static int Tts_ReadAddr(uint8_t *addr)
{
    static const uint8_t k[] = {0xCCU, 0xDDU, 0xAAU};
    uint8_t  rx[8];
    uint16_t n = Tts_RawCmd(k, (uint16_t)sizeof(k), rx, (uint16_t)sizeof(rx));

    if ((n >= 4U) && (rx[0] == 0xCCU) && (rx[1] == 0xDDU) && (rx[2] == 0xAAU))
    {
        *addr = rx[3];
        return 0;
    }
    return -1;
}

/* 读继电器/播报状态：04 01 FF FF -> 04 N。
 * 字符串协议下最直接的"模块是否活着"探针。 */
static int Tts_ReadRelay(void)
{
    static const uint8_t k[] = {0x04U, 0x01U, 0xFFU, 0xFFU};
    uint8_t  rx[8];
    uint16_t n = Tts_RawCmd(k, (uint16_t)sizeof(k), rx, (uint16_t)sizeof(rx));

    return ((n >= 2U) && (rx[0] == 0x04U)) ? 0 : -1;
}

/* 发一条字符串协议指令，等待模块回 4F 4B 21(OK!)；0=收到确认 */
static int Tts_FreeCmd(const uint8_t *cmd, uint16_t len)
{
    uint8_t  rx[8];
    uint16_t n = 0U;
    uint32_t t0;
    int      ok = -1;

    RS485_ClearRx();
    if (RS485_Send(cmd, len) != 0)
    {
        return -1;
    }

    t0 = HAL_GetTick();
    while ((HAL_GetTick() - t0) < TTS_CMD_TIMEOUT_MS)
    {
        n = (uint16_t)(n + RS485_ReadRx(&rx[n], (uint16_t)(sizeof(rx) - n)));
        if (n >= 3U)
        {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1U));
    }

    if ((n >= 3U) && (rx[0] == 0x4FU) && (rx[1] == 0x4BU) && (rx[2] == 0x21U))
    {
        ok = 0;
    }

    AppUart_Printf("[tts] cmd %02X %02X %02X %02X -> %s\r\n",
                   (unsigned)cmd[0], (unsigned)cmd[1],
                   (unsigned)cmd[2], (unsigned)cmd[3],
                   (ok == 0) ? "OK" : "no reply");
    return ok;
}

/* 探测某个站号是否有 TTS 应答：只读播报状态线圈(无副作用)。
 * CX-815S 不支持 0x03 读参数，所以这里不能用通用 03 轮询。 */
static int Tts_Probe(uint8_t addr)
{
    uint8_t bits = 0U;

    if (Mb_ReadCoils(addr,
                     TTS_REG_STATUS,
                     TTS_STATUS_COUNT,
                     &bits) == 0)
    {
        s_status_mode = 0U;
        return 0;
    }

    if (Mb_ReadCoils(addr,
                     TTS_REG_STATUS_DIRECT,
                     TTS_STATUS_DIRECT_COUNT,
                     &bits) == 0)
    {
        s_status_mode = 1U;
        return 0;
    }

    return -1;
}

/* 在 Modbus 模式下扫描 2、6~16 号站（只读线圈，无副作用）。
 * 当前工程未接 GPS，站号 2 空闲；3/4 已被倾角和风速占用，5 是 TTS
 * 期望地址，因此跳过 3~5，避免把其它传感器误认成 TTS。 */
static int Tts_ScanAddr(uint8_t *found)
{
    uint8_t a;

    for (a = 2U; a <= 16U; a++)
    {
        if ((a >= 3U) && (a <= TTS_SLAVE_ADDR))
        {
            continue;
        }
        if (Tts_Probe(a) == 0)
        {
            *found = a;
            return 0;
        }
    }
    return -1;
}

/* 扫描字符串协议和 Modbus 的波特率/P6 极性/常见站号。
 * 找到非 9600 的在线链路时，先把模块恢复为 9600，便于与其它传感器共总线。 */
static int Tts_OpenTransport(uint8_t *mode, uint8_t *addr, uint8_t *high_is_tx)
{
    static const uint32_t bauds[] = {
        9600U, 115200U, 57600U, 38400U, 19200U, 4800U, 2400U, 1200U, 14400U
    };
    static const uint8_t addrs[] = {
        TTS_SLAVE_ADDR, 2U, 1U
    };
    static const uint8_t k_set_baud_9600[] = {
        0xCCU, 0xDDU, 0xF6U, 0x04U
    };
    uint8_t pi;
    uint8_t bi;
    uint8_t ai;
    uint8_t pol = 1U;
    uint32_t found_baud = TTS_BAUD_RATE;
    uint8_t found = 0U;

    for (pi = 0U; (pi < 2U) && (found == 0U); pi++)
    {
        pol = (pi == 0U) ? 1U : 0U;
        RS485_SetTxPolarity(pol);

        for (bi = 0U; (bi < (uint8_t)(sizeof(bauds) / sizeof(bauds[0]))) &&
                      (found == 0U); bi++)
        {
            RS485_SetBaud(bauds[bi]);
            HAL_Delay(30U);

            if (Tts_ReadMode(mode) == 0)
            {
                *addr = 0U;
                found_baud = bauds[bi];
                found = 1U;
                break;
            }

            for (ai = 0U; (ai < (uint8_t)(sizeof(addrs) / sizeof(addrs[0]))); ai++)
            {
                if (Tts_Probe(addrs[ai]) == 0)
                {
                    *mode = 1U;
                    *addr = addrs[ai];
                    found_baud = bauds[bi];
                    found = 1U;
                    break;
                }
            }
        }
    }

    if (found == 0U)
    {
        RS485_SetTxPolarity(RS485_DE_TX_LEVEL);
        RS485_SetBaud(TTS_BAUD_RATE);
        return -1;
    }

    *high_is_tx = pol;
    AppUart_Printf("[tts] transport mode=%s baud=%lu addr=%u p6_high_is_tx=%u\r\n",
                   (*mode == 0U) ? "string" : "modbus",
                   (unsigned long)found_baud,
                   (unsigned)*addr,
                   (unsigned)pol);

    if (found_baud != TTS_BAUD_RATE)
    {
        int r;

        if (*mode == 0U)
        {
            r = Tts_FreeCmd(k_set_baud_9600,
                            (uint16_t)sizeof(k_set_baud_9600));
        }
        else
        {
            r = Mb_WriteSingle(*addr, TTS_REG_BAUD, 4U);
        }
        if (r != 0)
        {
            AppUart_Printf("[tts] set baud 9600 FAIL: found=%lu\r\n",
                           (unsigned long)found_baud);
            RS485_SetTxPolarity(RS485_DE_TX_LEVEL);
            RS485_SetBaud(TTS_BAUD_RATE);
            return -1;
        }

        HAL_Delay(200U);
    }

    RS485_SetTxPolarity(*high_is_tx);
    RS485_SetBaud(TTS_BAUD_RATE);
    HAL_Delay(50U);
    return 0;
}

int Tts_Init(void)
{
    uint8_t mode  = 0xFFU;
    uint8_t faddr = 0U;
    uint8_t found = 0U;
    uint8_t high_is_tx = RS485_DE_TX_LEVEL;
    uint8_t discovered_addr = 0U;

    s_status_mode = 0U;

    /* ---------- 1. 先用自由协议探活并读回当前状态 ----------
     * 模块上电默认是字符串协议；如果之前已切到 Modbus，它会忽略这些指令。
     * 无论哪种情况，这一步都不会有副作用。 */
    if (Tts_OpenTransport(&mode, &discovered_addr, &high_is_tx) == 0)
    {
        if ((mode == 1U) && (discovered_addr != 0U))
        {
            s_tts_addr = discovered_addr;
        }
    }
    else
    {
        AppUart_Printf("[tts] no response on tested baud/polarity/address\r\n");
    }

    if (mode != 0xFFU)
    {
        AppUart_Printf("[tts] mode=%s\r\n", (mode == 0U) ? "string" : "modbus");
    }
    if (Tts_ReadAddr(&faddr) == 0)
    {
        AppUart_Printf("[tts] stored addr=%u\r\n", (unsigned)faddr);
    }
    (void)Tts_ReadRelay();

    /* ---------- 2. 需要时切到 Modbus，并把站号设为 5 ----------
     * CC DD 55/BB 在字符串协议下才生效；已在 Modbus 时无应答属正常。 */
    if (mode != 1U)
    {
        (void)Tts_FreeCmd(k_tts_set_addr, (uint16_t)sizeof(k_tts_set_addr));
        if (Tts_FreeCmd(k_tts_set_modbus, (uint16_t)sizeof(k_tts_set_modbus)) == 0)
        {
            AppUart_Printf("[tts] switched to Modbus RTU\r\n");
            HAL_Delay(200U);        /* 等模块内部完成协议栈切换 */
        }
    }
    else
    {
        AppUart_Printf("[tts] already Modbus, skip string cmd\r\n");
    }

    /* ---------- 3. Modbus 站号判定：5 -> 1 -> 扫描 2、6~16 ---------- */
    if (Tts_Probe(s_tts_addr) == 0)
    {
        /* Tts_OpenTransport 可能已经锁定到当前地址。 */
    }
    else if (Tts_Probe(TTS_SLAVE_ADDR) == 0)
    {
        s_tts_addr = TTS_SLAVE_ADDR;
    }
    else if (Tts_Probe(1U) == 0)
    {
        s_tts_addr = 1U;

        /* 站号 1 已被 GPS/倾角/温湿度占用，必须改成 5 */
        if (Mb_WriteSingle(1U, TTS_REG_ADDR, TTS_SLAVE_ADDR) == 0)
        {
            HAL_Delay(100U);
            if (Tts_Probe(TTS_SLAVE_ADDR) == 0)
            {
                s_tts_addr = TTS_SLAVE_ADDR;
                AppUart_Printf("[tts] addr 1 -> %u ok\r\n", (unsigned)TTS_SLAVE_ADDR);
            }
            else
            {
                AppUart_Printf("[tts] addr written as %u, power-cycle to apply\r\n",
                               (unsigned)TTS_SLAVE_ADDR);
            }
        }
        else
        {
            AppUart_Printf("[tts] set addr FAIL, stay on addr 1\r\n");
        }
    }
    else if (Tts_ScanAddr(&found) == 0)
    {
        s_tts_addr = found;
        AppUart_Printf("[tts] found at addr %u\r\n", (unsigned)found);
        if (found != TTS_SLAVE_ADDR)
        {
            if (Mb_WriteSingle(found, TTS_REG_ADDR, TTS_SLAVE_ADDR) == 0)
            {
                HAL_Delay(100U);
                if (Tts_Probe(TTS_SLAVE_ADDR) == 0)
                {
                    s_tts_addr = TTS_SLAVE_ADDR;
                    AppUart_Printf("[tts] addr %u -> %u ok\r\n",
                                   (unsigned)found,
                                   (unsigned)TTS_SLAVE_ADDR);
                }
                else if (Tts_Probe(found) == 0)
                {
                    AppUart_Printf("[tts] addr written, keeping %u until power-cycle\r\n",
                                   (unsigned)found);
                }
            }
        }
    }
    else
    {
        AppUart_Printf("[tts] init FAIL: 485 silent, check DC 9-26V power, A/B, GND\r\n");
        return -1;
    }

    AppUart_Printf("[tts] init ok addr=%u; saved audio parameters retained\r\n",
                   (unsigned)s_tts_addr);
    (void)Tts_ReadStatus(0);
    return 0;
}

/* 离线时只读探测两个站号，不切协议、不扫描、不写配置。 */
int Tts_TryReconnect(void)
{
    /* 离线轻量重连：只读探测，不写任何配置寄存器。
     * 原因：CX-815S 的配置寄存器写入消耗内部 Flash 擦写寿命，
     * 原版每 5 秒重连就写 3 次，离线 48 小时可轻松耗尽擦写次数。
     * 完整配置流程（地址/波特率/协议/默认参数）只在 Tts_Init 中执行。 */

    if (Tts_Probe(s_tts_addr) == 0)
    {
        /* 保留上次扫描命中的地址（例如模块尚未断电应用新站号）。 */
    }
    else if (Tts_Probe(TTS_SLAVE_ADDR) == 0)
    {
        s_tts_addr = TTS_SLAVE_ADDR;
    }
    else if (Tts_Probe(1U) == 0)
    {
        s_tts_addr = 1U;
    }
    else
    {
        return -1;
    }

    AppUart_Printf("[tts] reconnect ok addr=%u (read-only probe)\r\n",
                   (unsigned)s_tts_addr);
    return 0;
}

int Tts_SetVolume(uint8_t vol)
{
    if (vol < TTS_VOLUME_MIN) { vol = TTS_VOLUME_MIN; }
    if (vol > TTS_VOLUME_MAX) { vol = TTS_VOLUME_MAX; }
    return Mb_WriteSingle(s_tts_addr, TTS_REG_VOLUME, (uint16_t)vol);
}

int Tts_SetSpeed(uint8_t speed)
{
    if (speed < TTS_SPEED_MIN) { speed = TTS_SPEED_MIN; }
    if (speed > TTS_SPEED_MAX) { speed = TTS_SPEED_MAX; }
    return Mb_WriteSingle(s_tts_addr, TTS_REG_SPEED, (uint16_t)speed);
}

int Tts_SetPitch(uint8_t pitch)
{
    if (pitch < TTS_PITCH_MIN) { pitch = TTS_PITCH_MIN; }
    if (pitch > TTS_PITCH_MAX) { pitch = TTS_PITCH_MAX; }
    return Mb_WriteSingle(s_tts_addr, TTS_REG_PITCH, (uint16_t)pitch);
}

/* 在线巡检：只读一次播报状态线圈，无副作用，不打印状态行。
 * 主循环用它发现模块断电/掉线。返回 0=在线，<0=无应答。 */
int Tts_Ping(void)
{
    uint8_t busy = 0U;

    return Tts_IsBusy(&busy);
}

int Tts_IsBusy(uint8_t *busy)
{
    uint8_t bits = 0U;
    int     r;

    if (busy == 0)
    {
        return -1;
    }

    if (s_status_mode == 0U)
    {
        r = Mb_ReadCoils(s_tts_addr,
                         TTS_REG_STATUS,
                         TTS_STATUS_COUNT,
                         &bits);
        if (r == 0)
        {
            *busy = (uint8_t)((bits & TTS_STATUS_BUSY) != 0U);
        }
    }
    else
    {
        r = Mb_ReadCoils(s_tts_addr,
                         TTS_REG_STATUS_DIRECT,
                         TTS_STATUS_DIRECT_COUNT,
                         &bits);
        if (r == 0)
        {
            *busy = (uint8_t)((bits & TTS_STATUS_DIRECT_BUSY) != 0U);
        }
    }

    if (r != 0)
    {
        return r;
    }
    return 0;
}

int Tts_ReadStatus(uint8_t *busy)
{
    uint8_t value = 0U;
    int     r;

    r = Tts_IsBusy(&value);
    if (r != 0)
    {
        return r;
    }

    if (busy != 0)
    {
        *busy = value;
    }

    AppUart_Printf("[tts] status: %s\r\n",
                   (value != 0U) ? "busy(playing)" : "idle");
    return 0;
}

int Tts_PlayText(const uint8_t *gb2312_text, uint16_t len)
{
    uint16_t regs[TTS_MAX_REG];
    uint16_t cnt;
    uint16_t i;
    int      r;

    if ((gb2312_text == 0) || (len == 0U))
    {
        return -1;
    }

    if (len > TTS_MAX_BYTES) { len = TTS_MAX_BYTES; }

    /* 每寄存器 2 字节，高字节在前；手册要求一次至少写 2 个寄存器 */
    cnt = (uint16_t)((len + 1U) / 2U);
    if (cnt < 2U) { cnt = 2U; }

    for (i = 0U; i < cnt; i++)
    {
        uint16_t hi = (2U * i < len)     ? ((uint16_t)gb2312_text[2U * i] << 8) : 0U;
        uint16_t lo = ((2U * i + 1U) < len) ? (uint16_t)gb2312_text[2U * i + 1U] : 0U;
        regs[i] = (uint16_t)(hi | lo);
    }

    r = Mb_WriteMultiple(s_tts_addr, TTS_REG_TEXT, regs, cnt);
    if (r != 0)
    {
        AppUart_Printf("[tts] play FAIL r=%d n=%u\r\n", r, (unsigned)len);
        return r;
    }

    AppUart_Printf("[tts] play %u bytes ok\r\n", (unsigned)len);
    return 0;
}
