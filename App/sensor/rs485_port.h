#ifndef __RS485_PORT_H
#define __RS485_PORT_H

#include "main.h"

/* ============================================================================
 * RS485 物理层（阿波罗 F767 板载 SP3485 收发器）
 * ----------------------------------------------------------------------------
 * 引脚 / CubeMX 配置（本工程使用 USART2，无需生成 CubeMX USART2 代码）：
 *   USART2_TX = PA2   : Alternate Push-Pull, AF7, Very High
 *   USART2_RX = PA3   : Alternate Push-Pull, AF7, Very High
 *   方向控制 DE/RE     : 板载 PCF8574 的 P6（RS485_RE），I2C 软件模拟 PH4/PH5
 *   SP3485 电平        : P6=1 -> DE 高, 发送; P6=0 -> DE 低, 接收
 * 串口参数：9600-8-N-1，16 倍过采样
 * 总线接线：GPS 的 A 与倾角的 A 并联，B 并联 B，所有设备 GND 共地；
 *           传感器需独立 9~24V 供电，板载 485 只提供 A/B 信号。
 *
 * 接收：裸 RXNE 中断 + 64 字节环形缓冲（不经过 HAL_UART_IRQHandler，
 *       避免 HAL 状态机把 485 半双工数据吞掉）。主循环用 RS485_ReadRx()
 *       取走字节，用 RS485_RxLastTick() 判断 5ms 帧间隔。
 *
 * 发送：先置 DE=1，HAL_UART_Transmit() 阻塞到 TC 置位（9600 波特率下
 *       8 字节约 8.3ms），函数返回后立刻置 DE=0 转接收。
 *       这段阻塞只有发送时间，不等待应答，摄像头 DMA/LTDC 硬件照常运行，
 *       不会丢帧；应答等待由 Modbus 状态机在主循环里非阻塞轮询完成。
 * ==========================================================================*/

#define RS485_UART              USART2
#define RS485_GPIO_PORT         GPIOA
#define RS485_TX_PIN            GPIO_PIN_2
#define RS485_RX_PIN            GPIO_PIN_3
#define RS485_GPIO_AF           GPIO_AF7_USART2

#define RS485_BAUD_DEFAULT      9600U   /* SD123 / EWD108 出厂默认 9600-8-N-1 */
#define RS485_DE_TX_LEVEL       1U      /* PCF8574 P6 输出 1 = 发送 */
#define RS485_RX_IDLE_MS        5U      /* 连续 5ms 无新字节视为一帧结束 */
#define RS485_RX_BUF_SIZE       64U

/* 诊断计数器：用于区分"总线上根本没有字节"与"有字节但协议不匹配" */
typedef struct
{
    uint32_t rx_total;   /* 累计收到的字节数 */
    uint32_t err_fe;     /* 帧错误(波特率/电平严重异常) */
    uint32_t err_ore;    /* 接收溢出 */
    uint32_t err_ne;     /* 噪声错误 */
    uint32_t tx_ok;      /* 发送成功次数 */
    uint32_t tx_fail;    /* 发送失败次数 */
} RS485Diag_t;

void     RS485_Init(uint32_t baud);
void     RS485_SetBaud(uint32_t baud);   /* 运行时改波特率（须总线空闲时调用） */
int      RS485_Send(const uint8_t *buf, uint16_t len);
uint16_t RS485_ReadRx(uint8_t *buf, uint16_t max_len);
uint32_t RS485_RxLastTick(void);
void     RS485_ClearRx(void);
void     RS485_IRQHandler(void);
void     RS485_GetDiag(RS485Diag_t *d);
uint8_t  RS485_GetCtrlByte(void);   /* 回读 PCF8574 整字节(P6=方向) */
void     RS485_SetTxPolarity(uint8_t high_is_tx);  /* 运行时切换方向极性 */

#endif
