#include "ota/app_ota.h"

#include <stdbool.h>
#include <string.h>

#include "FreeRTOS.h"
#include "app_config.h"
#include "log/app_log.h"
#include "ota/ota_crc.h"
#include "ota/ota_layout.h"
#include "ota/ota_storage.h"
#include "queue.h"
#include "stream_buffer.h"
#include "task.h"
#include "usart.h"

#define OTA_FRAME_HEADER_SIZE       8U
#define OTA_FRAME_CRC_SIZE          2U
#define OTA_FRAME_READ_TIMEOUT_MS   5000U
#define OTA_TRIAL_CONFIRM_DELAY_MS  8000U
#define OTA_UART_TIMEOUT_MS         1000U

typedef struct
{
  uint8_t type;
  uint32_t sequence;
  uint16_t length;
  uint8_t payload[OTA_FRAME_MAX_DATA];
} AppOtaFrame_t;

static StreamBufferHandle_t s_rx_stream;
static uint8_t s_uart_rx_byte;
static volatile uint32_t s_rx_overflow_count;
static uint32_t s_image_size;
static uint32_t s_image_crc;
static uint32_t s_received_bytes;
static uint32_t s_expected_sequence;
static uint32_t s_last_sequence;
static uint16_t s_last_length;
static bool s_receiving;

static uint32_t AppOta_GetU32(const uint8_t *source)
{
  return (uint32_t)source[0] |
         ((uint32_t)source[1] << 8U) |
         ((uint32_t)source[2] << 16U) |
         ((uint32_t)source[3] << 24U);
}

static void AppOta_PutU32(uint8_t *destination, uint32_t value)
{
  destination[0] = (uint8_t)value;
  destination[1] = (uint8_t)(value >> 8U);
  destination[2] = (uint8_t)(value >> 16U);
  destination[3] = (uint8_t)(value >> 24U);
}

static bool AppOta_ReadExact(uint8_t *destination,
                             uint32_t length,
                             TickType_t timeout_ticks)
{
  TickType_t started = xTaskGetTickCount();
  uint32_t received = 0U;

  while (received < length)
  {
    TickType_t elapsed = xTaskGetTickCount() - started;
    TickType_t remaining;
    size_t amount;

    if (elapsed >= timeout_ticks)
    {
      return false;
    }
    remaining = timeout_ticks - elapsed;
    amount = xStreamBufferReceive(s_rx_stream,
                                  &destination[received],
                                  length - received,
                                  remaining);
    if (amount == 0U)
    {
      return false;
    }
    received += (uint32_t)amount;
  }

  return true;
}

static bool AppOta_ReadFrame(AppOtaFrame_t *frame)
{
  uint8_t sync[2];
  uint8_t header[OTA_FRAME_HEADER_SIZE];
  uint8_t crc_bytes[OTA_FRAME_CRC_SIZE];
  uint8_t covered[OTA_FRAME_HEADER_SIZE + OTA_FRAME_MAX_DATA];

  for (;;)
  {
    if (!AppOta_ReadExact(&sync[0], 1U, pdMS_TO_TICKS(OTA_FRAME_READ_TIMEOUT_MS)))
    {
      return false;
    }

    if (sync[0] != OTA_FRAME_SYNC_0)
    {
      continue;
    }

    if (!AppOta_ReadExact(&sync[1], 1U, pdMS_TO_TICKS(OTA_FRAME_READ_TIMEOUT_MS)))
    {
      return false;
    }

    if (sync[1] == OTA_FRAME_SYNC_1)
    {
      break;
    }
  }

  if (!AppOta_ReadExact(header, sizeof(header), pdMS_TO_TICKS(1000U)))
  {
    return false;
  }

  frame->type = header[1];
  frame->sequence = AppOta_GetU32(&header[2]);
  frame->length = (uint16_t)header[6] | ((uint16_t)header[7] << 8U);

  if ((header[0] != OTA_PROTOCOL_VERSION) ||
      (frame->length > OTA_FRAME_MAX_DATA))
  {
    return false;
  }

  if ((frame->length > 0U) &&
      !AppOta_ReadExact(frame->payload,
                        frame->length,
                        pdMS_TO_TICKS(1000U)))
  {
    return false;
  }

  if (!AppOta_ReadExact(crc_bytes,
                       sizeof(crc_bytes),
                       pdMS_TO_TICKS(1000U)))
  {
    return false;
  }

  (void)memcpy(covered, header, sizeof(header));
  if (frame->length > 0U)
  {
    (void)memcpy(&covered[sizeof(header)], frame->payload, frame->length);
  }

  return (((uint16_t)crc_bytes[0] | ((uint16_t)crc_bytes[1] << 8U)) ==
          OtaCrc16Ccitt(covered, sizeof(header) + frame->length));
}

