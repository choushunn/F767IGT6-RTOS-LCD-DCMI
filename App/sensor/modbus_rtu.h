#ifndef __MODBUS_RTU_H
#define __MODBUS_RTU_H

#include "main.h"

/* ============================================================================
 * Modbus-RTU 主机（裸机状态机，只实现功能码 0x03：读保持寄存器）
 * ----------------------------------------------------------------------------
 * 设计要点：
 *   1. 主循环每次调用 Mb_Poll()，内部最多推进一个事务，绝不死等应答：
 *      每个槽位可独立配置功能码 func(0x03 读保持 / 0x04 读输入)。
 *        IDLE  -> 到周期 -> 组帧发送(仅占用 UART 发送时间) -> WAIT_RESP
 *        WAIT_RESP -> 收满/5ms空闲/超时 -> 校验CRC -> 记录 seq/online -> IDLE
 *      超时立即跳到下一个到期的从站，任何一台离线都不会阻塞另一台。
 *   2. 多从站按"到期时间"轮询，只有一个事务在总线上，天然避免总线冲突。
 *   3. 结果放在槽位里：resp[]=原始应答, result=0(成功)/-1/-2/-3/-4,
 *      seq 每完成一次事务加 1，上层解析模块靠 seq 变化决定是否重新解析。
 *   4. CRC16: 多项式 0xA001，初值 0xFFFF，低字节在前（Modbus 标准）。
 * ==========================================================================*/

#define MB_MAX_REG          64U                      /* 单次最多读/写 64 个寄存器（TTS 文本需 64 个汉字） */
#define MB_MAX_RESP         (5U + 2U * MB_MAX_REG)   /* addr+func+bc+data+crc */

#define MB_RES_OK           0
#define MB_RES_SEND_FAIL    (-1)
#define MB_RES_TIMEOUT      (-2)
#define MB_RES_CRC          (-3)
#define MB_RES_FRAME        (-4)

typedef struct
{
    /* ---- 配置项，初始化时填写 ---- */
    uint8_t  addr;        /* 从站地址 */
    uint8_t  func;        /* 功能码：0x03=读保持寄存器, 0x04=读输入寄存器 */
    uint16_t reg_start;   /* 起始寄存器地址 */
    uint16_t reg_count;   /* 读取寄存器个数(<=MB_MAX_REG) */
    uint16_t period_ms;   /* 轮询周期 */
    uint16_t timeout_ms;  /* 应答超时(从发送完成开始计时) */

    /* ---- 运行时状态，由 Mb_Poll 维护 ---- */
    uint8_t  state;       /* 0=空闲, 1=等待应答 */
    uint32_t t_start;     /* 事务开始/上次完成时刻(HAL tick) */
    uint16_t rx_len;      /* 已接收字节数 */
    int8_t   result;      /* MB_RES_xxx */
    uint8_t  online;      /* 1=最近一次通讯正常 */
    uint32_t seq;         /* 完成事务计数 */
    uint8_t  resp[MB_MAX_RESP];   /* 原始应答帧 */
} MbSlot_t;

void Mb_Init(MbSlot_t *slots, uint8_t num);
void Mb_Poll(void);
void Mb_ProbeSweep(void);   /* 启动自检：扫地址 1~5 × 功能码 0x03/0x04，打印原始应答 */

/* ---- 写寄存器（阻塞式，带超时；与轮询槽位互斥，不破坏现有读功能） ---- */
/* 0x06 写单个保持寄存器；返回 0=成功，<0=失败 */
int Mb_WriteSingle(uint8_t addr, uint16_t reg, uint16_t value);
/* 0x10 写多个保持寄存器；values 为大端 16 位数组；返回 0=成功，<0=失败 */
int Mb_WriteMultiple(uint8_t addr, uint16_t reg_start, const uint16_t *values, uint16_t count);

/* 0x01 读线圈（最多 8 个，结果按位放在 *bits 第 0 位起）；返回 0=成功，<0=失败 */
int Mb_ReadCoils(uint8_t addr, uint16_t start, uint16_t count, uint8_t *bits);

/* 等当前轮询事务结束(最多 timeout_ms)，供非 Modbus 帧(如 TTS 字符串协议)独占总线 */
void Mb_WaitIdle(uint32_t timeout_ms);

/* 0x03 读保持寄存器（最多 8 个），结果按大端放进 out[]；返回 0=成功，<0=失败 */
int Mb_ReadRegs(uint8_t addr, uint16_t start, uint16_t count, uint16_t *out);

/* 站号迁移（无手册时安全改址）：逐个候选寄存器，只有读到的值等于 old_addr
 * 才写入 new_addr，并用 verify_reg 在新站号上读一次验证。
 * 一次只能接一台设备。返回 0=成功，<0=失败（-2=没有候选寄存器像地址寄存器）。 */
int Mb_RelocateAddr(uint8_t old_addr, uint8_t new_addr,
                    const uint16_t *cand_regs, uint8_t cand_cnt,
                    uint16_t verify_reg);

#endif
