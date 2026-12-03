#include "rs485_port.h"
#include "camera/pcf8574.h"
#include "uart/app_uart.h"
#include "usart.h"

/* 单生产者(中断) / 单消费者(主循环) 环形缓冲 */
static volatile uint8_t  s_rx_buf[RS485_RX_BUF_SIZE];
static volatile uint16_t s_rx_head;
static volatile uint16_t s_rx_tail;
static volatile uint32_t s_rx_last_tick;   /* 最近一次收到字节的时刻 */

/* 诊断计数器：只在中断和发送函数里累加，主循环只读 */
static volatile uint32_t s_rx_total;
static volatile uint32_t s_err_fe;
static volatile uint32_t s_err_ore;
static volatile uint32_t s_err_ne;
static volatile uint32_t s_tx_ok;
static volatile uint32_t s_tx_fail;

static void RS485_RxPush(uint8_t b)
{
    uint16_t next = (uint16_t)((s_rx_head + 1U) % RS485_RX_BUF_SIZE);
    if (next != s_rx_tail)          /* 缓冲满时丢弃新字节，不覆盖旧数据 */
    {
        s_rx_buf[s_rx_head] = b;
        s_rx_head = next;
    }
}

/* 方向电平极性：1 = P6 高为发送(设计值)，0 = 反相。
 * 部分板卡/收发器 P6 高其实是接收态，运行时可用 RS485_SetTxPolarity() 切换。 */
static uint8_t s_tx_high = RS485_DE_TX_LEVEL;

/* 方向探针：只在前几次发送时回读 PCF8574，验证 P6 是否真的翻转 */
static uint8_t s_de_probe;

static void RS485_SetTx(void)
{
    PCF8574_WriteBit(RS485_RE_IO, (uint8_t)(s_tx_high ? 1U : 0U));
}

static void RS485_SetRx(void)
{
    PCF8574_WriteBit(RS485_RE_IO, (uint8_t)(s_tx_high ? 0U : 1U));
}

void RS485_SetTxPolarity(uint8_t high_is_tx)
{
    s_tx_high = (uint8_t)(high_is_tx ? 1U : 0U);
    RS485_SetRx();                  /* 立刻按新极性进入接收态 */
}

void RS485_Init(uint32_t baud)
{
    GPIO_InitTypeDef gpio = {0};

    s_rx_head = 0U;
    s_rx_tail = 0U;
    s_rx_last_tick = 0U;
    s_rx_total = 0U;
    s_err_fe = 0U;
    s_err_ore = 0U;
    s_err_ne = 0U;
    s_tx_ok = 0U;
    s_tx_fail = 0U;
    s_tx_high = (uint8_t)RS485_DE_TX_LEVEL;
    s_de_probe = 0U;

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_USART2_CLK_ENABLE();

    gpio.Pin       = RS485_TX_PIN | RS485_RX_PIN;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_PULLUP;
    gpio.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
    gpio.Alternate = RS485_GPIO_AF;
    HAL_GPIO_Init(RS485_GPIO_PORT, &gpio);

    /* MX_USART2_UART_Init() 已在 main.c 中完成外设初始化。这里只切换到
     * 传感器总线实际使用的 9600-8-N-1，避免第二个 UART 句柄和外设冲突。 */
    RS485_SetBaud(baud);

    /* 串口接收中断优先级 3：低于 DMA2_Stream1(1) / DCMI(2)，
     * 保证摄像头行搬运与帧中断优先响应，避免丢帧/撕裂 */
    HAL_NVIC_SetPriority(USART2_IRQn, 3U, 0U);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
    __HAL_UART_ENABLE_IT(&huart2, UART_IT_RXNE);

    /* 注意：这里不能调用 PCF8574_Init()，它会整字节写 0xFF，
     * 把 OV5640 的 PWDN 拉高导致摄像头掉电。只用读-改-写位操作。 */
    RS485_SetRx();

    /* ---------- 上电自检：方向控制 + 总线空闲电平 ----------
     * p6:    PCF8574 回读值，bit6 应为 0(接收态)；bit2 应为 0(摄像头未掉电)
     * pa3hi: PA3(RX) 空闲电平采样，全 1 说明总线空闲(带失效保护偏置)；
     *        全 0 说明 A/B 被拉死或收发器方向反了，此时不可能收到数据 */
    {
        uint8_t p6 = PCF8574_ReadOneByte();
        uint8_t hi = 0U;
        uint8_t i;
        for (i = 0U; i < 20U; i++)
        {
            if ((RS485_GPIO_PORT->IDR & RS485_RX_PIN) != 0U) { hi++; }
        }
        AppUart_Printf("[485] brr=%lu p6=%02X p6dir=%u pwdn=%u pa3hi=%u/20\r\n",
                       (unsigned long)RS485_UART->BRR,
                       (unsigned)p6,
                       (unsigned)((p6 >> RS485_RE_IO) & 1U),
                       (unsigned)((p6 >> DCMI_PWDN_IO) & 1U),
                       (unsigned)hi);
    }
}