static void AppOta_SendResponse(uint32_t sequence, uint8_t status)
{
  uint8_t frame[2U + OTA_FRAME_HEADER_SIZE + 1U + OTA_FRAME_CRC_SIZE];
  uint8_t *header = &frame[2];
  uint16_t crc;

  frame[0] = OTA_FRAME_SYNC_0;
  frame[1] = OTA_FRAME_SYNC_1;
  header[0] = OTA_PROTOCOL_VERSION;
  header[1] = OTA_FRAME_RESPONSE;
  AppOta_PutU32(&header[2], sequence);
  header[6] = 1U;
  header[7] = 0U;
  header[8] = status;
  crc = OtaCrc16Ccitt(header, OTA_FRAME_HEADER_SIZE + 1U);
  frame[11] = (uint8_t)crc;
  frame[12] = (uint8_t)(crc >> 8U);
  (void)HAL_UART_Transmit(&huart1, frame, sizeof(frame), OTA_UART_TIMEOUT_MS);
}

static uint8_t AppOta_HandleBegin(const AppOtaFrame_t *frame)
{
  OtaManifest_t manifest;

  if ((frame->sequence != 0U) || (frame->length != 8U))
  {
    return OTA_RESPONSE_BAD_FRAME;
  }

  if (OtaStorage_LoadManifest(&manifest) &&
      ((manifest.state == OTA_STATE_BACKING_UP) ||
       (manifest.state == OTA_STATE_BACKUP_READY) ||
       (manifest.state == OTA_STATE_INSTALLING) ||
       (manifest.state == OTA_STATE_TRIAL) ||
       (manifest.state == OTA_STATE_ROLLBACK)))
  {
    return OTA_RESPONSE_BUSY;
  }

  s_image_size = AppOta_GetU32(&frame->payload[0]);
  s_image_crc = AppOta_GetU32(&frame->payload[4]);
  if ((s_image_size < 8U) || (s_image_size > OTA_APP_SIZE_BYTES))
  {
    return OTA_RESPONSE_BAD_IMAGE;
  }

  s_receiving = false;
  s_received_bytes = 0U;
  s_expected_sequence = 0U;
  s_last_sequence = UINT32_MAX;
  s_last_length = 0U;

  if (!OtaStorage_BeginUpload(s_image_size, s_image_crc))
  {
    return OTA_RESPONSE_FLASH_ERROR;
  }

  s_receiving = true;
  AppLog_Printf("[ota] receive begin size=%lu\r\n", (unsigned long)s_image_size);
  return OTA_RESPONSE_OK;
}

static uint8_t AppOta_HandleData(const AppOtaFrame_t *frame)
{
  uint32_t offset;
  uint32_t expected_length;
  uint8_t verify[OTA_FRAME_MAX_DATA];

  if (!s_receiving)
  {
    return OTA_RESPONSE_BAD_STATE;
  }

  if ((frame->length == 0U) || (frame->length > OTA_FRAME_MAX_DATA))
  {
    return OTA_RESPONSE_BAD_FRAME;
  }

  if ((s_expected_sequence > 0U) &&
      (frame->sequence == s_last_sequence))
  {
    offset = frame->sequence * OTA_FRAME_MAX_DATA;
    if ((frame->length != s_last_length) ||
        !OtaStorage_ReadCandidate(offset, verify, frame->length) ||
        (memcmp(verify, frame->payload, frame->length) != 0))
    {
      return OTA_RESPONSE_BAD_SEQUENCE;
    }
    return OTA_RESPONSE_OK;
  }

  if (frame->sequence != s_expected_sequence)
  {
    return OTA_RESPONSE_BAD_SEQUENCE;
  }

  offset = frame->sequence * OTA_FRAME_MAX_DATA;
  if (offset >= s_image_size)
  {
    return OTA_RESPONSE_BAD_SEQUENCE;
  }
  expected_length = s_image_size - offset;
  if (expected_length > OTA_FRAME_MAX_DATA)
  {
    expected_length = OTA_FRAME_MAX_DATA;
  }

  if (frame->length != expected_length)
  {
    return OTA_RESPONSE_BAD_FRAME;
  }

  if (!OtaStorage_WriteCandidate(offset, frame->payload, frame->length) ||
      !OtaStorage_ReadCandidate(offset, verify, frame->length) ||
      (memcmp(verify, frame->payload, frame->length) != 0))
  {
    return OTA_RESPONSE_FLASH_ERROR;
  }

  s_received_bytes += frame->length;
  s_last_sequence = frame->sequence;
  s_last_length = frame->length;
  s_expected_sequence++;
  return OTA_RESPONSE_OK;
}

