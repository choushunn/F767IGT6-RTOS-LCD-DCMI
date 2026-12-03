#include "modbus_rtu.h"
#include "FreeRTOS.h"
#include "rs485_port.h"
#include "uart/app_uart.h"
#include "task.h"

static MbSlot_t *s_slots = 0;
static uint8_t   s_num   = 0U;
static uint8_t   s_cur   = 0U;
static uint8_t   s_busy  = 0U;   /* 1=总线上有一个事务正在进行 */
static uint8_t   s_write_lock = 0U;  /* 1=写事务占用总线，Mb_Poll 立即返回 */

/* 诊断用：每槽累计收发次数，配合 rs485_port 的字节/错误计数
 * 可在不接屏幕时判断到底是"总线没数据"还是"有数据但协议不对" */
#define MB_DIAG_SLOTS   4U
static uint32_t s_diag_tx[MB_DIAG_SLOTS];
static uint32_t s_diag_rx[MB_DIAG_SLOTS];
static uint32_t s_diag_tick;

/* Modbus CRC16: 初值 0xFFFF, 多项式 0xA001, 右移, 低字节先发 */
static uint16_t Mb_CRC16(const uint8_t *buf, uint16_t len)
{
    uint16_t crc = 0xFFFFU;
    uint16_t i;
    uint8_t  b;

    for (i = 0U; i < len; i++)
    {
        crc ^= buf[i];
        for (b = 0U; b < 8U; b++)
        {
            if ((crc & 0x0001U) != 0U)
            {
                crc = (uint16_t)((crc >> 1) ^ 0xA001U);
            }
            else
            {
                crc >>= 1;
            }
        }
    }
    return crc;
}

/* 把原始字节格式化成十六进制字符串(最多 8 字节)，用于诊断输出 */
static const char *Mb_Hex(const uint8_t *p, uint16_t n)
{
    static const char hexd[] = "0123456789ABCDEF";
    static char hx[25];
    uint8_t  k = 0U;
    uint16_t i;

    for (i = 0U; (i < n) && (i < 8U); i++)
    {
        hx[k++] = hexd[p[i] >> 4];
        hx[k++] = hexd[p[i] & 0x0FU];
        hx[k++] = ' ';
    }
    hx[k] = '\0';
    return hx;
}

static void Mb_Finish(MbSlot_t *s, int8_t res)
{
    s->result = res;
    s->online = (uint8_t)((res == MB_RES_OK) ? 1U : 0U);
    s->seq++;                      /* 上层据此判断有新结果 */
    s->state = 0U;
    s->t_start = HAL_GetTick();

    /* 失败时打印收到的原始字节：n=0 表示一字节都没收到(接线/供电/方向/波特率)，
     * n>0 表示总线上有数据但站号/功能码/长度/CRC 不匹配 */
    if (res != MB_RES_OK)
    {
        AppUart_Printf("[mb] a%u res=%d n=%u: %s\r\n",
                       (unsigned)s->addr, (int)res, (unsigned)s->rx_len,
                       Mb_Hex(s->resp, s->rx_len));
    }
}

/* 校验应答帧；只有在 CRC 正确、站号/功能码/字节数都对时才判为成功 */
static void Mb_Check(MbSlot_t *s)
{
    uint16_t expect = (uint16_t)(5U + 2U * s->reg_count);
    uint16_t crc;

    if (s->rx_len != expect)
    {
        Mb_Finish(s, MB_RES_FRAME);
        return;
    }
    if ((s->resp[0] != s->addr) ||
        (s->resp[1] != s->func) ||
        (s->resp[2] != (uint8_t)(2U * s->reg_count)))
    {
        Mb_Finish(s, MB_RES_FRAME);
        return;
    }
    crc = Mb_CRC16(s->resp, (uint16_t)(expect - 2U));
    if ((s->resp[expect - 2U] != (uint8_t)(crc & 0xFFU)) ||
        (s->resp[expect - 1U] != (uint8_t)(crc >> 8)))
    {
        Mb_Finish(s, MB_RES_CRC);
        return;
    }
    Mb_Finish(s, MB_RES_OK);
}