/* 运行时切换波特率：RM0385 要求改 BRR 前先关 UE/TE/RE，写完重新使能。
 * RXNEIE 位在读-改-写中保留，接收环形缓冲/RXNE 中断不受影响；
 * 读一次 DR 清掉可能的残留 RXNE，避免 ISR 收进一个旧字节。
 * 只允许在总线空闲时调用（如 Mb_Init 之前、或无在途轮询事务时）。 */
void RS485_SetBaud(uint32_t baud)
{
    uint32_t pclk;

    if (baud == 0U)
    {
        return;
    }
    pclk = HAL_RCC_GetPCLK1Freq();   /* USART2 挂 APB1，OVER16 */
    RS485_UART->CR1 &= ~(USART_CR1_UE | USART_CR1_TE | USART_CR1_RE);
    RS485_UART->BRR  = (pclk + (baud / 2U)) / baud;
    (void)RS485_UART->RDR;   /* 读 RDR 清 RXNE（F7 无 DR 寄存器） */
    RS485_UART->CR1 |= USART_CR1_UE | USART_CR1_TE | USART_CR1_RE;
}

int RS485_Send(const uint8_t *buf, uint16_t len)
{
    HAL_StatusTypeDef st;
    uint8_t probe = (uint8_t)(s_de_probe < 4U);

    s_rx_tail = s_rx_head;          /* 丢弃上一帧残留字节 */

    RS485_SetTx();                  /* 发送前拉高 DE */
    if (probe != 0U)
    {
        s_de_probe++;
        AppUart_Printf("[485] de tx p6=%02X\r\n", (unsigned)PCF8574_ReadOneByte());
    }
    /* HAL_UART_Transmit 返回时 TC 已置位，最后一个停止位已移出移位寄存器。
     * 超时给 1000ms：DTU 上行 JSON 一帧约 300 字节，9600 下需要 ~310ms；
     * 普通 Modbus 帧只有 8 字节，实际耗时不受影响。 */
    st = HAL_UART_Transmit(&huart2, (uint8_t *)buf, len, 1000U);
    RS485_SetRx();                  /* 发送完成立即拉低 DE 进入接收 */
    if (probe != 0U)
    {
        AppUart_Printf("[485] de rx p6=%02X\r\n", (unsigned)PCF8574_ReadOneByte());
    }

    if (st == HAL_OK) { s_tx_ok++; } else { s_tx_fail++; }

    return (st == HAL_OK) ? 0 : -1;
}

uint16_t RS485_ReadRx(uint8_t *buf, uint16_t max_len)
{
    uint16_t cnt = 0U;
    while ((s_rx_tail != s_rx_head) && (cnt < max_len))
    {
        buf[cnt++] = s_rx_buf[s_rx_tail];
        s_rx_tail = (uint16_t)((s_rx_tail + 1U) % RS485_RX_BUF_SIZE);
    }
    return cnt;
}

uint32_t RS485_RxLastTick(void)
{
    return s_rx_last_tick;
}

void RS485_ClearRx(void)
{
    s_rx_tail = s_rx_head;
}

void RS485_GetDiag(RS485Diag_t *d)
{
    if (d == 0) { return; }
    d->rx_total = s_rx_total;
    d->err_fe   = s_err_fe;
    d->err_ore  = s_err_ore;
    d->err_ne   = s_err_ne;
    d->tx_ok    = s_tx_ok;
    d->tx_fail  = s_tx_fail;
}

uint8_t RS485_GetCtrlByte(void)
{
    return PCF8574_ReadOneByte();
}

void RS485_IRQHandler(void)
{
    uint32_t isr = RS485_UART->ISR;

    if ((isr & USART_ISR_RXNE) != 0U)
    {
        s_rx_total++;
        RS485_RxPush((uint8_t)(RS485_UART->RDR & 0xFFU)); /* 读 RDR 清 RXNE */
        s_rx_last_tick = HAL_GetTick();
    }
    /* 错误标志必须在读 RDR 之前统计，读 RDR 会把它们一起清掉 */
    if ((isr & USART_ISR_FE) != 0U)  { s_err_fe++; }
    if ((isr & USART_ISR_ORE) != 0U) { s_err_ore++; }
    if ((isr & USART_ISR_NE) != 0U)  { s_err_ne++; }
    if ((isr & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE)) != 0U)
    {
        /* 显式清错误标志；只读 RDR 时 FE/NE 可能保持置位，
         * 导致后续每个合法字节都被重复统计为错误。 */
        RS485_UART->ICR = USART_ICR_ORECF |
                          USART_ICR_FECF |
                          USART_ICR_NCF;
    }
}