static uint8_t AppOta_HandleEnd(const AppOtaFrame_t *frame)
{
  OtaManifest_t manifest;
  uint32_t calculated_crc;

  if (!s_receiving || (frame->length != 0U) ||
      (frame->sequence != s_expected_sequence) ||
      (s_received_bytes != s_image_size))
  {
    return OTA_RESPONSE_BAD_STATE;
  }

  if (!OtaStorage_LoadManifest(&manifest) ||
      !OtaStorage_CalculateCrc(false, s_image_size, &calculated_crc))
  {
    return OTA_RESPONSE_FLASH_ERROR;
  }

  if ((calculated_crc != s_image_crc) ||
      (manifest.image_crc != s_image_crc) ||
      (manifest.image_size != s_image_size))
  {
    AppLog_Printf("[ota] image CRC mismatch\r\n");
    s_receiving = false;
    (void)OtaStorage_SetState(OTA_STATE_FAILED);
    return OTA_RESPONSE_BAD_IMAGE;
  }

  if (!OtaStorage_SetState(OTA_STATE_READY))
  {
    return OTA_RESPONSE_FLASH_ERROR;
  }

  s_receiving = false;
  AppLog_Printf("[ota] image verified; restarting\r\n");
  return OTA_RESPONSE_OK;
}

static uint8_t AppOta_HandleFrame(const AppOtaFrame_t *frame)
{
  switch (frame->type)
  {
    case OTA_FRAME_BEGIN:
      return AppOta_HandleBegin(frame);

    case OTA_FRAME_DATA:
      return AppOta_HandleData(frame);

    case OTA_FRAME_END:
      return AppOta_HandleEnd(frame);

    case OTA_FRAME_CANCEL:
      if (frame->length != 0U)
      {
        return OTA_RESPONSE_BAD_FRAME;
      }
      s_receiving = false;
      (void)OtaStorage_SetState(OTA_STATE_CONFIRMED);
      return OTA_RESPONSE_OK;

    default:
      return OTA_RESPONSE_BAD_FRAME;
  }
}

static void AppOta_ConfirmTrialImage(void)
{
  OtaManifest_t manifest;

  if (OtaStorage_LoadManifest(&manifest) &&
      (manifest.state == OTA_STATE_TRIAL))
  {
    vTaskDelay(pdMS_TO_TICKS(OTA_TRIAL_CONFIRM_DELAY_MS));

    if ((uxTaskGetNumberOfTasks() >= 5U) &&
        OtaStorage_LoadManifest(&manifest) &&
        (manifest.state == OTA_STATE_TRIAL))
    {
      if (OtaStorage_SetState(OTA_STATE_CONFIRMED))
      {
        AppLog_Printf("[ota] trial image confirmed\r\n");
      }
    }
  }
}

static void AppOta_Task(void *argument)
{
  AppOtaFrame_t frame;

  (void)argument;

  if (!OtaStorage_Init())
  {
    AppLog_Printf("[ota] QSPI NOR not ready; OTA disabled\r\n");
    vTaskDelete(NULL);
  }

  AppOta_ConfirmTrialImage();

  if (HAL_UART_Receive_IT(&huart1, &s_uart_rx_byte, 1U) != HAL_OK)
  {
    AppLog_Printf("[ota] USART1 receive start failed\r\n");
    vTaskDelete(NULL);
  }

  AppLog_Printf("[ota] USART1 receiver ready\r\n");

  for (;;)
  {
    if (!AppOta_ReadFrame(&frame))
    {
      continue;
    }

    uint8_t status = AppOta_HandleFrame(&frame);
    AppOta_SendResponse(frame.sequence, status);

    if ((frame.type == OTA_FRAME_END) && (status == OTA_RESPONSE_OK))
    {
      vTaskDelay(pdMS_TO_TICKS(100U));
      HAL_NVIC_SystemReset();
    }
  }
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *uart)
{
  BaseType_t higher_priority_task_woken = pdFALSE;

  if ((uart == &huart1) && (s_rx_stream != NULL))
  {
    if (xStreamBufferSendFromISR(s_rx_stream,
                                 &s_uart_rx_byte,
                                 1U,
                                 &higher_priority_task_woken) != 1U)
    {
      s_rx_overflow_count++;
    }

    if (HAL_UART_Receive_IT(&huart1, &s_uart_rx_byte, 1U) != HAL_OK)
    {
      s_rx_overflow_count++;
    }
  }

  portYIELD_FROM_ISR(higher_priority_task_woken);
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *uart)
{
  if ((uart == &huart1) && (s_rx_stream != NULL))
  {
    (void)HAL_UART_Receive_IT(&huart1, &s_uart_rx_byte, 1U);
  }
}

void AppOta_TaskCreate(void)
{
  s_rx_stream = xStreamBufferCreate(APP_OTA_RX_STREAM_SIZE, 1U);
  if (s_rx_stream == NULL)
  {
    AppLog_Printf("[ota] RX stream allocation failed\r\n");
    return;
  }

  if (xTaskCreate(AppOta_Task,
                  "OTA",
                  APP_OTA_TASK_STACK_SIZE,
                  NULL,
                  APP_OTA_TASK_PRIORITY,
                  NULL) != pdPASS)
  {
    vStreamBufferDelete(s_rx_stream);
    s_rx_stream = NULL;
    AppLog_Printf("[ota] task creation failed\r\n");
  }
}