/* 发送 0x03/0x04 读寄存器请求；成功返回 1，失败返回 0 */
static uint8_t Mb_Start(MbSlot_t *s)
{
    uint8_t  req[8];
    uint16_t crc;

    req[0] = s->addr;
    req[1] = s->func;
    req[2] = (uint8_t)(s->reg_start >> 8);
    req[3] = (uint8_t)(s->reg_start & 0xFFU);
    req[4] = (uint8_t)(s->reg_count >> 8);
    req[5] = (uint8_t)(s->reg_count & 0xFFU);
    crc    = Mb_CRC16(req, 6U);
    req[6] = (uint8_t)(crc & 0xFFU);
    req[7] = (uint8_t)(crc >> 8);

    s->rx_len = 0U;
    RS485_ClearRx();               /* 丢掉旧字节，避免把上一帧误当应答 */

    if (RS485_Send(req, sizeof(req)) != 0)
    {
        Mb_Finish(s, MB_RES_SEND_FAIL);
        return 0U;
    }

    s->state = 1U;
    s->t_start = HAL_GetTick();
    if (s_cur < MB_DIAG_SLOTS) { s_diag_tx[s_cur]++; }
    return 1U;
}

void Mb_Init(MbSlot_t *slots, uint8_t num)
{
    uint8_t i;

    s_slots = slots;
    s_num   = num;
    s_cur   = 0U;
    s_busy  = 0U;

    for (i = 0U; i < num; i++)
    {
        if (slots[i].func == 0U) { slots[i].func = 0x03U; }  /* 默认 0x03 读保持寄存器 */
        slots[i].state   = 0U;
        slots[i].rx_len  = 0U;
        slots[i].result  = MB_RES_TIMEOUT;
        slots[i].online  = 0U;
        slots[i].seq     = 0U;
        /* 置成"已到期"，让第一轮立即开始查询，无需等一个周期 */
        slots[i].t_start = HAL_GetTick() - slots[i].period_ms;
    }

    for (i = 0U; i < MB_DIAG_SLOTS; i++)
    {
        s_diag_tx[i] = 0U;
        s_diag_rx[i] = 0U;
    }
    s_diag_tick = HAL_GetTick();
}

void Mb_Poll(void)
{
    uint32_t now;
    uint8_t  i;
    MbSlot_t *s;

    if ((s_slots == 0) || (s_num == 0U))
    {
        return;
    }

    /* 写事务占用总线时，轮询立即返回，避免与写帧冲突 */
    if (s_write_lock != 0U)
    {
        return;
    }

    now = HAL_GetTick();

    /* ---------- 诊断汇总：每 2s 打印一次总线字节数与每槽收发次数 ---------- */
    if ((now - s_diag_tick) >= 2000U)
    {
        RS485Diag_t d;

        s_diag_tick = now;
        RS485_GetDiag(&d);
        AppUart_Printf("[485] rx=%lu fe=%lu oe=%lu ne=%lu tx=%lu/%lu\r\n",
                       (unsigned long)d.rx_total,
                       (unsigned long)d.err_fe,
                       (unsigned long)d.err_ore,
                       (unsigned long)d.err_ne,
                       (unsigned long)d.tx_ok,
                       (unsigned long)d.tx_fail);
        for (i = 0U; (i < s_num) && (i < MB_DIAG_SLOTS); i++)
        {
            AppUart_Printf("[mb] a%u tx=%lu rx=%lu res=%d on=%u\r\n",
                           (unsigned)s_slots[i].addr,
                           (unsigned long)s_diag_tx[i],
                           (unsigned long)s_diag_rx[i],
                           (int)s_slots[i].result,
                           (unsigned)s_slots[i].online);
        }
    }

    /* ---------- 阶段 1：等待当前事务的应答 ---------- */
    if (s_busy != 0U)
    {
        s = &s_slots[s_cur];

        {
            uint16_t n = RS485_ReadRx(&s->resp[s->rx_len],
                                      (uint16_t)(MB_MAX_RESP - s->rx_len));
            if (n > 0U)
            {
                s->rx_len = (uint16_t)(s->rx_len + n);
                if (s_cur < MB_DIAG_SLOTS) { s_diag_rx[s_cur] += n; }
            }
        }

        if ((s->rx_len > 0U) && ((now - RS485_RxLastTick()) >= RS485_RX_IDLE_MS))
        {
            Mb_Check(s);           /* 帧间隔到达，校验并结束本事务 */
            s_busy = 0U;
        }
        else if ((now - s->t_start) >= s->timeout_ms)
        {
            Mb_Finish(s, MB_RES_TIMEOUT);   /* 超时：标记离线，立刻转向下一台 */
            s_busy = 0U;
        }
        else
        {
            return;                /* 还在等，直接返回，不占用主循环时间 */
        }
    }

    /* ---------- 阶段 2：找下一个到期的从站 ---------- */
    /* 本事务刚结束，t_start 已更新，重新取 now 防止 (now - t_start) 无符号回绕 */
    now = HAL_GetTick();
    for (i = 0U; i < s_num; i++)
    {
        s_cur = (uint8_t)((s_cur + 1U) % s_num);
        if ((now - s_slots[s_cur].t_start) >= s_slots[s_cur].period_ms)
        {
            s_busy = Mb_Start(&s_slots[s_cur]);
            if (s_busy != 0U)
            {
                return;
            }
        }
    }
}

