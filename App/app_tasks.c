#include "app_tasks.h"

#include "FreeRTOS.h"
#include "task.h"

#include "led/app_led.h"
#include "log/app_log.h"
#include "lvgl/app_lvgl.h"
#include "camera/app_camera.h"
#include "sensor/app_sensor.h"
#include "ota/app_ota.h"

/* configCHECK_FOR_STACK_OVERFLOW = 2 触发时进入死循环，便于调试器定位 */
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
  (void)xTask;
  (void)pcTaskName;

  for (;;)
  {
  }
}

void AppTasks_Init(void)
{
  AppLog_Init();

  /* 相机在调度器启动前完成上电与配置；连续采集由 UI 的预览动作启动 */
  AppCamera_Init();

  AppLed_TaskCreate();
  AppLvgl_TaskCreate();
  AppSensors_TaskCreate();
  AppOta_TaskCreate();
}
