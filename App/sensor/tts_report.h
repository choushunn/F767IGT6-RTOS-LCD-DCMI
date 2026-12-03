#ifndef __TTS_REPORT_H
#define __TTS_REPORT_H

#include "main.h"
#include "weather.h"
#include "inclinometer.h"
#include "anemometer.h"

/* ============================================================================
 * TTS 传感器事件播报 + 倾角预警
 * ----------------------------------------------------------------------------
 * 传感器首次上线或数值变化时才排队播报：
 *   温湿度气压："温度二十四点八度，湿度百分之四十九点七，气压九百八十二点七百帕"
 *   倾角：      "倾角横向一点二度，纵向负零点五度"
 *   风速：      "风速三点二米每秒"
 * 普通播报至少间隔 TTS_REPORT_GAP_MS，发送前读取 TTS 忙状态。
 * 传感器离线不播报；TTS 离线时保留待播事件，恢复后继续。
 *
 * 倾角预警（优先级高于普通事件）：
 *   |X| 或 |Y| 超过 TTS_ALARM_INC_X100（8.00°），连续 2 次采样确认后立即播报
 *   "倾角超限，横向八点三度，纵向负零点二度"；
 *   预警期间暂停普通播报，每 TTS_ALARM_PERIOD_MS 重复一次；
 *   角度回落后自动解除，待播事件继续。
 *
 * 数字全部转成中文（避免模块把 ASCII 读成"二四八"）。
 * 文本为 GB2312/GBK 字节流，最长组合约 70 字节（小于 TTS_MAX_BYTES=128）。
 * 单次写事务阻塞约 100 ms，不影响 1 s 级传感器采样。
 * ==========================================================================*/

#define TTS_REPORT_GAP_MS       15000U   /* 留足长句播放时间，避免中途被打断 */
#define TTS_RETRY_MS            2000U    /* TTS 忙/查询失败后的重试间隔 */
#define TTS_ALARM_INC_X100      800      /* 倾角预警阈值 8.00°（0.01° 单位） */
#define TTS_ALARM_PERIOD_MS     15000U   /* 预警重复间隔 15 s */
#define TTS_ALARM_CONFIRM       2U       /* 连续超限采样次数，防抖动误报 */

/* 初始化调度器（在 Tts_Init 成功后调用一次） */
void TtsReport_Init(void);

/* 主循环周期调用；tts_online=0 时保留待播事件 */
void TtsReport_Tick(uint8_t tts_online,
                    const WeatherData_t *w,
                    const IncData_t *inc,
                    const WindData_t *wind);

#endif