/* ============================================================================
 * 一次性探测：地址 1~5 × 功能码 0x03/0x04 各发一帧读 0x0000(1 个寄存器)，
 * 等 80ms，把收到的任何字节按十六进制打印；
 * 并且分别用两种方向极性(1=P6高为发送 / 0=反相)各扫一遍，自动锁定能收到
 * 应答的那种极性。
 *   n=0  → 总线上完全没有应答：接线(A/B 反)、供电、方向控制、波特率问题
 *   n>0  → 从站有应答，问题在站号/功能码/寄存器地址/长度/CRC
 * 注意：会阻塞约 2s(PCF8574 方向切换自带 10ms 延时)，只在启动时调用一次。
 * ==========================================================================*/
void Mb_ProbeSweep(void)
{
    uint8_t  req[8];
    uint8_t  resp[MB_MAX_RESP];
    uint8_t  addr;
    uint8_t  func;
    uint8_t  k;
    uint8_t  pol;
    uint8_t  found = 0U;
    uint8_t  hit_pol = RS485_DE_TX_LEVEL;
    uint16_t crc;
    uint16_t len;
    uint16_t n;
    uint32_t t0;

    for (k = 0U; k < 2U; k++)
    {
        pol = (uint8_t)(1U - k);       /* 先测 1(设计极性)，再测 0(反相) */
        RS485_SetTxPolarity(pol);

        for (addr = 1U; addr <= 5U; addr++)
        {
            for (func = 3U; func <= 4U; func++)
            {
                req[0] = addr;
                req[1] = func;
                req[2] = 0U;
                req[3] = 0U;
                req[4] = 0U;
                req[5] = 1U;
                crc    = Mb_CRC16(req, 6U);
                req[6] = (uint8_t)(crc & 0xFFU);
                req[7] = (uint8_t)(crc >> 8);

                RS485_ClearRx();
                if (RS485_Send(req, sizeof(req)) != 0)
                {
                    AppUart_Printf("[p] pol%u a%u f%u SEND FAIL\r\n",
                                   (unsigned)pol, (unsigned)addr, (unsigned)func);
                    continue;
                }

                len = 0U;
                t0  = HAL_GetTick();
                while ((HAL_GetTick() - t0) < 80U)
                {
                    n = RS485_ReadRx(&resp[len], (uint16_t)(sizeof(resp) - len));
                    if (n > 0U) { len = (uint16_t)(len + n); }
                }
                AppUart_Printf("[p] pol%u a%u f%u n=%u %s\r\n",
                               (unsigned)pol, (unsigned)addr, (unsigned)func,
                               (unsigned)len, Mb_Hex(resp, len));
                if ((len > 0U) && (found == 0U))
                {
                    found   = 1U;
                    hit_pol = pol;
                }
            }
        }
    }

    /* 锁定能收到数据的极性，后续正常轮询直接使用 */
    RS485_SetTxPolarity(hit_pol);
    AppUart_Printf("[p] verdict found=%u usepol=%u\r\n",
                   (unsigned)found, (unsigned)hit_pol);
}

