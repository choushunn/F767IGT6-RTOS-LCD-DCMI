#include "app_sensor.h"

#include "FreeRTOS.h"
#include "task.h"

#include "app_config.h"
#include "main.h"
#include "modbus_rtu.h"
#include "rs485_port.h"
#include "tts_cx815s.h"
#include "tts_report.h"
#include "uart/app_uart.h"

static MbSlot_t s_slots[3];
static WeatherData_t s_weather;
static IncData_t s_inclinometer;
static WindData_t s_wind;
static AppSensorSnapshot_t s_snapshot;
static uint8_t s_ttsOnline;
static uint32_t s_ttsRetryTick;
static uint32_t s_ttsCheckTick;
static uint8_t s_ttsMiss;

static void Sensor_Publish(void)
{
  taskENTER_CRITICAL();
  s_snapshot.weather = s_weather;
  s_snapshot.inclinometer = s_inclinometer;
  s_snapshot.wind = s_wind;
  s_snapshot.tts_online = s_ttsOnline;
  s_snapshot.version++;
  taskEXIT_CRITICAL();
}

static void Sensor_InitBus(void)
{
  int ttsOk;
  uint8_t retry;
  static const uint8_t startText[] = {
    0xCFU, 0xB5U, 0xCDU, 0xB3U, 0xC6U, 0xF4U, 0xB6U, 0xAFU
  };

  RS485_Init(RS485_BAUD_DEFAULT);

  ttsOk = Tts_Init();
  for (retry = 0U; (ttsOk != 0) && (retry < 5U); retry++)
  {
    HAL_Delay(600U);
    ttsOk = Tts_TryReconnect();
  }

  s_ttsOnline = (uint8_t)((ttsOk == 0) ? 1U : 0U);
  s_ttsRetryTick = HAL_GetTick();
  s_ttsCheckTick = HAL_GetTick();
  s_ttsMiss = 0U;

  if (s_ttsOnline != 0U)
  {
    (void)Tts_PlayText(startText, sizeof(startText));
  }

  TtsReport_Init();
  Wind_ProvisionBaud();
  Inc_ProvisionAddr();

  s_slots[0].addr = INC_SLAVE_ADDR;
  s_slots[0].func = 0x03U;
  s_slots[0].reg_start = INC_REG_X;
  s_slots[0].reg_count = INC_REG_COUNT;
  s_slots[0].period_ms = INC_PERIOD_MS;
  s_slots[0].timeout_ms = INC_TIMEOUT_MS;

  s_slots[1].addr = WTH_SLAVE_ADDR;
  s_slots[1].func = 0x03U;
  s_slots[1].reg_start = WTH_REG_START;
  s_slots[1].reg_count = WTH_REG_COUNT;
  s_slots[1].period_ms = WTH_PERIOD_MS;
  s_slots[1].timeout_ms = WTH_TIMEOUT_MS;

  s_slots[2].addr = WIND_SLAVE_ADDR;
  s_slots[2].func = 0x03U;
  s_slots[2].reg_start = WIND_REG_START;
  s_slots[2].reg_count = WIND_REG_COUNT;
  s_slots[2].period_ms = WIND_PERIOD_MS;
  s_slots[2].timeout_ms = WIND_TIMEOUT_MS;

  Mb_Init(s_slots, 3U);
  Sensor_Publish();
}

static uint8_t Sensor_UpdateTts(uint32_t now)
{
  uint8_t changed = 0U;

  if (s_ttsOnline != 0U)
  {
    if ((now - s_ttsCheckTick) >= 3000U)
    {
      s_ttsCheckTick = now;
      if (Tts_Ping() == 0)
      {
        s_ttsMiss = 0U;
      }
      else
      {
        s_ttsMiss++;
        if (s_ttsMiss >= 2U)
        {
          s_ttsMiss = 0U;
          s_ttsOnline = 0U;
          s_ttsRetryTick = now;
          changed = 1U;
          AppUart_Printf("[tts] offline: no reply, retry in 30s\r\n");
        }
      }
    }
  }
  else if ((now - s_ttsRetryTick) >= 30000U)
  {
    s_ttsRetryTick = now;
    /* 运行期仅做只读探测；完整初始化和配置迁移只在启动时执行。 */
    if (Tts_TryReconnect() == 0)
    {
      s_ttsOnline = 1U;
      s_ttsCheckTick = now;
      s_ttsMiss = 0U;
      changed = 1U;
      AppUart_Printf("[tts] reconnected\r\n");
    }
  }
  return changed;
}

static void AppSensors_Task(void *argument)
{
  uint32_t incSeq = 0U;
  uint32_t wthSeq = 0U;
  uint32_t windSeq = 0U;
  uint32_t now;

  (void)argument;

  vTaskDelay(pdMS_TO_TICKS(500U));
  Sensor_InitBus();

  for (;;)
  {
    uint8_t changed = 0U;

    Mb_Poll();
    now = HAL_GetTick();

    if (incSeq != s_slots[0].seq)
    {
      incSeq = s_slots[0].seq;
      (void)Inc_Parse(&s_slots[0], &s_inclinometer);
      changed = 1U;
    }
    if (wthSeq != s_slots[1].seq)
    {
      wthSeq = s_slots[1].seq;
      (void)Wth_Parse(&s_slots[1], &s_weather);
      changed = 1U;
    }
    if (windSeq != s_slots[2].seq)
    {
      windSeq = s_slots[2].seq;
      (void)Wind_Parse(&s_slots[2], &s_wind);
      changed = 1U;
    }

    changed |= Sensor_UpdateTts(now);
    TtsReport_Tick(s_ttsOnline, &s_weather, &s_inclinometer, &s_wind);

    if (changed != 0U)
    {
      Sensor_Publish();
    }

    vTaskDelay(pdMS_TO_TICKS(10U));
  }
}

void AppSensors_TaskCreate(void)
{
  BaseType_t ret = xTaskCreate(AppSensors_Task,
                               "SENSOR",
                               APP_SENSOR_TASK_STACK_SIZE,
                               NULL,
                               APP_SENSOR_TASK_PRIORITY,
                               NULL);
  if (ret != pdPASS)
  {
    AppUart_Printf("[sensor] task create FAILED\r\n");
  }
}

void AppSensors_GetSnapshot(AppSensorSnapshot_t *snapshot)
{
  if (snapshot == NULL)
  {
    return;
  }

  taskENTER_CRITICAL();
  *snapshot = s_snapshot;
  taskEXIT_CRITICAL();
}
