#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include "FreeRTOS.h"

/* LED 演示任务 */
#define APP_LED_TASK_PRIORITY       1
#define APP_LED_TASK_STACK_SIZE     ( configMINIMAL_STACK_SIZE )
#define APP_LED_TOGGLE_MS           500

/* RS485/Modbus 传感器与 TTS 任务 */
#define APP_SENSOR_TASK_PRIORITY    3
#define APP_SENSOR_TASK_STACK_SIZE  ( 8 * configMINIMAL_STACK_SIZE )

/* USART1 OTA 接收任务 */
#define APP_OTA_TASK_PRIORITY       2
#define APP_OTA_TASK_STACK_SIZE     ( 4 * configMINIMAL_STACK_SIZE )
#define APP_OTA_RX_STREAM_SIZE      2048U
/* Safety checks block start when required sensor data is missing. */
#define APP_SAFETY_ALLOW_WITHOUT_HARDWARE 0U

/* LVGL 刷新任务
 * 渲染递归较深，栈给足，否则会触发 configCHECK_FOR_STACK_OVERFLOW 死循环 */
#define APP_LVGL_TASK_PRIORITY      4
#define APP_LVGL_TASK_STACK_SIZE    ( 32 * configMINIMAL_STACK_SIZE )
#define APP_LVGL_PERIOD_MS          5

#endif /* APP_CONFIG_H */