/* ============================================================================
 * 写寄存器（阻塞式，与轮询槽位互斥）
 * ----------------------------------------------------------------------------
 * 调用前若轮询正占总线(s_busy=1)，先等它结束或超时；然后置 s_write_lock
 * 让 Mb_Poll 让出总线，写完再释放。单次写事务最长阻塞 ~50ms（发送+应答），
 * 摄像头 DMA/LTDC 硬件照常运行，不会丢帧。
 * ==========================================================================*/

/* 等当前轮询事务结束（最多等 timeout_ms） */
static void Mb_WaitBusIdle(uint32_t timeout_ms)
{
    uint32_t t0 = HAL_GetTick();
    while ((s_busy != 0U) && ((HAL_GetTick() - t0) < timeout_ms))
    {
        /* 推进一下状态机，让在途事务尽快收尾 */
        if ((s_slots != 0) && (s_num > 0U))
        {
            MbSlot_t *s = &s_slots[s_cur];
            uint16_t  n;
            uint32_t  now = HAL_GetTick();

            n = RS485_ReadRx(&s->resp[s->rx_len],
                             (uint16_t)(MB_MAX_RESP - s->rx_len));
            if (n > 0U) { s->rx_len = (uint16_t)(s->rx_len + n); }

            if ((s->rx_len > 0U) && ((now - RS485_RxLastTick()) >= RS485_RX_IDLE_MS))
            {
                Mb_Check(s);
                s_busy = 0U;
            }
            else if ((now - s->t_start) >= s->timeout_ms)
            {
                Mb_Finish(s, MB_RES_TIMEOUT);
                s_busy = 0U;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1U));
    }
    if (s_busy != 0U)   /* 超时仍未结束，强制收尾，避免死锁 */
    {
        Mb_Finish(&s_slots[s_cur], MB_RES_TIMEOUT);
        s_busy = 0U;
    }
}

/* 等总线空闲(公开接口)：非 Modbus 帧发送前调用，避免与轮询事务冲突 */
void Mb_WaitIdle(uint32_t timeout_ms)
{
    Mb_WaitBusIdle(timeout_ms);
}

/* 通用：发送一帧并等待应答(阻塞)，返回收到的字节数 */
static uint16_t Mb_SendAndWait(const uint8_t *req, uint16_t req_len,
                               uint8_t *resp, uint16_t resp_max,
                               uint32_t timeout_ms)
{
    uint16_t rx_len = 0U;
    uint32_t t0;

    RS485_ClearRx();
    if (RS485_Send(req, req_len) != 0)
    {
        return 0U;
    }

    t0 = HAL_GetTick();
    while ((HAL_GetTick() - t0) < timeout_ms)
    {
        uint16_t n = RS485_ReadRx(&resp[rx_len], (uint16_t)(resp_max - rx_len));
        if (n > 0U)
        {
            rx_len = (uint16_t)(rx_len + n);
            /* 收到字节后再等 5ms 帧间隔，确保收全 */
            uint32_t t1 = HAL_GetTick();
            while ((HAL_GetTick() - t1) < RS485_RX_IDLE_MS)
            {
                n = RS485_ReadRx(&resp[rx_len], (uint16_t)(resp_max - rx_len));
                if (n > 0U)
                {
                    rx_len = (uint16_t)(rx_len + n);
                    t1 = HAL_GetTick();
                }
                vTaskDelay(pdMS_TO_TICKS(1U));
            }
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1U));
    }
    return rx_len;
}

/* 0x06 写单个保持寄存器 */
int Mb_WriteSingle(uint8_t addr, uint16_t reg, uint16_t value)
{
    uint8_t  req[8];
    uint8_t  resp[8];
    uint16_t crc;
    uint16_t rx_len;
    uint16_t resp_crc;

    Mb_WaitBusIdle(100U);
    s_write_lock = 1U;

    req[0] = addr;
    req[1] = 0x06U;
    req[2] = (uint8_t)(reg >> 8);
    req[3] = (uint8_t)(reg & 0xFFU);
    req[4] = (uint8_t)(value >> 8);
    req[5] = (uint8_t)(value & 0xFFU);
    crc    = Mb_CRC16(req, 6U);
    req[6] = (uint8_t)(crc & 0xFFU);
    req[7] = (uint8_t)(crc >> 8);

    rx_len = Mb_SendAndWait(req, sizeof(req), resp, sizeof(resp), 50U);

    s_write_lock = 0U;

    /* 0x06 应答是请求的回显(8 字节) */
    if (rx_len != 8U)
    {
        AppUart_Printf("[mb] wr06 a%u r=%u FAIL n=%u\r\n",
                       (unsigned)addr, (unsigned)reg, (unsigned)rx_len);
        return -1;
    }
    resp_crc = Mb_CRC16(resp, 6U);
    if ((resp[0] != addr) || (resp[1] != 0x06U) ||
        (resp[6] != (uint8_t)(resp_crc & 0xFFU)) ||
        (resp[7] != (uint8_t)(resp_crc >> 8)))
    {
        AppUart_Printf("[mb] wr06 a%u r=%u CRC/FRAME err\r\n",
                       (unsigned)addr, (unsigned)reg);
        return -2;
    }
    return 0;
}

/* 0x10 写多个保持寄存器；values 为大端 16 位数组 */
int Mb_WriteMultiple(uint8_t addr, uint16_t reg_start,
                     const uint16_t *values, uint16_t count)
{
    uint8_t  req[264];   /* 8 头 + 2*128 数据 + 2 CRC（实际受 MB_MAX_REG 限制） */
    uint8_t  resp[8];
    uint16_t crc;
    uint16_t rx_len;
    uint16_t resp_crc;
    uint16_t byte_count;
    uint16_t i;
    uint16_t pos;

    if ((values == 0) || (count == 0U) || (count > MB_MAX_REG))
    {
        return -3;
    }

    byte_count = (uint16_t)(count * 2U);
    if ((uint16_t)(9U + byte_count) > sizeof(req))
    {
        return -3;
    }

    Mb_WaitBusIdle(100U);
    s_write_lock = 1U;

    req[0] = addr;
    req[1] = 0x10U;
    req[2] = (uint8_t)(reg_start >> 8);
    req[3] = (uint8_t)(reg_start & 0xFFU);
    req[4] = (uint8_t)(count >> 8);
    req[5] = (uint8_t)(count & 0xFFU);
    req[6] = (uint8_t)byte_count;
    pos = 7U;
    for (i = 0U; i < count; i++)
    {
        req[pos++] = (uint8_t)(values[i] >> 8);
        req[pos++] = (uint8_t)(values[i] & 0xFFU);
    }
    crc = Mb_CRC16(req, pos);
    req[pos++] = (uint8_t)(crc & 0xFFU);
    req[pos++] = (uint8_t)(crc >> 8);

    rx_len = Mb_SendAndWait(req, pos, resp, sizeof(resp), 100U);

    s_write_lock = 0U;

    /* 0x10 应答 = 8 字节(addr+func+reg_hi+reg_lo+cnt_hi+cnt_lo+crc_lo+crc_hi) */
    if (rx_len != 8U)
    {
        AppUart_Printf("[mb] wr10 a%u r=%u c=%u FAIL n=%u\r\n",
                       (unsigned)addr, (unsigned)reg_start,
                       (unsigned)count, (unsigned)rx_len);
        return -1;
    }
    resp_crc = Mb_CRC16(resp, 6U);
    if ((resp[0] != addr) || (resp[1] != 0x10U) ||
        (resp[6] != (uint8_t)(resp_crc & 0xFFU)) ||
        (resp[7] != (uint8_t)(resp_crc >> 8)))
    {
        AppUart_Printf("[mb] wr10 a%u r=%u CRC/FRAME err\r\n",
                       (unsigned)addr, (unsigned)reg_start);
        return -2;
    }
    return 0;
}

/* 0x03 读保持寄存器（最多 8 个，结果按大端放进 out[]）
 * 用途：站号迁移时读取候选地址寄存器、以及迁移后在新站号上验证。
 * 返回 0=成功，<0=失败 */
int Mb_ReadRegs(uint8_t addr, uint16_t start, uint16_t count, uint16_t *out)
{
    uint8_t  req[8];
    uint8_t  resp[32];
    uint16_t crc;
    uint16_t rx_len;
    uint16_t resp_crc;
    uint16_t bytes;
    uint16_t i;

    if ((out == 0) || (count == 0U) || (count > 8U))
    {
        return -3;
    }
    bytes = (uint16_t)(count * 2U);

    Mb_WaitBusIdle(100U);
    s_write_lock = 1U;

    req[0] = addr;
    req[1] = 0x03U;
    req[2] = (uint8_t)(start >> 8);
    req[3] = (uint8_t)(start & 0xFFU);
    req[4] = (uint8_t)(count >> 8);
    req[5] = (uint8_t)(count & 0xFFU);
    crc    = Mb_CRC16(req, 6U);
    req[6] = (uint8_t)(crc & 0xFFU);
    req[7] = (uint8_t)(crc >> 8);

    rx_len = Mb_SendAndWait(req, sizeof(req), resp, sizeof(resp), 100U);

    s_write_lock = 0U;

    if (rx_len != (uint16_t)(5U + bytes))
    {
        return -1;
    }
    if ((resp[0] != addr) || (resp[1] != 0x03U) || (resp[2] != (uint8_t)bytes))
    {
        return -2;
    }
    resp_crc = Mb_CRC16(resp, (uint16_t)(3U + bytes));
    if ((resp[3U + bytes] != (uint8_t)(resp_crc & 0xFFU)) ||
        (resp[4U + bytes] != (uint8_t)(resp_crc >> 8)))
    {
        return -2;
    }

    for (i = 0U; i < count; i++)
    {
        out[i] = (uint16_t)(((uint16_t)resp[3U + 2U * i] << 8) |
                             (uint16_t)resp[4U + 2U * i]);
    }
    return 0;
}

/* ============================================================================
 * 站号迁移（无手册时的安全改址）
 * ----------------------------------------------------------------------------
 * 逐个尝试候选寄存器：先 0x03 读出来，只有读到的值正好等于 old_addr 时，
 * 才认为它是"设备地址"寄存器并写入 new_addr；写完后立刻用 verify_reg 在
 * 新站号上读一次，读到数据才算成功。
 * 这样即使候选寄存器猜错，也几乎不会误写（值不等于 old_addr 就不写）。
 * 注意：一次只能接一台设备！多台同为 old_addr 时会一起应答，结果不可信。
 * 返回：0=成功，-1=old_addr 无应答（设备没接/站号不对/波特率不对），
 *       -2=所有候选都不是地址寄存器，-4=写了但新站号无应答（可能需断电重启）
 * ==========================================================================*/
int Mb_RelocateAddr(uint8_t old_addr, uint8_t new_addr,
                    const uint16_t *cand_regs, uint8_t cand_cnt,
                    uint16_t verify_reg)
{
    uint16_t val = 0U;
    uint8_t  i;

    if ((cand_regs == 0) || (cand_cnt == 0U))
    {
        return -3;
    }

    /* 先确认 old_addr 上有设备在应答（读它的测量寄存器，不写） */
    if (Mb_ReadRegs(old_addr, verify_reg, 1U, &val) != 0)
    {
        AppUart_Printf("[mig] no device at addr %u\r\n", (unsigned)old_addr);
        return -1;
    }
    AppUart_Printf("[mig] device at addr %u, try to move to %u\r\n",
                   (unsigned)old_addr, (unsigned)new_addr);

    for (i = 0U; i < cand_cnt; i++)
    {
        if (Mb_ReadRegs(old_addr, cand_regs[i], 1U, &val) != 0)
        {
            continue;
        }
        AppUart_Printf("[mig] cand 0x%04X = %u\r\n",
                       (unsigned)cand_regs[i], (unsigned)val);
        if (val != (uint16_t)old_addr)
        {
            continue;       /* 不是地址寄存器，绝不写 */
        }

        if (Mb_WriteSingle(old_addr, cand_regs[i], (uint16_t)new_addr) != 0)
        {
            continue;
        }
        HAL_Delay(100U);

        if (Mb_ReadRegs(new_addr, verify_reg, 1U, &val) == 0)
        {
            AppUart_Printf("[mig] ok: addr %u -> %u via 0x%04X\r\n",
                           (unsigned)old_addr, (unsigned)new_addr,
                           (unsigned)cand_regs[i]);
            return 0;
        }

        AppUart_Printf("[mig] wrote 0x%04X, no reply at addr %u (power-cycle?)\r\n",
                       (unsigned)cand_regs[i], (unsigned)new_addr);
        return -4;
    }

    AppUart_Printf("[mig] FAIL: no address register found in candidates\r\n");
    return -2;
}

/* 0x01 读线圈（最多 8 个，结果按位放在 *bits 的第 0 位起）
 * 应答格式：addr + 01 + 字节数 + 数据 + CRC(低字节在前)
 * 返回 0=成功，<0=失败 */
int Mb_ReadCoils(uint8_t addr, uint16_t start, uint16_t count, uint8_t *bits)
{
    uint8_t  req[8];
    uint8_t  resp[8];
    uint16_t crc;
    uint16_t rx_len;
    uint16_t resp_crc;
    uint8_t  bytes;

    if ((bits == 0) || (count == 0U) || (count > 8U))
    {
        return -3;
    }
    bytes = (uint8_t)((count + 7U) / 8U);

    Mb_WaitBusIdle(100U);
    s_write_lock = 1U;

    req[0] = addr;
    req[1] = 0x01U;
    req[2] = (uint8_t)(start >> 8);
    req[3] = (uint8_t)(start & 0xFFU);
    req[4] = (uint8_t)(count >> 8);
    req[5] = (uint8_t)(count & 0xFFU);
    crc    = Mb_CRC16(req, 6U);
    req[6] = (uint8_t)(crc & 0xFFU);
    req[7] = (uint8_t)(crc >> 8);

    rx_len = Mb_SendAndWait(req, sizeof(req), resp, sizeof(resp), 50U);

    s_write_lock = 0U;

    if (rx_len != (uint16_t)(5U + bytes))
    {
        AppUart_Printf("[mb] rd01 a%u r=%u FAIL n=%u: %s\r\n",
                       (unsigned)addr, (unsigned)start, (unsigned)rx_len,
                       Mb_Hex(resp, rx_len));
        return -1;
    }
    if ((resp[0] != addr) || (resp[1] != 0x01U) || (resp[2] != bytes))
    {
        AppUart_Printf("[mb] rd01 a%u r=%u FRAME err\r\n",
                       (unsigned)addr, (unsigned)start);
        return -2;
    }
    resp_crc = Mb_CRC16(resp, (uint16_t)(3U + bytes));
    if ((resp[3U + bytes] != (uint8_t)(resp_crc & 0xFFU)) ||
        (resp[4U + bytes] != (uint8_t)(resp_crc >> 8)))
    {
        AppUart_Printf("[mb] rd01 a%u r=%u CRC err\r\n",
                       (unsigned)addr, (unsigned)start);
        return -2;
    }

    *bits = resp[3];
    return 0;
}
